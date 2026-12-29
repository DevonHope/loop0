#include "app.h"
#include "../../drivers/bq21061.h"
#include <math.h>
#include <zephyr/app_version.h>
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/drivers/fuel_gauge.h>
#include <zephyr/drivers/haptics.h>
#include <zephyr/drivers/haptics/drv2605.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/led.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/reboot.h>
LOG_MODULE_REGISTER(loop0, LOG_LEVEL_INF);
#define DEV(a) DEVICE_DT_GET(DT_ALIAS(a))
static const struct device *const temp = DEV(skin_temp), *const gauge = DEV(gauge),
                                  *const hapt = DEV(haptic), *const light = DEV(light),
                                  *const nor = DEV(log_flash);
static bool searching; /* for the end of the log: 11 s and more if the memory is full of rubbish, and the watchdog allows 4 */
static int f_read(uint32_t a, void *b, size_t n) {
    static uint16_t count;
    if (searching && !(++count & 1023)) {
        power_kick();
        dog_feed();
    }
    return flash_read(nor, a, b, n);
}
static int f_write(uint32_t a, const void *b, size_t n) {
    return flash_write(nor, a, b, n);
}
static int f_erase(uint32_t a) {
    return flash_erase(nor, a, 4096);
}
/* Zephyr leaves the motor and the light driver awake after its start: 0.5 mA (DRV2605L p.7) and 0.25 mA (LP5562 p.5), more than
 * the rest of the band. Asleep they take 4 and 2 uA and keep their settings (p.21, p.23). So they sleep whenever they can, parts.c */
