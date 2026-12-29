/* LOOPØ core: signal processing, log, safety and protocol. Plain C, no OS calls,
 * so the same code runs on the band and in the host tests. */
#pragma once
#include "lp0_protocol.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- signal processing ---- */
#define LP0_PPG_HZ 25
#define LP0_PPG_WIN 200 /* 8 s */
typedef struct {
    float win[LP0_PPG_WIN];
    int n, head;
    float dc, lp1, lp2;
    bool primed;
    uint32_t sample;
    float thr, prev, prev2;
    uint32_t last_beat;
    float ibi[16];
    int ibi_n;
    float last_t;
    float hr, conf, rmssd;
} lp0_ppg_t;
void lp0_ppg_init(lp0_ppg_t *p);
/* Feed one green-light sample at 25 Hz. Returns true when hr/conf/rmssd were refreshed (once a second). */
bool lp0_ppg_push(lp0_ppg_t *p, float raw);

typedef struct {
    float g, avg;
    uint32_t t, last;
    bool high;
    uint32_t steps;
    float activity;
} lp0_motion_t;
void lp0_motion_push(lp0_motion_t *m, float ax_g, float ay_g, float az_g); /* 25 Hz */
#define LP0_MOVING 0.06f /* activity above this: LP0_FLAG_MOVING */

/* The pulse of the minute log: the average of the seconds with a clear pulse. The sleep stages learned from such averages.
 * Fewer clear seconds than this and the minute has none: noise looks like a pulse for a second or two, now and then. */
#define LP0_MINUTE_CLEAR 10
typedef struct {
    uint32_t sum;
    uint16_t n;
} lp0_minute_t;
void lp0_minute_push(lp0_minute_t *m, uint16_t hr_x10); /* once a second, 0 without a clear pulse */
uint16_t lp0_minute_take(lp0_minute_t *m);              /* bpm x 10, 0 without enough, and starts the next minute */

#define LP0_ECG_HZ 250
typedef struct {
    float hp, d[4], ma[38], xr[64];
    int mi;
    float sum, spk, npk, pp1, pp2;
    uint32_t t, last;
    int beats;
    float rr[8];
    int rn;
    float hr;
} lp0_ecg_t;
bool lp0_ecg_push(lp0_ecg_t *e, float mv); /* true on each beat */

/* ---- log: 20-byte records in a ring of flash sectors ---- */
typedef struct {
    int (*read)(uint32_t a, void *b, size_t n);
    int (*write)(uint32_t a, const void *b, size_t n);
    int (*erase)(uint32_t a);
    uint32_t size, sector;
} lp0_flash_t;
typedef struct {
    const lp0_flash_t *f;
    uint32_t next, first, slots, per;
    uint32_t wipe, wipe0; /* sectors still to erase after lp0_log_clear, and where it began */
    bool marking;         /* the mark "all before this is erased" is not written yet */
} lp0_log_t;
#define LP0_REC 20
int lp0_log_open(lp0_log_t *l, const lp0_flash_t *f); /* finds the end after a reset. -1: it cannot be read now. Write nothing, open it again later */
int lp0_log_add(lp0_log_t *l, lp0_log_record_t *r);
int lp0_log_get(lp0_log_t *l, uint32_t index, lp0_log_record_t *r); /* 0 ok, -1 missing or damaged */
int lp0_log_clear(lp0_log_t *l); /* empty at once; lp0_log_tick writes that down, then erases the old sectors, 45 ms each */
void lp0_log_tick(lp0_log_t *l); /* every tick: erases at most one sector */

/* ---- is the band on a wrist? ---- The light rests when it is not. A wrong guess must cost little, so any movement
 * brings the light back at once, and without one it looks again every five minutes. */
#define LP0_DARK_AFTER_MS 180000 /* no pulse for so long, */
#define LP0_STILL_MS 20000       /* and no movement for so long: rest */
#define LP0_REST_MS 300000       /* then look again */
#define LP0_LOOK_MS 40000        /* for so long: up to 16 s to set the light, 8 s for a first pulse, 10 s to be sure */
#define LP0_SURE 0.63f           /* share of clear pulse, fading over 10 s: 10 s without a break, or 14 s of a faint one.
                                    Noise alone looked like a pulse for up to 9 s in 40 made-up hours */
