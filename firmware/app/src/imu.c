#include "app.h"
#include "icm45686.h" /* private header of Zephyr's driver: it has no double tap of its own, so we talk to the chip through it */
#include "icm45686_tap.h"
#include <zephyr/drivers/sensor.h>
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(imu, LOG_LEVEL_INF);
static const struct device *const imu = DEVICE_DT_GET(DT_ALIAS(imu));
static struct k_spinlock guard;
static float sum[3];
static int count;
static atomic_t pulse, twice; /* the chip has news; the wearer tapped twice */
static atomic_t redo, beat;   /* set it up again; when the thread last came round, ms */
static void on_pulse(const struct device *d, const struct sensor_trigger *t) {
    ARG_UNUSED(d);
    ARG_UNUSED(t);
    atomic_set(&pulse, 1);
}
/* TDK's code clears the chip's memory byte by byte and sleeps 2 ms after each half: 5 s, and 1 s more for the taps. Before main nobody
 * would feed the watchdog, and it allows 4 s. So it happens here, while the main loop already runs.
 * Zephyr starts a driver that has worked no second time, so after that the steps are our own, lp0_motion_start() */
static int set_up(void) {
    static const struct sensor_trigger any = {.type = SENSOR_TRIG_MOTION, .chan = SENSOR_CHAN_ALL};
    inv_imu_device_t *chip = &((struct icm45686_data *)imu->data)->driver;
    int e = device_is_ready(imu) ? lp0_motion_start(chip) : device_init(imu);
    if (e) {
        LOG_ERR("motion sensor not answering %d", e);
        return e;
    }
    e = lp0_tap_start(chip);
    if (e || (e = sensor_trigger_set(imu, &any, on_pulse))) {
        LOG_WRN("no double tap %d", e);
    }
    return 0;
}
static void work(void *a, void *b, void *c) {
    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);
    bool ok = !set_up(); /* if not, the main loop hears nothing, reports the fault and calls imu_again() */
    for (int64_t next = k_uptime_get();; next += 1000 / LP0_IMU_HZ) {
        k_sleep(K_TIMEOUT_ABS_MS(next));
        atomic_set(&beat, (atomic_val_t)k_uptime_get_32());
        if (atomic_cas(&redo, 1, 0)) {
            ok = !set_up();
            next = k_uptime_get();
        }
        if (!ok) {
            continue;
        }
        if (atomic_cas(&pulse, 1, 0) && lp0_tap_read(&((struct icm45686_data *)imu->data)->driver) == 2) {
            atomic_set(&twice, 1);
        }
        struct sensor_value v[3];
        if (sensor_sample_fetch(imu) || sensor_channel_get(imu, SENSOR_CHAN_ACCEL_XYZ, v)) {
            continue;
        }
        k_spinlock_key_t k = k_spin_lock(&guard);
        for (int i = 0; i < 3; i++) {
            sum[i] += (float)sensor_value_to_double(&v[i]) / 9.80665f;
        }
        count++;
        k_spin_unlock(&guard, k);
    }
}
void imu_again(void) {
    atomic_set(&redo, 1);
}
bool imu_hung(void) {
    return k_uptime_get_32() - (uint32_t)atomic_get(&beat) > 2000;
}
bool imu_double_tap(void) {
    return atomic_cas(&twice, 1, 0);
}
static K_THREAD_STACK_DEFINE(stack, 1536);
static struct k_thread thread;
void imu_init(void) {
    /* above the main loop, which can be busy for some ms with flash and radio */
    k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), work, NULL, NULL, NULL,
                    CONFIG_MAIN_THREAD_PRIORITY - 1, K_FP_REGS, K_NO_WAIT);
    k_thread_name_set(&thread, "imu");
}
bool imu_take(float g[3]) {
    k_spinlock_key_t k = k_spin_lock(&guard);
    bool any = count > 0;
    for (int i = 0; i < 3 && any; i++) {
        g[i] = sum[i] / count;
    }
    sum[0] = sum[1] = sum[2] = 0;
    count = 0;
    k_spin_unlock(&guard, k);
    return any;
}