static bool motor_on;
static void motor_rest(void) { /* once a second. Asleep it would stop at once, so wait until it has played to the end (GO, p.22) */
    static const struct i2c_dt_spec bus = I2C_DT_SPEC_GET(DT_ALIAS(haptic));
    if (!motor_on || !part_ok(PART_MOTOR)) {
        return;
    }
    int64_t t = k_uptime_get();
    uint8_t go;
    int e = i2c_reg_read_byte_dt(&bus, 0x0C, &go);
    parts_asked(t);
    if (!e && !(go & 1)) {
        motor_on = !part_awake(PART_MOTOR, false);
    }
}
static const lp0_flash_t flash = {f_read, f_write, f_erase, 8u << 20, 4096};
static lp0_ppg_t ppg;
static lp0_motion_t motion;
static lp0_minute_t minute; /* average pulse for the log */
static lp0_clean_t clean;
static lp0_hrv_t hrv;
static lp0_sleep_t rest;
static lp0_spo2_t oxygen;
static lp0_log_t logbook;
static lp0_safety_t safety;
static lp0_worn_t worn;
#define LP0_IMU_GONE_MS 2000   /* no answer from the motion sensor for this long is a fault, */
#define LP0_IMU_STUCK_MS 30000 /* and so is the same answer for this long, or no weight */
#define LP0_IMU_START_MS 10000 /* but setting it up takes 6 s: until then no answer is no fault */
static bool afe_ok;
static lp0_dev_t band;
static lp0_raw_t *raw; /* NULL = no raw log */
static K_MUTEX_DEFINE(lock);
static uint32_t t0; /* unix time at boot */
static uint32_t clock_s(void) { /* 64 bits: the short counter starts again after 49.7 days */
    return t0 + (uint32_t)(k_uptime_get() / 1000);
}
/* The four lights. The main loop decides what they show; a command from the phone wins until it runs out. */
static uint8_t bar_now[4], bar_app[4], bar_mode;
static uint32_t bar_t0, bar_app_until, bar_show_until, bar_ready_until, bar_low_at;
static bool bar_app_on, bar_show_on, bar_ready_on;
static void bar_put(const uint8_t v[4]) {
    if (!part_ok(PART_LIGHTS) || !memcmp(v, bar_now, 4)) {
        return;
    }
    static const uint8_t dark[4];
    bool on = memcmp(v, dark, 4);
    if (on && !part_awake(PART_LIGHTS, true)) {
        return; /* tried again in 40 ms */
    }
    static const uint8_t ch[4] = {2, 1, 0, 3}; /* the driver counts blue, green, red, white; our lights sit on R, G, B, W */
    int e = 0;
    for (int i = 0; i < 4 && !e; i++) {
        int64_t t = k_uptime_get();
        e = led_set_brightness(light, ch[i], v[i]);
        parts_asked(t);
    }
    if (e) {
        return; /* a light may still be on. Again in 40 ms */
    }
    if (!on && !part_awake(PART_LIGHTS, false)) {
        return;
    }
    memcpy(bar_now, v, 4);
}
static bool running(bool *on, uint32_t until, uint32_t now) {
    return *on = *on && (int32_t)(now - until) < 0;
}
static void bar_tick(uint32_t now, uint8_t pct) {
    static bool was_charging;
    uint8_t v[4] = {0}, m = LP0_BAR_OFF;
    if (was_charging && !safety.charging) { /* off the charger: all four, then the battery */
        bar_ready_on = bar_show_on = true;
        bar_ready_until = now + 2000;
        bar_show_until = now + 5000;
    }
    was_charging = safety.charging;
    if (power_quiet(now)) {
        bar_put(v); /* dark: zero so far */
        return;
    }
    if (running(&bar_app_on, bar_app_until, now)) {
        bar_put(bar_app);
        return;
    }
    if (safety.ecg_phase) {
        m = LP0_BAR_ECG;
    } else if (ble_pairing()) {
        m = LP0_BAR_PAIR;
    } else if (safety.charging) {
        m = LP0_BAR_CHARGING;
    } else if (running(&bar_ready_on, bar_ready_until, now)) {
        m = LP0_BAR_READY;
    } else if (running(&bar_show_on, bar_show_until, now)) {
        m = LP0_BAR_BATTERY;
    } else if (pct && pct < 10) { /* 0 means the gauge has not answered */
        m = LP0_BAR_LOW;
        if (now - bar_low_at > 60000) {
            bar_low_at = bar_t0 = now;
        }
    }
    if (m != bar_mode) {
        bar_mode = m;
        bar_t0 = now;
    }
    lp0_bar(m, pct, now - bar_t0, v);
    bar_put(v);
}
static int do_light(lp0_dev_t *d, const uint8_t level[4], uint16_t ms) {
    if (!part_ok(PART_LIGHTS)) {
        return -1;
    }
    for (int i = 0; i < 4; i++) {
        bar_app[i] = level[i] * 100 / 255;
    }
    bar_app_on = true;
    bar_app_until = d->now_ms + MIN(ms, 5000);
    return 0;
}
static int do_battery(lp0_dev_t *d) {
    if (!part_ok(PART_LIGHTS)) {
        return -1;
    }
    bar_show_on = true;
    bar_show_until = d->now_ms + 3000;
    return 0;
}
static int do_contact(lp0_dev_t *d) {
    ARG_UNUSED(d);
    return afe_contact();
}
static int do_haptic(lp0_dev_t *d, uint8_t effect) {
    if (power_quiet(d->now_ms) || !part_start(PART_MOTOR)) { /* an alarm tries again 2 s later */
        return -1;
    }
    static struct drv2605_rom_data rom;
    rom = (struct drv2605_rom_data){
        .trigger = DRV2605_MODE_INTERNAL_TRIGGER, .library = DRV2605_LIBRARY_LRA, .seq_regs = {effect, 0}};
    union drv2605_config_data c = {.rom_data = &rom};
    motor_on = true;
    if (!part_awake(PART_MOTOR, true)) {
        return -1;
    }
    int64_t t = k_uptime_get();
    int e = drv2605_haptic_config(hapt, DRV2605_HAPTICS_SOURCE_ROM, &c);
    e = e ? e : haptics_start_output(hapt);
    parts_asked(t);
    return e ? -1 : 0;
}
/* The pulse light and its supply, on or resting. After a fault it stays off until light_retry has started the sensor anew. */
static void light_set(bool on, uint32_t now) {
    if (on == safety.led_on || safety.fault || !afe_ok) {
        return;
    }
    if (on) {
        power_leds(true); /* the front end wants its LED supply present */
        k_msleep(5);
        lp0_ppg_init(&ppg);
        clean = (lp0_clean_t){0};
        safety.led_since = safety.last_frame = now;
    }
    int e = afe_light(on);
    if (e) {
        LOG_ERR("light %d: %d", on, e); /* no samples will come: the safety tick reports the fault */
    }
    if (!on) {
        power_leds(false);
    }
    safety.led_on = on;
}
/* A sensor did not answer, or fell silent: one bad moment on the wires, or a chip that started again by itself. Set it up from the beginning, see retry().
 * Until the light sensor works its LED supply is on for a blink of 0.6 s only */
