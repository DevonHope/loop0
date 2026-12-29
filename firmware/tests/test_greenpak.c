/* The GreenPAK watchdog alone, without the band: the chip model of whole/chip_gpak.c runs the 256 bytes that go into the real chip.
 *   make greenpak                      checks every case at the slowest, usual and fastest clock (SLG46826 datasheet p.26)
 *   ./test_greenpak watchdog.vcd       the same, and writes the first case as curves for GTKWave or any other VCD viewer */
#include "whole/gpak.h"
#include "../greenpak/loop0_greenpak_programmer/loop0_greenpak_image.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
static int checks, failed;
static void ok(bool good, const char *what, double got) {
    checks++;
    if (!good)
        failed++, printf("FAIL %s: %.4f\n", what, got);
}

/* one run: signals from a table, every change of the outputs kept */
struct level { double at; int kick, allowed, no_charger; }; /* kick: 0, 1 = stands still, 2 = changes every 40 ms, 3 = every 3 s */
struct change { double at; char pin; int v; };
static struct change got[256];
static int n;
static FILE *vcd;
static void show(double t, char id, int v) {
    static double last = -1;
    if (!vcd)
        return;
    if (t != last)
        fprintf(vcd, "#%.0f\n", t * 1e6), last = t;
    fprintf(vcd, "%d%c\n", v, id);
}
static void run(double hz, const struct level *l, double seconds) {
    static const char id[] = "KAC2LR";
    int now[6] = {-1, -1, -1, -1, -1, -1};
    double t = 0, turn = 0;
    int kick = 0;
    gpak_power(hz, false), n = 0;
    while (t < seconds) {
        while (l[1].at && l[1].at <= t + 1e-9)
            l++, turn = t;
        if (l->kick < 2)
            kick = l->kick;
        else if (t >= turn - 1e-9)
            kick = !kick, turn = t + (l->kick == 2 ? .04 : 3);
        const struct gpak *g = gpak_pins(kick, l->no_charger, l->allowed);
        int is[6] = {kick, l->allowed, l->no_charger, g->light, !g->tripped, !g->reset};
        for (int i = 0; i < 6; i++)
            if (is[i] != now[i]) {
                if (i > 2 && now[i] >= 0 && n < 256)
                    got[n++] = (struct change){t, id[i], is[i]};
                show(t, id[i], now[i] = is[i]);
            }
        double next = seconds, d = gpak_next();
        if (l->kick > 1 && turn < next)
            next = turn;
        if (l[1].at && l[1].at < next)
            next = l[1].at;
        if (d < 1e6 && t + d < next)
            next = t + d;
        gpak_pass(next - t > 1e-9 ? next - t : 1e-9), t = next;
    }
}
static double when(char pin, int v, int nth) { /* the n-th time a pin went to v. -1 = never */
    for (int i = 0; i < n; i++)
        if (got[i].pin == pin && got[i].v == v && !nth--)
            return got[i].at;
    return -1;
}
static void between(const char *what, double x, double lo, double hi) { ok(x >= lo && x <= hi, what, x); }

