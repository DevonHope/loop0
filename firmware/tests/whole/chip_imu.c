/* The motion chip: TDK's own code talks to a made-up one */
#include "whole.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "motion chip model: %s\n", m); exit(4); } } while (0)
#include "../icm_sim.h"
#include "icm45686.h"
struct icm45686_data imu_data;
static bool dead;
static int answer(void *c, uint8_t reg, uint8_t *b, uint32_t n) { return dead ? memset(b, 0xFF, n), 0 : rd(c, reg, b, n); }
static void wait(uint32_t us) { slept_us += (int)us; k_usleep((int32_t)us); } /* as Zephyr's driver does: 4 us become 2 ms */
void imu_power(bool on) {
    chip_reset();
    dead = !on;
    imu_data.driver = chip();
    imu_data.driver.transport.read_reg = answer;
    imu_data.driver.transport.sleep_us = wait;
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
bool imu_tapped(int times) { int was = pins; tap(times); return pins > was; }
