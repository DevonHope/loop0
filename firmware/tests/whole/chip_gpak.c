/* The GreenPAK, U5. It runs from the 256 bytes that go into the real chip and knows nothing else about our plan: the logic matrix, two
 * lookup tables, three timers and the pins, after table 59 of the SLG46826 datasheet rev. 3.25. Anything it does not know stops the test.
 * It has its own supply: a restart of the processor does not reset it, and it counts on meanwhile. */
#include "gpak.h"
#include "../../greenpak/loop0_greenpak_programmer/loop0_greenpak_image.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#define MUST(c, m) do { if (!(c)) { fprintf(stderr, "GreenPAK model: %s\n", m); exit(4); } } while (0)
static int bits(int hi, int lo) {
    int v = 0;
    for (int i = hi; i >= lo; i--)
        v = v << 1 | (loop0_greenpak_image[i / 8] >> i % 8 & 1);
    return v;
}
static int from(int n) { return bits(6 * n + 5, 6 * n); } /* which signal feeds matrix output n */
static struct { int src, in, div, data, one_shot; } tm_[3];
static struct gpak g;
static double now; /* s, its own time */
static int sig[64];
static void decode(void) {
    static const int f[3][8][2] = {{{1341, 1337}, {1355, 1352}, {1359, 1356}, {1343, 1342}, {1367, 1360}, {1368, 1368}, {29, 36}},
                                   {{0, 0}, {1387, 1384}, {1391, 1388}, {1393, 1392}, {1407, 1400}, {1395, 1395}, {33, 39}},
                                   {{1413, 1409}, {1427, 1424}, {1431, 1428}, {1415, 1414}, {1439, 1432}, {1440, 1440}, {34, 42}}};
    static const int div[] = {[6] = 1, [7] = 8, [8] = 64, [9] = 512, [10] = 4096, [11] = 32768, [12] = 262144};
    for (int i = 0; i < 3; i++) {
#define F(k) bits(f[i][k][0], f[i][k][1])
        int mode = i == 1 ? bits(1394, 1394) << 4 | bits(1375, 1372) : F(0), clk = F(1), fn = F(2);
        MUST(mode == 1 && clk >= 6 && clk <= 12 && F(3) == 1 && !F(5) && (fn == 6 || fn == 4), "a timer setting it does not know");
        tm_[i].src = f[i][6][0], tm_[i].in = from(f[i][6][1]), tm_[i].div = div[clk], tm_[i].data = F(4), tm_[i].one_shot = fn == 4;
    }
    MUST(bits(1040, 1040) && !bits(1041, 1041) && !bits(1042, 1042) && !bits(1044, 1043) && !from(58), "its clock is not always on");
    MUST(!bits(1236, 1236) && !bits(1238, 1238), "a flip-flop it does not know");
    /* inputs: pins 13, 16, 17 without output driver, low-voltage; outputs: 2 push-pull, 12 and 18 open drain, always on */
    static const int in[] = {0x6C, 0x6F, 0x70}, en[] = {79, 83, 85};
    for (int i = 0; i < 3; i++)
        MUST(from(en[i]) == 0 && (loop0_greenpak_image[in[i]] & 3) == 2, "an input pin");
    MUST(loop0_greenpak_image[0x61] == 0x80 && loop0_greenpak_image[0x6B] >> 7 && (loop0_greenpak_image[0x6B] >> 2 & 3) == 2 && from(87) == 63 && (loop0_greenpak_image[0x71] >> 2 & 3) == 2, "an output pin");
}
static void step(void) { /* what follows from the signals as they are now */
    for (int again = 0; again < 4; again++) {
        for (int i = 0; i < 3; i++) {
            int v = sig[tm_[i].in];
            if (g.fresh & 1 << i)
                g.prev[i] = v, g.fresh &= ~(1 << i); /* edges count from the end of power-up, p.117 */
            if (v != g.prev[i]) {
                bool runs = g.end[i] > now;
                double at = (floor(now * g.hz / tm_[i].div) + tm_[i].data + 2) * tm_[i].div / g.hz; /* p.75, 77, 78 */
                if (!tm_[i].one_shot)
                    g.q[i] = runs ? 1 : g.q[i], g.end[i] = at;
                else if (!v && !runs)
                    g.q[i] = 1, g.end[i] = at;
                g.prev[i] = v;
            }
            sig[tm_[i].src] = g.q[i];
        }
        for (int l = 0; l < 2; l++)
            sig[18 + l] = bits(1191 + 8 * l, 1184 + 8 * l) >> (sig[from(8 + 3 * l)] | sig[from(9 + 3 * l)] << 1 | sig[from(10 + 3 * l)] << 2) & 1;
    }
    g.light = g.dead ? 0 : sig[from(67)], g.reset = !g.dead && !sig[from(86)], g.tripped = !g.dead && !sig[from(77)];
}
double gpak_next(void) { /* s until a timer ends, or a very long time */
    double t = 1e18;
    for (int i = 0; i < 3; i++)
        if (g.end[i] > now && g.end[i] < t)
            t = g.end[i];
    return t - now;
}
bool gpak_pass(double s) { /* time goes on. True = it pulled the processor's reset line meanwhile */
    bool reset = false;
    for (double end = now + s;;) {
        double d = gpak_next();
        if (now + d > end + 1e-9) {
            now = end;
            return reset;
        }
        now += d;
        for (int i = 0; i < 3; i++)
            if (g.end[i] > 0 && g.end[i] <= now)
                g.end[i] = 0, g.q[i] = 0;
        step();
        reset |= g.reset;
    }
}
const struct gpak *gpak_pins(bool kick, bool no_charger, bool allowed) {
    sig[7] = kick, sig[9] = no_charger, sig[10] = allowed;
    step();
    return &g;
}
void gpak_power(double hz, bool dead) { /* its supply comes up, with a clock between 1900 and 2093 Hz (p.26). Dead: blank or missing */
    decode();
    now = 0;
    memset(sig, 0, sizeof sig);
    sig[63] = 1;
    g = (struct gpak){.hz = hz, .dead = dead, .fresh = 7};
}
void gpak_keep(struct gpak *k, bool back) { /* over a restart of this program */
    if (back)
        decode(), g = *k, now = 1, memset(sig, 0, sizeof sig), sig[63] = 1;
    else {
        *k = g;
        for (int i = 0; i < 3; i++) /* it starts at 1 s again: whole turns of the slowest divider would be exact, a clock more or less is not known anyway */
            k->end[i] = g.end[i] > now ? g.end[i] - now + 1 : 0;
    }
}
uint8_t gpak_byte(uint8_t at) { return loop0_greenpak_image[at]; }
