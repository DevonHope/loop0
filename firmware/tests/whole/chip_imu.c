/* The motion chip: TDK's own code talks to a made-up one */
#include "whole.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "motion chip model: %s\n", m); exit(4); } } while (0)
#include "../icm_sim.h"
#include "icm45686.h"
struct icm45686_data imu_data;
static bool dead, bus_bad;
static int answer(void *c, uint8_t reg, uint8_t *b, uint32_t n) { return bus_bad ? -5 : dead ? memset(b, 0xFF, n), 0 : rd(c, reg, b, n); }
static int order(void *c, uint8_t reg, const uint8_t *b, uint32_t n) { return bus_bad ? -5 : dead ? 0 : w(c, reg, b, n); }
static void nap(uint32_t us) { slept_us += (int)us; k_usleep((int32_t)us); } /* as Zephyr's driver does: 4 us become 2 ms */
void imu_power(bool on) {
    chip_reset();
    dead = !on;
    imu_data.driver = chip();
    imu_data.driver.transport.read_reg = answer;
    imu_data.driver.transport.write_reg = order;
    imu_data.driver.transport.sleep_us = nap;
}
/* What icm45686_init() of Zephyr 4.5.1 does to the chip, in its order and with its waits. Left out: the gyroscope, which is off, and the
 * filters for the mode with low noise, which is not used */
int imu_driver(void) {
    inv_imu_device_t *s = &imu_data.driver;
    static const inv_imu_int_pin_config_t wire = {.int_polarity = INTX_CONFIG2_INTX_POLARITY_HIGH, .int_mode = INTX_CONFIG2_INTX_MODE_PULSE, .int_drive = INTX_CONFIG2_INTX_DRIVE_PP};
    uint8_t who = 0;
    int e = icm456xx_soft_reset(s);
    if (e || (e = icm456xx_get_who_am_i(s, &who)) || who != INV_IMU_WHOAMI)
        return e ? e : -ENODEV;
    e |= icm456xx_set_accel_mode(s, PWR_MGMT0_ACCEL_MODE_LP);
    e |= icm456xx_set_accel_frequency(s, ACCEL_CONFIG0_ACCEL_ODR_100_HZ);
    e |= icm456xx_set_accel_fsr(s, ACCEL_CONFIG0_ACCEL_UI_FS_SEL_8_G);
    e |= icm456xx_set_pin_config_int(s, INV_IMU_INT1, &wire);
    e |= icm456xx_edmp_disable(s);
    k_msleep(100);
    return e | icm456xx_edmp_init_apex(s);
}
/* 0: well again, after its supply was gone. 1: it resets itself. 2: silent. 3: errors on the bus */
void imu_fault(int how) {
    if (how < 2)
        chip_reset();
    dead = how == 2, bus_bad = how == 3;
}
/* What Zephyr's driver makes of this many g: it counts with 8 g, whatever the chip is set to */
int imu_sample(float g[3]) {
    if (bus_bad)
        return -5;
    bool on = !dead && (r[PWR_MGMT0] & 3) == PWR_MGMT0_ACCEL_MODE_LP;
    for (int i = 0; i < 3; i++)
        g[i] = dead ? -1 / 4096.f : on ? ldexpf(g[i], (r[ACCEL_CONFIG0] >> 4 & 7) - ACCEL_CONFIG0_ACCEL_UI_FS_SEL_8_G) : 0;
    return 0;
}
bool imu_tapped(int times) { int was = pins; tap(times); return pins > was; }