static void cases(double hz) {
    double slow = 2048 / hz;
    /* the band hangs: kicks from 0.5 to 6 s. The LEDs are allowed from 1 s on, a charger comes at 4 s for half a second */
    static const struct level hang[] = {{0, 0, 0, 1}, {.5, 2, 0, 1}, {1, 2, 1, 1}, {4, 2, 1, 0}, {4.5, 2, 1, 1}, {6, 1, 1, 1}, {0, 0, 0, 0}};
    run(hz, hang, 30);
    between("light on once allowed", when('2', 1, 0), .999, 1.001);
    between("light off with the charger there", when('2', 0, 0), 3.999, 4.001);
    between("light on again", when('2', 1, 1), 4.499, 4.501);
    double last = 5.98, dark = when('2', 0, 1), told = when('L', 0, 0), down = when('R', 0, 0), up = when('R', 1, 0);
    between("light off after the last kick", dark - last, .95 * slow, 1.06 * slow);
    ok(dark == told, "the processor is told at the same moment", told);
    between("reset after the last kick", down - last, 7.95 * slow, 8.3 * slow);
    between("length of the reset", up - down, .0195 * slow, .021 * slow);
    ok(when('R', 0, 1) < 0, "one reset only, no second one", when('R', 0, 1));
    if (vcd)
        fclose(vcd), vcd = NULL;

    static const struct level low[] = {{0, 2, 1, 1}, {5, 0, 1, 1}, {0, 0, 0, 0}}; /* the wire stops low, not high */
    run(hz, low, 30);
    between("kick stops low: light off", when('2', 0, 0) - 5, .9 * slow, 1.1 * slow);
    between("kick stops low: reset", when('R', 0, 0) - 5, 7.9 * slow, 8.35 * slow);

    static const struct level never[] = {{0, 0, 1, 1}, {0, 0, 0, 0}}; /* a band that never starts */
    run(hz, never, 60);
    ok(n == 0, "no kick at all: no light, no reset", n);

    static const struct level crawl[] = {{0, 3, 1, 1}, {0, 0, 0, 0}}; /* a sign of life every 3 s: too slow for the light, enough against a reset */
    run(hz, crawl, 60);
    ok(when('2', 1, 0) < 0, "slow kicks: no light", when('2', 1, 0));
    ok(when('R', 0, 0) < 0, "slow kicks: no reset", when('R', 0, 0));

    static const struct level well[] = {{0, 2, 1, 1}, {0, 0, 0, 0}}; /* an hour with a healthy band */
    run(hz, well, 3600);
    ok(n == 2 && when('2', 1, 0) >= 0, "a healthy band: the light goes on once, nothing else happens", n);
}

/* every copy of the chip file must hold the same bytes */
static void hex(const char *name) {
    uint8_t b[256] = {0};
    char s[600];
    int seen = 0;
    FILE *f = fopen(name, "r");
    if (!f) {
        ok(false, name, 0);
        return;
    }
    while (fgets(s, sizeof s, f)) {
        unsigned len, at, type, v, sum = 0;
        if (sscanf(s, ":%2x%4x%2x", &len, &at, &type) != 3 || type)
            continue;
        for (unsigned i = 0; i < len + 5; i++)
            sscanf(s + 1 + 2 * i, "%2x", &v), sum += v;
        ok(!(sum & 255) && at + len <= 256, name, at);
        for (unsigned i = 0; i < len && at + i < 256; i++)
            sscanf(s + 9 + 2 * i, "%2x", &v), b[at + i] = v, seen++;
    }
    fclose(f);
    ok(seen == 256 && !memcmp(b, loop0_greenpak_image, 256), name, seen);
}
static void go_configure(const char *name) {
    char s[200];
    int seen = 0, same = 0, at, v;
    FILE *f = fopen(name, "r");
    while (f && fgets(s, sizeof s, f))
        if (sscanf(s, "%d %d", &at, &v) == 2 && at == seen && at < 2048)
            seen++, same += v == (loop0_greenpak_image[at / 8] >> at % 8 & 1);
    if (f)
        fclose(f);
    ok(seen == 2048 && same == 2048, name, same);
}

int main(int c, char **v) {
    hex("../greenpak/loop0_greenpak.hex"), hex("../ready-to-flash/greenpak.hex"), go_configure("../greenpak/loop0_greenpak_go_configure.txt");
    if (c > 1) {
        if (!(vcd = fopen(v[1], "w")))
            return perror(v[1]), 1;
        fprintf(vcd, "$timescale 1us $end\n$scope module loop0_greenpak $end\n$var wire 1 K pin13_kick $end\n$var wire 1 A pin17_leds_allowed $end\n$var wire 1 C pin16_no_charger $end\n"
                     "$var wire 1 2 pin2_led_supply_on $end\n$var wire 1 L pin12_not_tripped $end\n$var wire 1 R pin18_reset_n $end\n$upscope $end\n$enddefinitions $end\n");
    }
    cases(2048), cases(1900), cases(2093);
    printf("GreenPAK: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
