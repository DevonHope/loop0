/* The band's real main loop, app/src/main.c, on a computer: made-up light, motion, power and phone, and made-up time.
 * Each case is a band of its own, from its first start. */
#include "sim.h"
#define main band_main
#define f_read band_read /* sim.h has its own */
#define f_write band_write
#define f_erase band_erase
#include "../app/src/main.c"
#undef main
#undef f_read
#undef f_write
#undef f_erase
#include "../drivers/bq21061.h"
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            printf("FAIL %s, line %d, at %.1f s: ", title, __LINE__, ms / 1000.);                                      \
            printf(__VA_ARGS__);                                                                                       \
            puts("");                                                                                                  \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)
const struct device devs[DEV_COUNT] = {{0}, {1}, {2}, {3}, {4}, {5}, {6}};
static const char *title;
static int64_t ms;
/* the world */
static bool skin, shaking, pack, finger, sensor_dead, sensor_missing;
/* what the band did */
static bool supply, chip_on, ecg_mode, red_mode, motor = true, lamps = true; /* Zephyr starts both drivers awake */
static int64_t play_until = -1, played;
static uint8_t lamp[4];
static bool tapped;
static int imu_stuck; /* 1 = repeats itself, 2 = switched off, says 0 */
static bool gauge_dead, bright, temp_frozen; /* faults of the small parts; light beyond the scale */
static bool imu_dead, lost_now; /* the motion sensor stopped; the light sensor loses this sample */
static int motor_tap; /* the motion chip takes our own buzz for a double tap, so many ms later. 0 = no */
static int64_t tap_at = -1;
static int64_t lit_ms, chip_t0, ecg_n0;
static int vitals, ecg_frames, blood, moves, forgot;
static int64_t start_at; /* uptime when the case begins */
static bool temp_dead;
static int flash_changes;
static bool flash_dead;
static uint8_t replies[256];
static int64_t restart_asked = -1; /* when */
static bool may_restart = true;
static void (*script)(void); /* called every 40 ms, before the band's turn */
static jmp_buf out;
/* time */
int64_t k_uptime_get(void) { return ms; }
uint32_t k_uptime_get_32(void) { return (uint32_t)ms; }
int32_t k_msleep(int32_t n) {
    ms += n;
    return 0;
}
int32_t k_sleep(k_timeout_t t) {
    if (supply && chip_on)
        lit_ms += t.abs_ms > ms ? t.abs_ms - ms : 0;
    ms = t.abs_ms > ms ? t.abs_ms : ms;
    script();
    return 0;
}
int k_mutex_lock(struct k_mutex *m, k_timeout_t t) {
    (void)t;
    return m->held++;
}
int k_mutex_unlock(struct k_mutex *m) { return m->held--, 0; }
void say(const char *f, ...) { (void)f; }
/* small parts */
bool device_is_ready(const struct device *d) { return d != NULL; }
int flash_read(const struct device *d, long a, void *b, size_t n) { return (void)d, flash_dead ? -EIO : a + n > FSIZE ? (memset(b, 0xFF, n), 0) : f_read((uint32_t)a, b, n); }
int flash_write(const struct device *d, long a, const void *b, size_t n) { return (void)d, flash_changes++, FLASH.write((uint32_t)a, b, n); }
int flash_erase(const struct device *d, long a, size_t n) { return (void)d, (void)n, flash_changes++, FLASH.erase((uint32_t)a); }
int led_set_brightness(const struct device *d, uint32_t ch, uint8_t pct) {
    (void)d;
    CHECK(lamps, "a light was set while its driver sleeps");
    return lamp[ch] = pct, 0;
}
int pm_device_action_run(const struct device *d, enum pm_device_action a) {
    bool on = a == PM_DEVICE_ACTION_RESUME, *w = d->id == DEV_haptic ? &motor : &lamps;
    CHECK(d->id == DEV_haptic || d->id == DEV_light, "wrong part put to sleep");
    if (*w == on)
        return -EALREADY;
    if (d->id == DEV_haptic && !on)
        CHECK(ms >= play_until, "the buzz was cut off");
    if (d->id == DEV_light && !on)
        CHECK(!lamp[0] && !lamp[1] && !lamp[2] && !lamp[3], "the lights went out by themselves");
    return *w = on, 0;
}
int i2c_reg_read_byte_dt(const struct i2c_dt_spec *b, uint8_t reg, uint8_t *v) {
    CHECK(b->dev->id == DEV_haptic || b->dev->id == DEV_light, "wrong part");
    return *v = b->dev->id == DEV_haptic && reg == 0x0C ? ms < play_until : 0x55, 0; /* the settings never change here: supply_dips in journey.py */
}
int i2c_reg_write_byte_dt(const struct i2c_dt_spec *b, uint8_t reg, uint8_t v) {
    CHECK(0, "nothing to repair, but %d writes %02x to %02x", b->dev->id, v, reg);
    return 0;
}
int i2c_reg_read_byte(const struct device *d, uint16_t a, uint8_t reg, uint8_t *v) {
    CHECK(d->id == DEV_i2c5 && a == 8 && reg == 0xCB, "only the GreenPAK is asked like this");
    return *v = 1, 0;
}
int i2c_recover_bus(const struct device *d) { return (void)d, 0; }
int device_init(const struct device *d) { CHECK(0, "part %d runs already", d->id); return 0; }
int gpio_pin_configure_dt(const struct gpio_dt_spec *p, int f) { return (void)p, (void)f, 0; }
int gpio_pin_get_dt(const struct gpio_dt_spec *p) { return (void)p, 0; }
int sensor_sample_fetch(const struct device *d) { return (void)d, temp_dead ? -EIO : 0; }
int sensor_channel_get(const struct device *d, enum sensor_channel c, struct sensor_value *v) { return (void)d, (void)c, v->val1 = skin ? 33 : 24, v->val2 = temp_frozen ? 0 : (int32_t)(ms / 10000 % 2) * 10000, 0; }
double sensor_value_to_double(const struct sensor_value *v) { return v->val1 + v->val2 * 1e-6; }
int fuel_gauge_get_prop(const struct device *d, int p, union fuel_gauge_prop_val *v) { return (void)d, (void)p, gauge_dead ? -EIO : (v->relative_state_of_charge_pct = (uint8_t)(90 - (ms - start_at) / 600000), 0); }
int drv2605_haptic_config(const struct device *d, int s, const union drv2605_config_data *c) { return (void)d, (void)s, (void)c, 0; }
int haptics_start_output(const struct device *d) {
    (void)d;
    CHECK(motor, "buzz on a sleeping motor driver");
    if (motor_tap)
        tap_at = ms + motor_tap;
    return play_until = ms + 2300, played++, 0;
}
void dog_feed(void) {}
bool nor_start(void) { return true; }
/* power */
int power_init(void) { return 0; }
bool power_charging(void) { return pack; }
/* the charger chip, only its registers. Its watchdog is in test_bq21061.c */
static uint8_t bq_reg[256];
static int bq_w(void *a, uint8_t reg, uint8_t v) {
    (void)a;
    bq_reg[reg] = v;
    return 0;
}
static int bq_r(void *a, uint8_t reg, uint8_t *v) {
    (void)a;
    *v = bq_reg[reg];
    return 0;
}
static lp0_bq_t bq = {.write = bq_w, .read = bq_r, .ma = 65, .mv = 4200};
int power_charge_tick(uint32_t now, bool on, int16_t temp) { return lp0_bq_tick(&bq, now, on, temp); }
bool power_quiet(uint32_t now) { return lp0_bq_quiet(&bq, now); }
void power_leds(bool on) {
    CHECK(on || !chip_on || sensor_dead || sensor_missing, "the supply went before the sensor stopped");
    supply = on;
}
void power_kick(void) {}
/* motion */
void imu_init(void) {}
static int imu_agains; /* how often the band asked for a new start of the chip */
void imu_again(void) { imu_agains++; }
bool imu_double_tap(void) {
    bool t = tapped || (tap_at >= 0 && ms >= tap_at);
    if (tap_at >= 0 && ms >= tap_at)
        tap_at = -1;
    return tapped = false, t;
}
bool imu_take(float g[3]) {
    if (imu_dead)
        return false;
    for (int a = 0; a < 3; a++)
        g[a] = imu_stuck == 2 ? 0 : (a == 2) + (imu_stuck ? 0 : (shaking ? 0.2f : 0.003f) * gauss());
    return true;
}
/* the light sensor */
int afe_init(void) { return chip_on = !sensor_missing && !sensor_dead, chip_on ? 0 : -EIO; }
bool afe_simulated(void) { return false; }
float afe_speed(void) { return 1; }
int afe_light(bool on) {
    CHECK(supply, "the sensor was switched without its LED supply");
    chip_on = on;
    chip_t0 = ms;
    return 0;
}
int afe_ppg(float *green) {
    static heart_t h;
    heart(&h, 0.04, 62, 35);
    if (sensor_dead || !chip_on || lost_now)
        return lost_now = false, -EIO;
    *green = 200000 + 60 * gauss() - (skin && !pack && ms - chip_t0 > 8000 ? 1500 * ppg_wave(SINCE(h, 62)) : 0);
    return bright ? -ERANGE : 0;
}
int afe_ecg(bool on) {
    CHECK(!on || (supply && chip_on), "ECG started on a sleeping sensor");
    return ecg_mode = on, ecg_n0 = ms, 0;
}
int afe_ecg_read(int16_t *uv, int max) {
    int n = ecg_mode && chip_on && supply && max >= 10 ? 10 : 0;
    memset(uv, 0, n * sizeof *uv);
    return n;
}
int afe_contact(void) { return ecg_mode && finger; }
void afe_on_charger(bool c) { (void)c; }
int afe_spo2(bool on) {
    CHECK(!on || (supply && chip_on), "blood oxygen started on a sleeping sensor");
    return red_mode = on, 0;
}
int afe_red_ir(float v[2]) { return v[0] = 150000, v[1] = 180000, red_mode ? 0 : -EAGAIN; }
lp0_raw_t *raw_init(void) { return NULL; }
/* the phone */
int ble_init(lp0_dev_t *d, struct k_mutex *m) { return (void)d, (void)m, 0; }
bool ble_room(lp0_dev_t *d) { return (void)d, true; }
bool ble_pairing(void) { return false; }
bool ble_paired(void) { return true; }
bool ble_forget(void) { return ++forgot; }
void ble_tick(void) {}
void update_init(lp0_dev_t *d) { (void)d; }
void update_tick(uint32_t now, bool phone) { (void)now, (void)phone; }
bool update_may_restart(void) { return may_restart; }
_Noreturn void sys_reboot(int type) {
    CHECK(type == SYS_REBOOT_WARM && restart_asked >= 0, "a restart nobody asked for");
    CHECK(ms - restart_asked >= LP0_RESTART_MS && ms - restart_asked <= LP0_RESTART_MS + 80, "%d ms after the answer", (int)(ms - restart_asked));
    CHECK(!supply && !chip_on, "the light goes out first");
    longjmp(out, 1);
}
void ble_standard(uint16_t b, uint8_t p) { (void)b, (void)p; }
void ble_send(lp0_dev_t *d, const uint8_t *f, size_t n) {
    (void)d, (void)n;
    if (f[0] == LP0_EVT_VITALS) {
        vitals++;
    }
    ecg_frames += f[0] == LP0_EVT_ECG;
    blood += f[0] == LP0_EVT_SPO2;
    moves += f[0] == LP0_EVT_MOTION && f[2] == LP0_MOTION_EVENT_SIZE;
    if (f[0] & LP0_REPLY)
        replies[f[0] & 0x7F] = f[3];
}
static void phone(uint8_t cmd, const uint8_t *p, uint8_t n) {
    uint8_t b[64];
    replies[cmd] = 0xEE;
    band.now_ms = (uint32_t)ms;
    lp0_receive(&band, b, lp0_frame(b, cmd, 1, p, n));
}
#define AT(s) (ms / 40 == (int64_t)((s) * 1000) / 40)
#define END longjmp(out, 1)
static lp0_log_record_t newest(void) {
    lp0_log_record_t r = {0};
    CHECK(logbook.next > 0 && !lp0_log_get(&logbook, logbook.next - 1, &r), "no minute in the log");
    return r;
}
static void table(void) { /* left on a table for two hours, then worn */
    static int64_t at;
    if (AT(170))
        CHECK(chip_on && supply, "the light gets three minutes");
    if (AT(200))
        CHECK(!chip_on && !supply, "the light and its supply are off");
    if (AT(200))
        at = lit_ms;
    if (AT(7200)) {
        double share = (lit_ms - at) / 70000.;
        printf("main loop, two hours on a table: light on for %.0f %%\n", share);
        CHECK(share < 15, "rests, on for %.0f %%", share);
        lp0_log_record_t r = newest();
        CHECK(logbook.next >= 119, "%u minutes in the log", logbook.next);
        CHECK(!(r.flags & LP0_FLAG_WORN) && !r.hr_x10, "not worn");
        CHECK(ms / 1000 - r.time < 62, "the clock in the log stands still at %u", r.time);
        CHECK(band.info.battery_pct <= 79, "the battery figure stands still at %d", band.info.battery_pct);
        CHECK(!(band.info.flags & LP0_FLAG_SENSOR_FAULT), "resting is no fault");
        skin = shaking = true;
    }
    if (AT(7200.2))
        CHECK(chip_on && supply, "picked up: on at once");
    if (AT(7205))
        shaking = false;
    if (AT(7235))
        CHECK(band.info.flags & LP0_FLAG_WORN, "a pulse within half a minute");
    if (ms > 7300000)
        CHECK(chip_on && supply, "stays on while worn");
    if (AT(9000))
        END;
}
static void ecg_from_rest(void) {
    uint8_t len = 10;
    if (AT(250)) {
        CHECK(!chip_on, "resting");
        phone(LP0_CMD_ECG_START, &len, 1);
        CHECK(replies[LP0_CMD_ECG_START] == LP0_ST_OK, "ECG refused: %d", replies[LP0_CMD_ECG_START]);
    }
    if (AT(253))
        finger = true;
    if (AT(270)) {
        CHECK(ecg_frames > 70, "10 s of ECG, got %d frames", ecg_frames);
        phone(LP0_CMD_SPO2_START, NULL, 0);
        CHECK(replies[LP0_CMD_SPO2_START] == LP0_ST_OK, "blood oxygen refused");
    }
    if (AT(1200)) {
        CHECK(blood > 0, "blood oxygen answered");
        CHECK(!band.spo2_on && !chip_on && !supply, "rests again afterwards");
        END;
    }
}
static void watched(void) { /* the app shows live values */
    uint8_t on = LP0_STREAM_VITALS, off = 0;
    static int was;
    if (AT(250)) {
        CHECK(!chip_on, "resting");
        phone(LP0_CMD_STREAM, &on, 1);
    }
    if (AT(250.1))
        CHECK(chip_on && supply, "on for the app");
    if (AT(1000)) {
        CHECK(chip_on && vitals > 700, "stays on while someone looks, %d values", vitals);
        phone(LP0_CMD_STREAM, &off, 1);
        was = vitals;
    }
    if (AT(1200)) {
        CHECK(!chip_on && vitals == was, "rests when they stop");
        END;
    }
}
static void charger(void) {
    if (AT(250)) {
        CHECK(!chip_on, "resting");
        pack = true;
    }
    if (AT(250.2) || AT(3000))
        CHECK(chip_on, "runs on the charger, so it can learn the untouched level");
    if (AT(3000))
        pack = false;
    if (AT(3300)) {
        CHECK(!chip_on && !supply, "rests after the charger");
        END;
    }
}
static void put_on_pack(void) { /* the pack looks for metal first: the band must draw next to nothing */
    uint8_t buzz = 1;
    if (AT(20)) {
        bq_reg[0x13] = 8;
        tapped = true; /* the battery shows, and the band goes on the pack */
    }
    if (AT(21)) {
        CHECK(lamps, "lights before");
        pack = true;
    }
    if (AT(22))
        phone(LP0_CMD_HAPTIC, &buzz, 1);
    if (ms > 21080 && ms < 24400) {
        CHECK(!(lamp[0] | lamp[1] | lamp[2] | lamp[3]), "dark on the pack");
        CHECK(!played, "the motor waits");
        CHECK(bq_reg[0x13] == 8, "10 mA until the pack has looked");
    }
    if (AT(25)) {
        CHECK(bq_reg[0x13] == 52 && bq_reg[0x12] == 60, "then 65 mA to 4.2 V");
        CHECK(lamps, "and the charging lights");
        phone(LP0_CMD_HAPTIC, &buzz, 1);
    }
    if (AT(26)) {
        CHECK(played == 1, "the motor works again");
        END;
    }
}
static void hot_or_blind(void) { /* the charging current follows the temperature, and a dead sensor counts as hot */
    if (AT(5)) {
        skin = pack = true; /* 33 C */
        bq_reg[0x13] = 52;  /* the chip still knows the current of the last time */
    }
    if (AT(6))
        CHECK(bq_reg[0x13] == 8, "10 mA from the first moment on the pack");
    if (AT(20))
        CHECK(bq_reg[0x13] == 52 && bq_reg[0x65] == 0x39, "full current, not above 45 C");
    if (AT(30))
        temp_dead = true;
    if (AT(75)) {
        CHECK(bq_reg[0x13] == 8, "no temperature: 10 mA, got code %d", bq_reg[0x13]);
        CHECK(band.info.flags & LP0_FLAG_CHARGING, "still charging");
        END;
    }
}
static void minute_on_pack(void) { /* a minute ends while the pack looks for metal: writing would draw current */
    static int before;
    if (AT(58.5))
        pack = true;
    if (AT(58.6))
        before = flash_changes;
    if (AT(61.8))
        CHECK(flash_changes == before, "nothing is written in the quiet seconds");
    if (AT(63)) {
        CHECK(flash_changes > before && logbook.next == 1, "the minute is written afterwards");
        END;
    }
}
static void motion_stream(void) {
    uint8_t on = LP0_STREAM_MOTION, stop = 0;
    if (AT(250))
        phone(LP0_CMD_STREAM, &on, 1);
    if (AT(260)) {
        CHECK(moves > 240 && moves < 260, "25 a second, got %d in 10 s", moves);
        CHECK(!chip_on, "the light goes on resting");
        phone(LP0_CMD_STREAM, &stop, 1);
        phone(LP0_CMD_ECG_STOP, NULL, 0); /* nothing runs */
        CHECK(replies[LP0_CMD_ECG_STOP] == LP0_ST_OK && !ecg_n0, "a stop without a start touches nothing");
        END;
    }
}
static void forget(void) { /* only on the charger, and only four quick double taps */
    for (int i = 0; i < 6; i++)
        if (AT(10 + i))
            tapped = true;
    if (AT(20)) {
        CHECK(!forgot, "never on the wrist");
        pack = true;
    }
    for (int i = 0; i < 5; i++)
        if (AT(30 + 4 * i))
            tapped = true;
    if (AT(60))
        CHECK(!forgot, "not with slow taps");
    for (int i = 0; i < 4; i++)
        if (AT(80 + 2 * i))
            tapped = true;
    if (AT(87)) {
        CHECK(forgot == 1 && lamps && lamp[0] == 100 && lamp[3] == 100, "forgotten, and the lights say so");
        CHECK(played == 1, "and it buzzes");
        END;
    }
}
static void clock_wrap(void) { /* the short clock begins again after 49.7 days: the time of day must not */
    static uint32_t at;
    uint8_t p[6] = {0}, al[5] = {0};
    if (AT((start_at + 5000) / 1000.)) {
        uint32_t t = 1800000000;
        memcpy(p, &t, 4); /* little-endian, like the band */
        phone(LP0_CMD_SET_TIME, p, 6);
        at = t + 120;
        memcpy(al, &at, 4);
        al[4] = 1;
        band.unix_s = t;
        phone(LP0_CMD_ALARM, al, 5);
        CHECK(replies[LP0_CMD_ALARM] == LP0_ST_OK, "alarm set");
    }
    if (AT((start_at + 100000) / 1000.)) {
        CHECK((uint32_t)ms < 100000, "the short clock has begun again");
        CHECK(band.unix_s == 1800000095, "the time of day is %u", band.unix_s);
        CHECK(band.info.uptime_s > 4294967, "uptime goes on");
        CHECK(newest().time >= 1800000000, "and the log's");
    }
    if (AT((start_at + 130000) / 1000.)) {
        CHECK(played > 0, "the alarm rings");
        END;
    }
}
static void ring(uint32_t in_s) { /* clock and alarm in one go, as a program may send them */
    uint8_t p[6] = {0}, al[5] = {0};
    uint32_t t = 1800000000, at = t + in_s;
    memcpy(p, &t, 4), memcpy(al, &at, 4);
    al[4] = 1;
    phone(LP0_CMD_SET_TIME, p, 6);
    phone(LP0_CMD_ALARM, al, 5);
    CHECK(replies[LP0_CMD_ALARM] == LP0_ST_OK, "an alarm straight after the clock: %d", replies[LP0_CMD_ALARM]);
}
static void own_motor(void) { /* an alarm on the pack: its buzz must not unpair the phone, nor stop the alarm */
    static int step;
    static const int late[] = {200, 600, 900};
    int64_t t = ms - step * 150000;
    if (AT(5))
        pack = true;
    if (t / 40 == 30000 / 40) {
        motor_tap = late[step];
        played = 0;
        ring(20);
    }
    if (t / 40 == 145000 / 40) {
        CHECK(!forgot, "forgot the phone after its own buzz, %d ms late", motor_tap);
        int whole = 60000 / (motor_tap + LP0_ALARM_HOLD_MS + LP0_ALARM_BUZZ_MS + 80); /* each such tap holds the next buzz off a little */
        CHECK(played >= whole, "the alarm stopped itself after %d buzzes of %d, %d ms late", (int)played, (int)whole, (int)motor_tap);
        if (++step == 3)
            END;
    }
}
static void stop_not_forget(void) { /* double taps that stop an alarm do not count towards forgetting the phone */
    if (AT(5))
        pack = true;
    if (AT(30))
        ring(20);
    if (AT(51.6))
        tapped = true; /* stops it */
    for (int i = 0; i < 3; i++)
        if (AT(53 + 2 * i))
            tapped = true;
    if (AT(60)) {
        CHECK(played == 1 && !forgot, "%d buzzes, forgot %d", (int)played, (int)forgot);
        END;
    }
}
static void motion_dead(void) { /* the motion sensor stops while somebody sleeps, then the band comes off */
    if (ms < 1000)
        skin = true;
    if (AT(1200)) {
        CHECK(band.info.flags & LP0_FLAG_ASLEEP, "asleep");
        CHECK(!(band.info.flags & LP0_FLAG_SENSOR_FAULT), "no fault yet");
        imu_dead = true;
    }
    if (AT(1210))
        skin = false;
    if (AT(1204))
        CHECK(band.info.flags & LP0_FLAG_SENSOR_FAULT, "the phone is told");
    if (AT(1211))
        CHECK(imu_agains == 0, "not at once: it may come back by itself");
    if (AT(1230))
        CHECK(imu_agains == 1, "set up again after 10 s, %d", imu_agains);
    if (AT(1290))
        CHECK(imu_agains == 2, "after a minute more, %d", imu_agains);
    if (AT(1790))
        CHECK(imu_agains == 2, "then after ten, %d", imu_agains);
    if (AT(1800)) {
        CHECK(!(newest().flags & LP0_FLAG_ASLEEP), "nobody is there, and it sleeps on");
        imu_dead = false;
    }
    if (AT(1810)) {
        CHECK(!(band.info.flags & LP0_FLAG_SENSOR_FAULT), "it answers again");
        END;
    }
}
static void motion_stuck(void) { /* it answers, but always the same, or nothing at all: a chip that hangs, one that started again */
    static int k = 1;
    int64_t t = ms - (k - 1) * 1000000;
    if (ms < 1000)
        skin = true;
    if (t / 40 == 600000 / 40) {
        CHECK((band.info.flags & LP0_FLAG_ASLEEP) && !(band.info.flags & LP0_FLAG_SENSOR_FAULT), "asleep and well, case %d", k);
        imu_stuck = k;
    }
    if (t / 40 == 640000 / 40)
        CHECK(!(band.info.flags & LP0_FLAG_ASLEEP) && (band.info.flags & LP0_FLAG_SENSOR_FAULT), "the phone is told, case %d", k);
    if (t / 40 == 900000 / 40) {
        CHECK(!newest().rmssd_ms, "variability although nobody knows if the arm is still");
        imu_stuck = 0;
        if (++k == 3)
            END;
    }
}
static void comes_back(void) { /* the light sensor is silent for a moment: the light must not stay out until the next start */
    if (ms < 1000)
        skin = true;
    if (AT(100))
        sensor_dead = true;
    if (AT(103)) {
        CHECK(!supply && (band.info.flags & LP0_FLAG_SENSOR_FAULT), "stopped, and the phone is told");
        sensor_dead = false;
    }
    if (AT(150)) {
        CHECK(supply && (band.info.flags & LP0_FLAG_WORN) && !(band.info.flags & LP0_FLAG_SENSOR_FAULT), "a pulse again");
        bright = true;
    }
    if (AT(160)) {
        CHECK(supply && !(band.info.flags & (LP0_FLAG_SENSOR_FAULT | LP0_FLAG_WORN)), "too bright: no pulse, and no fault");
        bright = false;
    }
    if (AT(200)) {
        CHECK(band.info.flags & LP0_FLAG_WORN, "in the shade again");
        END;
    }
}
static void small_parts(void) { /* the gauge stops; the temperature sensor hangs on a good value */
    if (ms < 1000)
        skin = true;
    if (AT(30)) {
        CHECK(band.info.battery_pct > 80, "a battery figure");
        gauge_dead = true;
    }
    if (AT(80)) {
        CHECK(!band.info.battery_pct, "an old battery figure stands: %d", band.info.battery_pct);
        pack = true;
    }
    if (AT(500))
        CHECK(bq_reg[0x13] == 52, "full current: %d", bq_reg[0x13]);
    if (AT(505))
        temp_frozen = true;
    if (AT(2500)) {
        CHECK(!(band.info.flags & LP0_FLAG_NOT_CHARGING), "nobody can say that it does not charge");
        CHECK(bq_reg[0x13] == BQ_WARM_MA * 4 / 5, "a temperature that never moves: current %d", bq_reg[0x13]);
        END;
    }
}
static void old_variability(void) { /* a sample lost every 50 s: the minute of the variability never fills */
    if (ms < 1000)
        skin = true;
    if (AT(300))
        CHECK(newest().rmssd_ms > 0, "variability while all is well");
    if (ms > 300000 && AT(50 * (ms / 50000)))
        lost_now = true;
    if (AT(600)) {
        CHECK(!newest().rmssd_ms, "an old figure stands in the log: %u", newest().rmssd_ms);
        END;
    }
}
static void alarm_list(void) { /* by the local time of SET_TIME, without a phone, and held back while the pack looks for metal */
    if (AT(5)) {
        uint32_t t = 1766966400 + 6 * 3600 - 60; /* Monday 29 December 2025, 05:59 UTC: 07:59 two hours east */
        uint8_t p[6] = {(uint8_t)t, (uint8_t)(t >> 8), (uint8_t)(t >> 16), (uint8_t)(t >> 24), 120}, al[5] = {1, 480 & 255, 480 >> 8, 1, 14};
        phone(LP0_CMD_SET_TIME, p, 6);
        phone(LP0_CMD_ALARMS, al, 5); /* straight after, before the main loop's next turn */
        CHECK(replies[LP0_CMD_ALARMS] == LP0_ST_OK && lp0_alarms_next(&band) == t + 60, "Monday 08:00 there");
    }
    if (AT(64))
        CHECK(!played && !band.alarm_on, "not yet");
    if (AT(64.5))
        pack = true;
    if (AT(66.2))
        CHECK(band.alarm_on && !played, "it rings, but the motor waits for the pack");
    if (AT(71)) {
        CHECK(played >= 1, "and buzzes as soon as it may");
        END;
    }
}
static void broken(void) { /* the sensor stops answering while it is worn */
    if (ms < 1000)
        skin = true;
    if (AT(60)) {
        CHECK(band.info.flags & LP0_FLAG_WORN, "worn");
        sensor_dead = true;
    }
    if (AT(65)) {
        CHECK(!supply && (band.info.flags & LP0_FLAG_SENSOR_FAULT), "the phone is told within 5 s");
        CHECK(!(band.info.flags & LP0_FLAG_WORN), "and no old pulse stands");
        uint8_t len = 30;
        phone(LP0_CMD_ECG_START, &len, 1);
        CHECK(replies[LP0_CMD_ECG_START] == LP0_ST_NO_SENSOR, "an ECG says the sensor is out: %d", replies[LP0_CMD_ECG_START]);
        phone(LP0_CMD_SPO2_START, NULL, 0);
        CHECK(replies[LP0_CMD_SPO2_START] == LP0_ST_NO_SENSOR, "blood oxygen too: %d", replies[LP0_CMD_SPO2_START]);
        shaking = true;
    }
    static int on;
    if (ms > 65000)
        on += supply; /* it is tried again, more and more rarely, and without an answer the light's supply goes off at once */
    if (AT(1000)) {
        CHECK(on <= 3, "a sensor that does not answer had the light's supply for %d turns", on);
        CHECK(ms / 1000 - newest().time < 62, "the log goes on");
        END;
    }
}
static void drivers(void) { /* motor and light driver sleep unless they are needed */
    uint8_t buzz = 1;
    if (AT(10))
        CHECK(!motor && !lamps, "asleep: motor %d, lights %d", !motor, !lamps);
    if (AT(20))
        phone(LP0_CMD_HAPTIC, &buzz, 1);
    if (AT(21))
        CHECK(played == 1 && motor, "buzzes");
    if (AT(22))
        phone(LP0_CMD_HAPTIC, &buzz, 1); /* again before the first has ended */
    if (AT(26))
        CHECK(played == 2 && !motor, "asleep again within 2 s");
    if (AT(30))
        tapped = true;
    if (AT(31))
        CHECK(lamps && (lamp[0] | lamp[1] | lamp[2] | lamp[3]), "a double tap shows the battery");
    if (AT(37)) {
        CHECK(!lamps && !motor, "asleep after the battery was shown");
        pack = true;
    }
    if (AT(60)) {
        CHECK(lamps, "lights on the charger");
        pack = false;
    }
    if (AT(80)) {
        CHECK(!lamps && !motor, "asleep after the charger");
        END;
    }
}
static void deaf(void) { /* the minute log's flash does not answer at the start: 300 minutes on it must survive that */
    if (AT(150)) {
        CHECK(!flash_changes, "nothing is written or erased in a log that cannot be read");
        phone(LP0_CMD_LOG_INFO, NULL, 0);
        CHECK(replies[LP0_CMD_LOG_INFO] == LP0_ST_NO_SENSOR, "the phone is told");
        flash_dead = false;
    }
    if (AT(185)) {
        lp0_log_record_t r;
        for (uint32_t i = 0; i < 300; i++)
            CHECK(!lp0_log_get(&logbook, i, &r) && r.time == 5000 + i, "old minute %u", i);
        CHECK(logbook.next == 301 && !lp0_log_get(&logbook, 300, &r) && r.time < 200, "the log goes on, at %u", logbook.next);
        phone(LP0_CMD_LOG_INFO, NULL, 0);
        CHECK(replies[LP0_CMD_LOG_INFO] == LP0_ST_OK, "the phone gets it");
        END;
    }
}
static void missing(void) { /* the sensor was never there */
    shaking = true;
    if (AT(5)) {
        CHECK(!supply && (band.info.flags & LP0_FLAG_SENSOR_FAULT), "the phone is told");
        END;
    }
}
static void restart_asked_for(void) {
    if (AT(10))
        skin = true;
    if (AT(60)) {
        phone(LP0_CMD_SPO2_START, NULL, 0);
        phone(LP0_CMD_RESTART, NULL, 0);
        CHECK(replies[LP0_CMD_RESTART] == LP0_ST_BUSY, "not during a reading: %d", replies[LP0_CMD_RESTART]);
        phone(LP0_CMD_SPO2_STOP, NULL, 0);
        may_restart = false;
        phone(LP0_CMD_RESTART, NULL, 0);
        CHECK(replies[LP0_CMD_RESTART] == LP0_ST_BUSY, "not while a waiting update has too little power");
        may_restart = true;
    }
    if (AT(100)) {
        CHECK(chip_on && supply, "worn, and running on after two refusals");
        phone(LP0_CMD_RESTART, NULL, 0);
        CHECK(replies[LP0_CMD_RESTART] == LP0_ST_OK, "restart refused: %d", replies[LP0_CMD_RESTART]);
        restart_asked = ms;
    }
    if (AT(100.4))
        phone(LP0_CMD_RESTART, NULL, 0); /* a second one does not put it off */
    CHECK(ms < 102000, "no restart came");
}
static int play(const char *t, void (*s)(void)) {
    fflush(stdout);
    pid_t p = fork();
    if (!p) {
        title = t;
        script = s;
        sensor_missing = s == missing;
        if (s == clock_wrap)
            ms = start_at = 4294967296 / 40 * 40 - 60000;
        memset(fl, 0xFF, sizeof fl);
        if (s == deaf) {
            lp0_log_t l;
            lp0_log_open(&l, &flash);
            for (uint32_t i = 0; i < 300; i++) {
                lp0_log_record_t q = {.time = 5000 + i};
                lp0_log_add(&l, &q);
            }
            flash_changes = 0;
            flash_dead = true;
        }
        if (!setjmp(out))
            band_main();
        fflush(stdout);
        _exit(0);
    }
    int st;
    waitpid(p, &st, 0);
    return st != 0;
}
int main(void) {
    int bad = play("table", table) + play("ECG from rest", ecg_from_rest) + play("watched", watched) + play("charger", charger) + play("put on the pack", put_on_pack) +
              play("broken sensor", broken) + play("missing sensor", missing) + play("motor and lights", drivers) + play("charging heat", hot_or_blind) + play("minute on the pack", minute_on_pack) +
              play("motion stream", motion_stream) + play("forget the phone", forget) + play("clock after 49.7 days", clock_wrap) +
              play("own motor", own_motor) + play("stop, not forget", stop_not_forget) + play("motion sensor stops", motion_dead) +
              play("old variability", old_variability) + play("motion sensor stuck", motion_stuck) +
              play("light sensor comes back", comes_back) + play("gauge and temperature", small_parts) + play("flash that does not answer", deaf) + play("list of alarms", alarm_list) + play("restart", restart_asked_for);
    printf("main loop: %d of 23 cases failed\n", bad);
    return bad != 0;
}