#define LP0_UNSURE 0.3f          /* above this it does not give up yet */
#define LP0_MOVED_G 0.05f        /* against the last 2 s, on any axis. Not tried on a wrist */
typedef struct {
    bool started, dark;
    float slow[3], sure;
    uint32_t since, moved, patience;
} lp0_worn_t;
/* 25 times a second. pulse: clear right now. keep: someone needs the light. Returns true when the light should be on. */
bool lp0_worn_tick(lp0_worn_t *w, uint32_t now_ms, const float g[3], bool pulse, bool keep);
/* ---- safety ---- */
typedef struct {
    bool charging, led_on, ecg_on, fault;
    uint32_t led_since, ecg_until, last_frame;
    uint8_t ecg_phase; /* 0 idle, 1 waiting for a finger, 2 recording */
    uint32_t ecg_len, lift_at;
} lp0_safety_t;
#define LP0_LED_STUCK_MS 2000
#define LP0_ECG_WAIT_MS 10000 /* how long to wait for the finger */
#define LP0_ECG_LIFT_MS 500   /* a lift longer than this ends the recording */
/* Call every 100 ms at most. Clears what must stop. Returns true if anything was switched off. */
bool lp0_safety_tick(lp0_safety_t *s, uint32_t now_ms, bool charging);
bool lp0_safety_ecg_allowed(const lp0_safety_t *s);

/* ---- protocol engine ---- */
#define LP0_ALARMS 8              /* most in the list */
#define LP0_CLOCK_SET 1700000000u /* a clock below this counts from the start of the band: nobody has told it the time */
typedef struct lp0_dev {
    void *ctx;
    void (*send)(struct lp0_dev *d, const uint8_t *frame, size_t n);
    int (*haptic)(struct lp0_dev *d, uint8_t effect);
    int (*light)(struct lp0_dev *d, const uint8_t level[4], uint16_t ms); /* 0..255 each */
    int (*battery)(struct lp0_dev *d);                                    /* show it on the four lights */
    int (*contact)(struct lp0_dev *d); /* is skin on the metal frame? 1 yes, 0 no, -1 cannot tell */
    int (*ecg)(struct lp0_dev *d, bool on);
    int (*spo2)(struct lp0_dev *d, bool on); /* red and infrared light on or off. NULL = not there */
    bool spo2_on;                            /* asked for by the phone; lp0_spo2_tick (lp0_health.h) ends it */
    void (*set_time)(struct lp0_dev *d, uint32_t unix_s, int16_t tz_min);
    int (*restart)(struct lp0_dev *d); /* start the band again in LP0_RESTART_MS. Not 0 = not now. NULL = cannot */
    bool (*room)(struct lp0_dev *d); /* may another data frame go out now? NULL = always */
    uint16_t frame_max; /* longest frame the link takes; 0 = no limit. Some phones allow 182 bytes, less than our longest */
    lp0_log_t *log;
    struct lp0_raw *raw; /* NULL = no raw log */
    lp0_safety_t *safety;
    lp0_info_t info;
    uint8_t stream, seq;
    uint32_t now_ms;
    uint32_t log_pos, log_left;
    uint32_t raw_pos, raw_left;
    int raw_len, raw_off;
    uint32_t unix_s;                 /* the clock, set by the app every tick */
    int16_t tz_min;                  /* minutes east of UTC, from the phone with every SET_TIME */
    uint32_t alarm_at, alarm_t0, alarm_buzz; /* alarm_at = clock time, 0 = none */
    uint32_t buzz_ms; /* when the motor last started */
    uint8_t alarm_effect, alarm_ring; /* of the one that waits in alarm_at, and of the one that rings */
    bool alarm_on;
    lp0_alarm_entry_t alarms[LP0_ALARMS];
    uint8_t alarms_n;
    uint32_t alarms_from, alarms_rang; /* clock time: looked at up to here, 0 = no clock yet; and the last one that rang */
} lp0_dev_t;
#define LP0_RESTART_MS 500 /* time for the answer to reach the phone: ten meetings */
uint16_t lp0_crc16(const uint8_t *d, size_t n);
size_t lp0_frame(uint8_t *out, uint8_t type, uint8_t seq, const uint8_t *pl, uint8_t n);
void lp0_event(lp0_dev_t *d, uint8_t type, const uint8_t *pl, uint8_t n);
void lp0_receive(lp0_dev_t *d, const uint8_t *frame, size_t n);
/* Call every tick. Starts the clock when the finger arrives and ends the recording when it lifts.
 * Returns true while ECG samples should be sent. */
