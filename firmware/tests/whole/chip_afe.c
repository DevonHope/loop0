/* The light and ECG chip on its SPI wires, with a wearer in front of it */
#include "whole.h"
#include <stdio.h>
#include <stdlib.h>
static int bad;
#define CHECK(c, ...) do { if (!(c)) { bad++; fprintf(stderr, "light chip model: " __VA_ARGS__); fputc('\n', stderr); } } while (0)
#include "../adpd_sim.h"
static bool on, supply;
static int fail_reg = -1; /* the next write to this register is lost on the wires */
static double wrong; /* most current ever seen on a light that should be dark */
static void sync(void) {
    if (!on) {
        power_on();
        c.lf = .97e6, c.hf = 1.04 * 32e6; /* its clocks are off, like those of any real chip */
        c.pulse_wave = pulse_at, c.heart_wave = heart_at;
        c.red = .1, c.ir = .12, c.ac_red = .0052, c.ac_ir = .0100; /* ratio 0.52 */
        on = true;
    }
    c.light = supply ? (body.worn ? .05 : .002) : 0;
    c.red = supply && body.worn ? .1 : 0, c.ir = supply && body.worn ? .12 : 0;
    c.touched[0] = body.worn, c.touched[1] = body.finger;
    double t = ns * 1e-9;
    if (t > c.t)
        advance(t - c.t);
    wrong = fmax(wrong, c.ma_slot[0][1] + c.ma_slot[0][2]); /* red or infrared in the time slot of the green ones */
}
void afe_power(bool leds) { sync(); supply = leds; }
int afe_spi(const struct spi_buf_set *t, const struct spi_buf_set *r) {
    uint8_t out[600] = {0};
    sync();
    if (!r && (t->buffers[0].buf ? ((const uint8_t *)t->buffers[0].buf)[0] << 7 | ((const uint8_t *)t->buffers[0].buf)[1] >> 1 : -1) == fail_reg)
        return fail_reg = -1, -5;
    if (!r)
        return xfer(NULL, t->buffers[0].buf, out, t->buffers[0].len);
    const uint8_t *a = t->buffers[0].buf;
    size_t n = r->buffers[1].len;
    int e = xfer(NULL, (uint8_t[600]){a[0], a[1]}, out, n + 2);
    memcpy(r->buffers[1].buf, out + 2, n);
    return e;
}
void afe_fault(const char *what, double x) {
    sync();
    if (what[0] == 'f')
        fail_reg = (int)x;
    else if (what[0] == 'r')
        power_up(), c.self_resets++; /* it starts again by itself, with nothing set */
    else if (what[0] == 'c')
        c.lf = .97e6 * x; /* its clock drifts after the start */
}
void afe_trigger(void) { sync(); trigger(); }
void afe_status(char *s, size_t n) {
    sync();
    snprintf(s, n, "red_ma=%.1f ir_ma=%.1f afe_mode=%d afe_bad=%d afe_late=%d afe_frames=%d dark_ma=%.1f led_ma=%.1f afe_runs=%d", supply && c.r[0x10] & 1 && c.r[0x10] >> 8 ? c.ma_slot[1][1] : 0, supply && c.r[0x10] & 1 && c.r[0x10] >> 8 ? c.ma_slot[2][2] : 0, c.r[0x10], bad, c.late_writes, c.bad_frames, wrong, supply && c.r[0x10] & 1 ? c.seen_led : 0, c.r[0x10] & 1);
}