static void light_retry(uint32_t now) {
    static retry_t r;
    if (!retry(&r, safety.fault || !afe_ok, safety.charging, now)) { /* on the pack the supply is cut from outside */
        return;
    }
    power_leds(true);
    k_msleep(5);
    afe_ok = afe_init() == 0;
    if (!afe_ok) {
        power_leds(false);
        return;
    }
    LOG_WRN("front end started again");
    now = k_uptime_get_32();
    lp0_ppg_init(&ppg);
    clean = (lp0_clean_t){0};
    safety.fault = false;
    safety.led_on = true;
    safety.led_since = safety.last_frame = now;
}
static int do_ecg(lp0_dev_t *d, bool on) {
    if (on) {
        light_set(true, d->now_ms); /* it may be resting, and the ECG comes in with the light samples */
    }
    return afe_ecg(on);
}
static int do_spo2(lp0_dev_t *d, bool on) {
    if (on) {
        light_set(true, d->now_ms);
        oxygen.run = false; /* a stop and a start between two turns: still a new reading */
    }
    return afe_spo2(on);
}
static void do_time(lp0_dev_t *d, uint32_t u, int16_t tz) {
    ARG_UNUSED(d);
    ARG_UNUSED(tz); /* the core keeps it for the alarms; everything else here is in UTC */
    t0 = u - (uint32_t)(k_uptime_get() / 1000);
    if (raw) {
        lp0_raw_clock(raw, clock_s(), k_uptime_get_32());
    }
}
static bool log_open(void) {
    searching = true;
    bool ok = nor_start() && lp0_log_open(&logbook, &flash) == 0;
    searching = false;
    return ok;
}
/* Asked for by the phone. The answer goes out first */
static bool restart_on;
static uint32_t restart_at;
static int do_restart(lp0_dev_t *d) {
    if (!update_may_restart()) {
        return -1;
    }
    if (!restart_on) {
        restart_on = true;
        restart_at = d->now_ms + LP0_RESTART_MS;
    }
    return 0;
}
static void restart_tick(uint32_t now) { /* with the lock held, so nothing is half written to a log */
    if (restart_on && (int32_t)(now - restart_at) >= 0) {
        if (raw) {
            lp0_raw_flush(raw); /* the page that is not full yet */
        }
        light_set(false, now); /* dark before the processor lets go of its pins */
        sys_reboot(SYS_REBOOT_WARM);
    }
}
/* On the charger, four double taps within 10 s make the band forget its phone. Somebody has to hold the band and its pack for that */
static bool forget_tap(uint32_t now) {
    static uint32_t at[4];
    static uint8_t n;
    if (!safety.charging) {
        n = 0;
        return false;
    }
    if (n && now - at[0] > 10000) { /* start again with the ones that still count */
        uint8_t k = 0;
        for (uint8_t i = 0; i < n; i++) {
            if (now - at[i] <= 10000) {
                at[k++] = at[i];
            }
        }
        n = k;
    }
    at[n++] = now;
    if (n < 4) {
        return false;
    }
    n = 0;
    return true;
}
int main(void) {
    int e = power_init();
    if (e) {
        LOG_ERR("power pins %d", e);
    }
    dog_feed(); /* it runs since before the drivers, start.c */
    lp0_ppg_init(&ppg);
    lp0_sleep_reset(&rest);
    imu_init();
    bool log_ok = log_open();
    raw = raw_init();
    dog_feed();
    parts_init();
    power_leds(true); /* the front end wants its LED supply present; its own LED drivers are still off */
    k_msleep(5);
    afe_ok = afe_init() == 0;
    if (!afe_ok) {
        power_leds(false);
    }
    band = (lp0_dev_t){.send = ble_send,
                       .haptic = do_haptic,
                       .light = do_light,
                       .battery = do_battery,
                       .contact = do_contact,
                       .ecg = do_ecg,
                       .spo2 = do_spo2,
                       .set_time = do_time,
                       .restart = do_restart,
                       .room = ble_room,
                       .log = log_ok ? &logbook : NULL,
                       .raw = raw,
                       .safety = &safety};
    band.info.fw_major = APP_VERSION_MAJOR; /* the file VERSION, also signed into the update */
    band.info.fw_minor = APP_VERSION_MINOR;
    update_init(&band);
    /* E6: a load switch raises the radio's supply slowly (Ambiq ERR125). Give it 10 ms from power-up at the very least */
    k_msleep(20);
    e = ble_init(&band, &lock);
    LOG_INF("radio %d, log %d, raw log %d, front end %d%s", e, log_ok, raw != NULL, afe_ok,
            afe_simulated() ? " (simulated signals)" : "");
    if (afe_ok) {
        safety.led_on = true;
        safety.led_since = safety.last_frame = k_uptime_get_32();
    }
    uint32_t tick = 0, steps0 = 0;
    bool ecg_was = false, charging_was = false, oxygen_was = false;
    int16_t ecg[64];
    int en = 0;
    lp0_vitals_t v = {0};
    lp0_charge_t charge = {0};
    uint32_t temp_at = 0, gauge_at = 0; /* last answers of the temperature sensor and the gauge */
    bool temp_ok = false, minute_due = false;
    int64_t turn_was = k_uptime_get();
    uint32_t hold = 0;    /* until this turn a missing light sample is filled in */
    bool excused = false; /* the light sensor's silence was our own, once */
    for (int64_t next = turn_was;; next += 1000 / LP0_PPG_HZ) {
        k_sleep(K_TIMEOUT_ABS_MS(next));
        k_mutex_lock(&lock, K_FOREVER);
        int64_t at = k_uptime_get(), late = at - next, gap = at - turn_was;
        uint32_t now = (uint32_t)at;
        turn_was = at;
        band.now_ms = now;
        ble_tick();
        tick++;
        if (gap > 50) { /* the light chip holds one sample, so some are gone. The turns to come catch up */
            lp0_hrv_restart(&hrv);
            hold = tick + (uint32_t)(gap / 40) + 2;
        }
        if (late > 500) { /* too much to catch up. Start again from now */
            uint32_t n = (uint32_t)late / 40;
            minute_due |= tick % (60 * LP0_PPG_HZ) + n >= 60 * LP0_PPG_HZ;
            tick += n;
            next += n * 40;
            hold = 0;
            lp0_ppg_init(&ppg);
            clean = (lp0_clean_t){0};
            if (!excused) { /* nobody asked the sensor meanwhile. It gets its 2 s from now on */
                safety.last_frame = now;
                excused = true;
            }
        }
        bool led_was = safety.led_on;
        lp0_safety_tick(&safety, now, power_charging());
        if (led_was && !safety.led_on) {
            power_leds(false);
            LOG_ERR("front end stopped, LEDs off");
        }
        light_retry(now);
        parts_tick(now, power_quiet(now) || safety.ecg_phase);
        static bool charge_bad;
        /* a sensor that is stuck still answers. A real one flickers in its last digit: 10 minutes without that, and the cell gets the warm current */
        static int16_t temp_was;
        static uint32_t temp_new;
        if (v.temp_c100 != temp_was || !safety.charging) {
            temp_was = v.temp_c100;
            temp_new = now;
        }
        bool temp_stuck = now - temp_new > 600000 && v.temp_c100 > 0 && v.temp_c100 < BQ_WARM_C100;
        temp_ok = temp_ok && now - temp_at < 30000; /* three answers missed */
        if (!temp_ok) {
            v.temp_c100 = 0; /* not known: no old figure left standing, and slow charging */
        }
        bool bad = power_charge_tick(now, safety.charging, temp_stuck ? BQ_WARM_C100 : v.temp_c100) < 0;
        if (bad && !charge_bad) {
            LOG_ERR("charger chip does not take the current");
        }
        charge_bad = bad;
        afe_on_charger(safety.charging);
        bool ecg_live = lp0_ecg_tick(&band); /* switches the ECG off when it must end */
        band.unix_s = clock_s();
        if (raw) {
            lp0_raw_clock(raw, band.unix_s, now);
        }
        lp0_alarm_tick(&band);
        if (imu_double_tap()) {
            /* first of all: a tap that stops an alarm, or that our own motor made, is no wish to forget the phone */
            if (!lp0_double_tap(&band)) {
                ;
            } else if (forget_tap(now)) {
                static const uint8_t all[4] = {255, 255, 255, 255};
                LOG_INF("paired phone forgotten: %d", ble_forget());
                do_light(&band, all, 2000);
                band.buzz_ms = now;
                do_haptic(&band, 1);
            } else {
                bar_show_on = true;
                bar_show_until = now + 5000;
            }
        }
        bool stuck = lp0_charge_stuck(&charge, now, safety.charging && v.battery_pct, v.battery_pct);
        bar_tick(now, v.battery_pct);
        static float g[3]; /* the last known one, if the sensor misses a turn */
        static uint32_t imu_at, imu_new;
        static bool still_there; /* not yet */
        if (imu_take(g)) {
            /* a chip that hangs repeats itself to the last digit; one that started again by itself is switched off and says 0 */
            static float last[3];
            static uint32_t weight_at;
            bool same = !memcmp(last, g, sizeof g), weightless = g[0] * g[0] + g[1] * g[1] + g[2] * g[2] < 0.09f;
            memcpy(last, g, sizeof g);
            if (!same) {
                imu_new = now;
            }
            if (!weightless) {
                weight_at = now;
            }
            if (now - imu_new < LP0_IMU_STUCK_MS && now - weight_at < LP0_IMU_STUCK_MS) {
                imu_at = now;
                still_there = true;
            }
            lp0_motion_push(&motion, g[0], g[1], g[2]);
            lp0_sleep_push(&rest, g, worn.sure > LP0_SURE); /* a pulse that lasts: noise has a clear second now and then */
            if (raw && !safety.charging) {
                lp0_raw_acc(raw, now, g[0], g[1], g[2]);
            }
            if (band.stream & LP0_STREAM_MOTION) {
                int16_t q[3];
                for (int i = 0; i < 3; i++) {
                    q[i] = (int16_t)CLAMP(lroundf(g[i] * 4096), INT16_MIN, INT16_MAX);
                }
                lp0_motion_event_t m = {.uptime_ms = now, .x = q[0], .y = q[1], .z = q[2]};
                uint8_t b[LP0_MOTION_EVENT_SIZE];
                lp0_motion_event_pack(&m, b);
                lp0_event(&band, LP0_EVT_MOTION, b, sizeof b);
            }
        }
        if (still_there && now - imu_at > LP0_IMU_GONE_MS) { /* stopped: nobody is asleep on old figures */
            still_there = false;
            lp0_sleep_reset(&rest);
            LOG_ERR("motion sensor stopped");
        }
        bool imu_bad = !still_there && k_uptime_get() > LP0_IMU_START_MS;
        static retry_t imu_r;
        if (retry(&imu_r, imu_bad, false, now)) {
            imu_again();
        }
        light_set(lp0_worn_tick(&worn, now, g, safety.led_on && !safety.charging && ppg.conf > 0.45f,
                                safety.charging || safety.ecg_phase || band.spo2_on || (band.stream & ~LP0_STREAM_MOTION)), now);
        if (safety.charging) {
            lp0_sleep_reset(&rest);
        }
        if (safety.charging || !safety.led_on) { /* no old number left standing */
            lp0_hrv_restart(&hrv);
            v.rmssd_ms = 0;
        }
        static uint32_t hrv_at;
        if (now - hrv_at > 2 * 60000 + 5000) { /* lost samples start the minute again. Two without a result: the old one is too old */
            v.rmssd_ms = 0;
        }
        bool moving = motion.activity > LP0_MOVING;
        bool still = !moving && !clean.on && still_there; /* nobody knows: then it does not count as still */
        float green = 0;
        bool fresh = false;
        int got = safety.led_on ? afe_ppg(&green) : -EIO;
        if (got && got != -EAGAIN) {
            lp0_hrv_restart(&hrv); /* samples were lost */
        }
        if (got == -ERANGE) { /* too much light on the sensor: it works, but this is no measurement */
            safety.last_frame = now;
            ppg.conf = 0;
        }
        static float last_green;
        if (got == -EAGAIN && (int32_t)(hold - tick) > 0 && last_green > 0) { /* the pulse counts samples as time: give it the last one again */
            fresh = lp0_ppg_push(&ppg, lp0_clean_push(&clean, last_green, g));
        }
        if (got == 0) {
            safety.last_frame = now;
            excused = false;
            last_green = green;
            fresh = lp0_ppg_push(&ppg, lp0_clean_push(&clean, green, g));
            /* beat times come from the light as measured: the motion filter would shift them */
            if (!safety.charging && lp0_hrv_push(&hrv, green, still, ppg.conf > 0.45f ? ppg.hr : 0)) {
                v.rmssd_ms = (uint16_t)lroundf(hrv.rmssd);
                hrv_at = now;
                if (band.stream & LP0_STREAM_VITALS) {
                    lp0_hrv_event_t q = {.time = band.unix_s,
                                   .hr_x10 = (uint16_t)(hrv.hr * 10 * afe_speed()),
                                   .rmssd_x10 = (uint16_t)(hrv.rmssd * 10),
                                   .sdnn_x10 = (uint16_t)(hrv.sdnn * 10),
                                   .pnn50 = (uint8_t)hrv.pnn50,
                                   .beats = hrv.beats,
                                   .good_pct = hrv.good_pct};
                    uint8_t b[LP0_HRV_EVENT_SIZE];
                    lp0_hrv_event_pack(&q, b);
                    lp0_event(&band, LP0_EVT_HRV, b, sizeof b);
                }
            }
            if (raw && !safety.charging) {
                lp0_raw_ppg(raw, now, (uint32_t)green);
            }
            if (band.stream & LP0_STREAM_PPG) {
                uint32_t q[2] = {now, (uint32_t)green};
                lp0_event(&band, LP0_EVT_PPG, (uint8_t *)q, 8);
            }
        }
        float tri[3] = {green};
        bool all3 = got == 0 && band.spo2_on && afe_red_ir(tri + 1) == 0;
        if (all3 && raw && !safety.charging) { /* kept as measured: a study needs these, not our estimate */
            lp0_raw_red_ir(raw, now, (uint32_t)tri[1], (uint32_t)tri[2]);
        }
        lp0_spo2_tick(&band, &oxygen, all3 ? tri : NULL, still, ppg.conf);
        static lp0_ecg_place_t place;
        if (!ecg_live) {
            place = (lp0_ecg_place_t){0};
        } else if (got && got != -EAGAIN) { /* samples are gone. The phone must not join the two sides */
            place.gap = true;
            en = 0;
        }
        int more = afe_ecg_read(ecg + en, ARRAY_SIZE(ecg) - en);
        int drop = lp0_ecg_place(&band, &place, now, more);
        memmove(ecg + en, ecg + en + drop, (more - drop) * 2);
        en += more - drop;
        if (!ecg_live) {
            en = 0;
        }
        if (en >= 32) {
            lp0_event(&band, LP0_EVT_ECG, (uint8_t *)ecg, 64);
            if (raw) { /* kept on the band too: a weak link no longer costs samples */
                lp0_raw_ecg(raw, now, ecg, 32);
            }
            en -= 32;
            memmove(ecg, ecg + 32, en * 2);
        }
        if (tick % LP0_PPG_HZ == 2) {
            motor_rest();
        }
        if (tick % (10 * LP0_PPG_HZ) == 1) {
            struct sensor_value t;
            union fuel_gauge_prop_val p;
            int64_t asked = k_uptime_get();
            if (part_ok(PART_TEMP) && !sensor_sample_fetch(temp) &&
                !sensor_channel_get(temp, SENSOR_CHAN_AMBIENT_TEMP, &t)) {
                v.temp_c100 = (int16_t)(sensor_value_to_double(&t) * 100);
                temp_at = now;
                temp_ok = true;
            }
            parts_asked(asked);
            asked = k_uptime_get();
            if (part_ok(PART_GAUGE) &&
                !fuel_gauge_get_prop(gauge, FUEL_GAUGE_RELATIVE_STATE_OF_CHARGE_PCT, &p)) {
                v.battery_pct = p.relative_state_of_charge_pct;
                gauge_at = now;
            } else if (now - gauge_at > 30000) {
                v.battery_pct = 0; /* not known */
            }
            parts_asked(asked);
        }
        if (!safety.led_on || got == -ERANGE) { /* resting, broken or blinded: the phone and the log still need the time, battery and flags */
            ppg.conf = 0;
            fresh = tick % LP0_PPG_HZ == 0;
        }
        if (fresh) {
            v.time = band.unix_s;
            /* on the pack the light has no supply. Whatever looks like a pulse there is none */
            v.hr_x10 = ppg.conf > 0.45f && worn.sure > LP0_UNSURE && !safety.charging ? (uint16_t)(ppg.hr * 10 * afe_speed()) : 0;
            lp0_minute_push(&minute, v.hr_x10);
            v.steps = motion.steps;
            v.confidence = (uint8_t)(ppg.conf * 100);
            v.flags = (safety.charging ? LP0_FLAG_CHARGING : 0) | (v.hr_x10 ? LP0_FLAG_WORN : 0) |
                      (moving ? LP0_FLAG_MOVING : 0) | (afe_simulated() ? LP0_FLAG_SIMULATED : 0) |
                      (safety.fault || !afe_ok || imu_bad || (!v.hr_x10 && parts_guard_bad(now)) ? LP0_FLAG_SENSOR_FAULT : 0) | (stuck ? LP0_FLAG_NOT_CHARGING : 0) |
                      (rest.asleep && !safety.charging ? LP0_FLAG_ASLEEP : 0);
            band.info.flags = v.flags;
            band.info.battery_pct = v.battery_pct;
            band.info.uptime_s = (uint32_t)(k_uptime_get() / 1000);
            if (band.stream & LP0_STREAM_VITALS) {
                uint8_t b[LP0_VITALS_SIZE];
                lp0_vitals_pack(&v, b);
                lp0_event(&band, LP0_EVT_VITALS, b, sizeof b);
            }
            ble_standard(v.hr_x10 / 10, v.battery_pct);
        }
        bool may_write = !power_quiet(now); /* writing draws current the pack would take for metal */
        minute_due = minute_due || tick % (60 * LP0_PPG_HZ) == 0;
        if (minute_due && may_write && !log_ok) { /* its memory did not answer. Once a minute: a dead one takes 0.6 s to say so */
            log_ok = log_open();
            band.log = log_ok ? &logbook : NULL;
            minute_due = log_ok;
            if (!log_ok) { /* that minute is lost. The next one that is kept must not hold its pulse and steps too */
                lp0_minute_take(&minute);
                steps0 = motion.steps;
            }
        }
        if (minute_due && may_write) {
            minute_due = false;
            uint16_t hr = lp0_minute_take(&minute);
            lp0_log_record_t r = {.time = v.time,
                                  .hr_x10 = hr,
                                  .rmssd_ms = v.rmssd_ms,
                                  .temp_c100 = v.temp_c100,
                                  .steps = (uint16_t)(motion.steps - steps0),
                                  .confidence = v.confidence,
                                  .flags = (uint8_t)((v.flags & ~LP0_FLAG_WORN) | (hr ? LP0_FLAG_WORN : 0))};
            if (lp0_log_add(&logbook, &r)) {
                LOG_WRN("log write failed");
            } else {
                steps0 = motion.steps; /* else they count in the next minute */
            }
        }
        static retry_t raw_r;
        if (retry(&raw_r, !raw || raw->state == LP0_RAW_DEAD, !may_write || safety.ecg_phase, now)) {
            band.raw = raw = raw_init();
        }
        static bool flush_due; /* put on the pack: save what is left, after its quiet start */
        flush_due = safety.charging && (flush_due || !charging_was);
        if (raw) {
            flush_due = flush_due || (ecg_was && !ecg_live) || (oxygen_was && !band.spo2_on);
            if (may_write) {
                if (flush_due) {
                    lp0_raw_flush(raw);
                    flush_due = false;
                }
                lp0_raw_tick(raw);
            }
            lp0_raw_pump(&band, 4);
        }
        ecg_was = ecg_live;
        oxygen_was = band.spo2_on;
        charging_was = safety.charging;
        if (log_ok && may_write && tick % (safety.led_on ? LP0_PPG_HZ : 5) == 0) { /* a sector takes up to 0.1 s, and the pulse should lose little */
            lp0_log_tick(&logbook);
        }
        lp0_log_pump(&band, 8); /* as many as ble_room lets through: a day of minutes in about 7 s */
        update_tick(now, ble_paired());
        restart_tick(now);
        power_kick();
        dog_feed();
        k_mutex_unlock(&lock);
    }
    return 0;
}
