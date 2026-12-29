/* The motion chip of the other tests, on its real wires: first byte = register, top bit = read (DS-000577) */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
void say(const char *f, ...);
#define fprintf(f, ...) say(__VA_ARGS__) /* the model's complaints: written down here, no reason to stop */
#define exit(n) (void)0
#include "../whole/chip_imu.c"
#undef fprintf
#undef exit
float noise(void);
#include "rig.h"
int imu_wire(const uint8_t *t, size_t tn, uint8_t *b, size_t rn) {
    memset(b, 0xFF, rn);
    if (!(t[0] & 0x80)) return order(NULL, t[0], t + 1, (uint32_t)(tn - 1));
    uint8_t a = t[0] & 0x7F;
    if (a <= 5) { /* a new sample */
        double y = sqrt(1 - body.z * body.z), g[3] = {body.shake * noise(), y + body.shake * noise(), body.z + body.shake * noise()};
        bool on = (r[PWR_MGMT0] & 3) == PWR_MGMT0_ACCEL_MODE_LP;
        for (int i = 0; i < 3; i++) {
            int16_t v = (int16_t)(on ? g[i] * 32768 / ldexp(32, -(r[ACCEL_CONFIG0] >> 4 & 7)) : 0);
            r[2 * i] = (uint8_t)v, r[2 * i + 1] = (uint8_t)(v >> 8);
        }
    }
    return answer(NULL, a, b + 1, (uint32_t)(rn - 1));
}
int imu_pulses(void) { return pins; }
void imu_tap(int n) { imu_tapped(n); }
int32_t k_usleep(int32_t us) { return us; }
int32_t k_msleep(int32_t ms) { return ms; }