bool lp0_ecg_tick(lp0_dev_t *d);

/* Samples were lost inside an ECG: raises the number of the next event by the blocks that are missing, as if they had been lost on the
 * way, so every kit leaves a gap of the right length. Call it with each batch of new samples; returns how many of them to throw
 * away from the front, so that the next block of 32 starts where it should. Start each recording with a zeroed place. */
typedef struct {
    bool run, gap; /* gap: set it when samples were lost, and forget the block that was not full yet */
    uint32_t t0, n;
    int skip;
} lp0_ecg_place_t;
int lp0_ecg_place(lp0_dev_t *d, lp0_ecg_place_t *p, uint32_t now_ms, int more);

/* Wake-up alarm: buzzes every 2 s for a minute, or until the phone or a double tap stops it. Call every tick.
 * It lives in memory only: after a reset the phone must send it again, as it does with the clock. */
#define LP0_ALARM_LEN_MS 60000
#define LP0_ALARM_BUZZ_MS 2000
#define LP0_ALARM_HOLD_MS 400 /* added to that pause after a tap that did not count */
#define LP0_ALARM_LATE_S 600 /* clock jumped past it by more than this: drop it, do not ring at a wrong hour */
#define LP0_ALARM_AHEAD_S (8 * 86400u)
void lp0_alarm_tick(lp0_dev_t *d);
/* The list of alarms (ALARMS), beside the single one above. An entry rings when the local clock shows its minute on one of its days, once each time:
 * - Several due at once ring as one. One that falls due while another rings starts the minute again, with its own buzz.
 * - SET_TIME forward past an entry: it still rings if it is at most LP0_ALARM_LATE_S late, else it waits for its next day.
 * - SET_TIME back by up to LP0_ALARM_LATE_S: what has rung does not ring again. Further back, the clock was wrong and all counts anew.
 * - A new time zone never makes up for a minute that it jumps over.
 * - A new list does not stop an alarm that rings, because the phone sends the list at every connection. ALARM with time 0 stops it. */
/* Clock time of the next ring from the list, 0 = none or no clock. */
uint32_t lp0_alarms_next(const lp0_dev_t *d);
/* The wearer tapped twice. Stops a ringing alarm; true = there was none, show the battery. The motor shakes the motion
   chip too, so a tap reported this soon after a buzz began is not believed: the buzz plus the 0.5 s the chip looks
   back. It does hold the next buzz off, so that a second try falls into silence. */
#define LP0_TAP_QUIET_MS 1000
bool lp0_double_tap(lp0_dev_t *d);
/* On the charger, but the battery does not fill: true after 30 minutes without a gain below 95 %.
 * The gauge is the only witness, so it cannot say why: hot, cold, metal between, pack not on right. */
typedef struct {
    bool was;
    uint8_t pct;
    uint32_t t0;
} lp0_charge_t;
#define LP0_CHARGE_WAIT_MS (30 * 60000u)
bool lp0_charge_stuck(lp0_charge_t *c, uint32_t now_ms, bool charging, uint8_t pct);

/* ---- the four lights ---- */
enum { LP0_BAR_OFF, LP0_BAR_BATTERY, LP0_BAR_CHARGING, LP0_BAR_LOW, LP0_BAR_PAIR, LP0_BAR_READY, LP0_BAR_ECG };
/* Brightness 0..100 for each light, bottom one first. ms = time since this mode began. */
void lp0_bar(uint8_t mode, uint8_t battery_pct, uint32_t ms, uint8_t out[4]);
/* Sends a few log records per call, so a sync never blocks the sensors. Returns true while busy. */
bool lp0_log_pump(lp0_dev_t *d, int budget);
bool lp0_raw_pump(lp0_dev_t *d, int budget); /* the same for raw pages, in pieces */
