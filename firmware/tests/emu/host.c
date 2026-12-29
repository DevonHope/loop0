/* Everything around the processor, for the band's firmware in QEMU (module/rig.c). Started by run.py: host SCENARIO, where a scenario is
 * "seconds:command words;..." and commands are in act() below. Two pipes in the folder it is started from: ask and answer. */
#include "whole.h"
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "sim.h"
#include "rig.h"
/* ---- the wearer */
int64_t ns;
float noise(void) { return gauss(); }
struct body body = {.hr = 62, .jitter = 30, .shake = .003, .z = .7, .temp = 33.4, .blood = 1, .worn = true};
static heart_t beat_;
static void beats(double t) { if (t > beat_.t) heart(&beat_, t - beat_.t, (float)body.hr, (float)body.jitter); }
double pulse_at(double t) { beats(t); return body.worn ? .8 * body.blood * ppg_wave((float)((t - beat_.beat) * body.hr / 60)) : 0; }
double heart_at(double t) { beats(t); return body.worn && body.finger ? 900 * ecg_wave((float)(t - beat_.beat), (float)beat_.rr) + 8 * gauss() : 40 * gauss(); }
void say(const char *f, ...) {
    va_list a;
    va_start(a, f);
    printf("%10.3f ", ns * 1e-9), vprintf(f, a), putchar('\n'), fflush(stdout);
    va_end(a);
}
/* ---- what is wrong with which part */
enum { AFE, NAND, NOR, IMU, GAUGE, TEMP, MOTOR, LIGHT, CHARGER, RADIO, MRAM_, PARTS };
static const char *const part[PARTS] = {"afe", "nand", "nor", "imu", "gauge", "temp", "motor", "light", "charger", "radio", "mram"};
enum { WELL, SILENT, ONES, ZEROS, NACK, STUCK, HELD, HANGS, LATE }; /* silent on SPI is all ones: the line is pulled up. stuck: I2C clock held for ever. held: data held until nine clocks */
static const char *const mode[] = {"well", "silent", "ones", "zeros", "nack", "stuck", "held", "hangs", "late"};
static int wrong[PARTS];
static bool pack, led_en;
static double battery = 80;
static int64_t kicked = -9000000000LL;
static unsigned asked[PARTS];
/* ---- W25Q64JW: datasheet Rev M. Page 0.4 ms (p.61: typical), sector 45 ms, 32 KB 120 ms, 64 KB 150 ms, chip 20 s */
static uint8_t nor[8 << 20], nor_wel;
static int64_t nor_until;
static bool nor_asleep;
static void nor_spi(const uint8_t *t, size_t tn, size_t cmd, uint8_t *r, size_t rn) {
    size_t skip = tn < rn ? cmd : tn;
    (void)skip;
    memset(r, 0xFF, rn);
    if (!tn || (nor_asleep && t[0] != 0xAB)) return;
    bool busy = ns < nor_until;
    uint32_t a = tn >= 4 ? (t[1] << 16 | t[2] << 8 | t[3]) & 0x7FFFFF : 0;
    if (t[0] == 0x05) { for (size_t i = 1; i < rn; i++) r[i] = busy | nor_wel << 1; return; }
    if (busy) return;
    switch (t[0]) {
    case 0x9F: for (size_t i = 1; i < rn; i++) r[i] = (const uint8_t[]){0xef, 0x60, 0x17}[(i - 1) % 3]; break;
    case 0x35: case 0x15: for (size_t i = 1; i < rn; i++) r[i] = 0; break;
    case 0x06: nor_wel = 1; break;
    case 0x04: nor_wel = 0; break;
    case 0x03: for (size_t i = 4; i < rn; i++) r[i] = nor[(a + i - 4) & 0x7FFFFF]; break;
    case 0x0B: for (size_t i = 5; i < rn; i++) r[i] = nor[(a + i - 5) & 0x7FFFFF]; break;
    case 0x02: if (nor_wel) { for (size_t i = 4; i < tn; i++) nor[(a & ~255u) | ((a + i - 4) & 255)] &= t[i]; nor_until = ns + 400000, nor_wel = 0; } break;
    case 0x20: if (nor_wel) memset(nor + (a & ~0xFFFu), 0xFF, 0x1000), nor_until = ns + 45000000, nor_wel = 0; break;
    case 0x52: if (nor_wel) memset(nor + (a & ~0x7FFFu), 0xFF, 0x8000), nor_until = ns + 120000000, nor_wel = 0; break;
    case 0xD8: if (nor_wel) memset(nor + (a & ~0xFFFFu), 0xFF, 0x10000), nor_until = ns + 150000000, nor_wel = 0; break;
    case 0xC7: case 0x60: if (nor_wel) memset(nor, 0xFF, sizeof nor), nor_until = ns + 20000000000LL, nor_wel = 0; break;
    case 0xB9: nor_asleep = true; break;
    case 0xAB: nor_asleep = false; break;
    default: say("the log's memory does not know command %02x", t[0]);
    }
}
static int spi(int bus, const uint8_t *t, size_t tn, size_t cmd, uint8_t *r, size_t rn) {
    int p = bus == 6 ? AFE : bus == 2 ? NAND : bus == 0 ? NOR : bus == 1 ? IMU : -1;
    if (p < 0) return -5;
    asked[p]++;
    if (wrong[p] == SILENT || wrong[p] == ONES) return memset(r, 0xFF, rn), 0;
    if (wrong[p] == ZEROS) return memset(r, 0, rn), 0;
    if (wrong[p] == NACK) return -5; /* the processor's own bus unit fails */
    if (p == NOR) return nor_spi(t, tn, cmd, r, rn), 0;
    if (p == IMU) return imu_wire(t, tn, r, rn);
    struct spi_buf tb[2] = {{(void *)t, cmd}, {(void *)(t + cmd), tn - cmd}}, rb[2] = {{NULL, cmd}, {r + cmd, rn > cmd ? rn - cmd : 0}};
    struct spi_buf_set ts = {tb, tn > cmd ? 2 : 1}, rs = {rb, 2};
    memset(r, 0xFF, rn);
    return p == AFE ? afe_spi(&ts, rn ? &rs : NULL) : nand_spi(&ts, rn ? &rs : NULL);
}
/* ---- the small parts on I2C, from their power-on state. Registers of 8 bits, or of 16 for the gauge and the thermometer */
static struct { uint8_t at, r[256]; uint16_t w[256]; int64_t until; } small[PARTS];
static void small_power(int p) {
    memset(&small[p], 0, sizeof small[p]);
    uint8_t *r = small[p].r;
    uint16_t *w = small[p].w;
    if (p == GAUGE) w[0x08] = 0x0012, w[0x06] = 0, w[0x0A] = 0x8030, w[0x0C] = 0x971C, w[0x1A] = 0x0100; /* MAX17048 p.10 to 13 */
    if (p == TEMP) w[1] = 0x40A0, w[2] = 0x2580, w[3] = 0x2800; /* AS6221 */
    if (p == MOTOR) r[0x00] = 0xE0, r[0x01] = 0x40, r[0x03] = 1, r[0x04] = 1, r[0x16] = 0x3E, r[0x17] = 0x8C, r[0x1A] = 0x36, r[0x1B] = 0x93, r[0x1C] = 0xF5, r[0x1D] = 0xA0; /* DRV2605L: 7 = its number, asleep */
    if (p == LIGHT) r[0x05] = r[0x06] = r[0x07] = r[0x0F] = 0xAF;
    if (p == CHARGER) r[0x12] = 0x3C, r[0x13] = 8, r[0x14] = 2, r[0x65] = 0x27; /* as in whole_band.c */
}
static uint8_t small_get(int p, uint8_t a) {
    if (p == MOTOR && a == 0x0C) return ns < small[p].until;
    if (p == MOTOR && a == 0x01) return small[p].r[1] & (ns < small[p].until ? 0xFF : 0x7F);
    return small[p].r[a];
}
static void small_put(int p, uint8_t a, uint8_t v) {
    if (p == MOTOR && a == 0x01 && v & 0x80) { small_power(p), small[p].until = ns + 5000000, small[p].r[1] = 0xC0; return; } /* resets itself, the bit goes when done */
    if (p == MOTOR && a == 0x0C) { small[p].until = v & 1 ? ns + 200000000 : 0; if (v & 1) say("the motor plays effect %d%s", small[p].r[4], small[p].r[1] & 0x40 ? ", but it is asleep" : ""); return; }
    if (p == LIGHT && a == 0x0D && v == 0xFF) { small_power(p); return; }
    small[p].r[a] = v;
}
static bool i2c_stuck;
static int i2c(int addr, const uint8_t *t, size_t tn, uint8_t *r, size_t rn) {
    int p = addr == 0x36 ? GAUGE : addr == 0x48 ? TEMP : addr == 0x5A ? MOTOR : addr == 0x30 ? LIGHT : addr == 0x6B ? CHARGER : -1;
    memset(r, 0xFF, rn);
    for (int i = GAUGE; i <= CHARGER; i++) if (wrong[i] == STUCK || wrong[i] == HELD) return -116; /* one part takes the whole bus with it */
    if (p < 0) return -5;
    asked[p]++;
    if (wrong[p] == NACK || wrong[p] == SILENT || (p == CHARGER && !pack)) return -5;
    if (wrong[p] == ONES) return 0;
    if (wrong[p] == ZEROS) return memset(r, 0, rn), 0;
    if (tn) small[p].at = t[0];
    uint8_t a = small[p].at;
    if (p == GAUGE || p == TEMP) {
        if (tn >= 3) small[p].w[a] = (uint16_t)(t[1] << 8 | t[2]);
        small[GAUGE].w[4] = (uint16_t)(battery * 256), small[GAUGE].w[2] = (uint16_t)((3.4 + battery * .008) / 78.125e-6);
        small[TEMP].w[0] = (uint16_t)(int16_t)lround((body.temp + ns / 10000000000 % 2 * .01) * 128);
        for (size_t i = 0; i < rn; i++) r[i] = (uint8_t)(small[p].w[(uint8_t)(a + i / 2)] >> (i & 1 ? 0 : 8));
        return 0;
    }
    for (size_t i = 1; i < tn; i++) small_put(p, a++, t[i]);
    for (size_t i = 0; i < rn; i++) r[i] = small_get(p, a++);
    return 0;
}
/* ---- pins, and the GreenPAK's watchdog on the lights' supply: 1 s after the last kick it goes off (docs/greenpak.md) */
static uint32_t port[3];
static bool lit;
static void supply(void) {
    bool now = led_en && !pack && ns - kicked < 1000000000LL;
    if (now != lit) afe_power(lit = now);
}
static void pins(int bank, uint32_t v) {
    uint32_t ch = port[bank] ^ v;
    port[bank] = v;
    if (bank == 1 && ch & 1 << 6) led_en = v >> 6 & 1;
    if (bank == 2 && ch & 1 << 20) kicked = ns;
    if (bank == 2 && ch & 1 << 18 && v & 1 << 18) afe_trigger();
    supply();
}
/* ---- commands of a scenario */
static struct { double t; char what[200]; } todo[200];
static int todo_n, todo_at;
static bool say_stat, say_stacks;
static uint32_t every_s;
static int64_t stat_at;
static int mram_was = 0xFF; /* the pairing's memory when the battery came: 255, 0, or -1 = rubbish */
static void act(char *s) {
    char a[60] = "", b[60] = "";
    double x = 0;
    if (strncmp(s, "stat", 4) || !strncmp(s, "status", 6)) say("> %s", s);
    sscanf(s, "%*s %59s %59s", a, b), x = atof(a);
    if (!strncmp(s, "fault", 5)) {
        int m = -1, any = 0;
        for (int i = 0; i < (int)(sizeof mode / sizeof *mode); i++) if (!strcmp(b, mode[i])) m = i;
        for (int i = 0; i < PARTS; i++)
            if (strstr(a, part[i]) || (!strcmp(a, "all") && i < RADIO)) {
                if (wrong[i] && m == WELL && (i == IMU)) imu_power(true); /* its supply was away */
                wrong[i] = m, any = 1;
            }
        if (m < 0 || !any) fprintf(stderr, "what is '%s'?\n", s), exit(2);
    } else if (!strncmp(s, "tap", 3)) imu_tap((int)x);
    else if (!strncmp(s, "worn", 4)) body.worn = x;
    else if (!strncmp(s, "finger", 6)) body.finger = x;
    else if (!strncmp(s, "shake", 5)) body.shake = x;
    else if (!strncmp(s, "battery", 7)) battery = x;
    else if (!strncmp(s, "pack", 4)) { pack = x; if (pack) small_power(CHARGER); supply(); }
    else if (!strncmp(s, "stat", 4) && strncmp(s, "status", 6)) { if (x) every_s = (uint32_t)x, stat_at = ns; else say_stat = true; }
    else if (!strncmp(s, "stacks", 6)) say_stacks = true;
    else if (!strncmp(s, "rubbish", 7)) { srand(7); for (size_t i = 0; i < sizeof nor; i++) nor[i] = (uint8_t)rand(); }
    else if (!strncmp(s, "logzeros", 8)) memset(nor, 0, sizeof nor);
    else if (!strncmp(s, "mram", 4)) mram_was = (int)x;
    else if (!strncmp(s, "asked", 5)) { char l[300]; int n = 0; for (int i = 0; i < PARTS; i++) n += snprintf(l + n, sizeof l - n, " %s %u", part[i], asked[i]); say("transfers:%s", l); }
    else if (!strncmp(s, "status", 6)) { char l[400]; afe_status(l, sizeof l), say("%s", l), nand_status(l, sizeof l), say("%s", l); }
    else if (!strncmp(s, "end", 3)) exit(0);
    else if (!radio_act(s)) fprintf(stderr, "what is '%s'?\n", s), exit(2);
}
static void full(int f, void *b, size_t n, bool out) {
    for (size_t k = 0; k < n;) {
        ssize_t g = out ? write(f, (char *)b + k, n - k) : read(f, (char *)b + k, n - k);
        if (g <= 0) say("the processor has gone"), exit(3);
        k += (size_t)g;
    }
}
#define MOST 4500
int main(int n, char **v) {
    static struct __attribute__((packed)) { char kind; uint8_t dev; uint16_t first, tx, rx; uint32_t us[2]; uint8_t d[MOST]; } q;
    static struct __attribute__((packed)) { int32_t rc; uint32_t flags; uint8_t d[MOST]; } r;
    memset(nor, 0xFF, sizeof nor);
    nand_load("/nowhere"), imu_power(true);
    for (int i = GAUGE; i <= CHARGER; i++) small_power(i);
    for (char *s = n > 1 ? strtok(v[1], ";") : NULL; s; s = strtok(NULL, ";")) {
        char *c = strchr(s, ':');
        if (!c || todo_n == 200) return fprintf(stderr, "scenario: %s\n", s), 2;
        todo[todo_n].t = atof(s), snprintf(todo[todo_n++].what, 200, "%s", c + 1);
    }
    while (todo_at < todo_n && todo[todo_at].t <= 0) act(todo[todo_at++].what);
    int in = open("ask", O_RDONLY), out = open("answer", O_WRONLY);
    if (in < 0 || out < 0) return perror("pipes"), 2;
    for (;;) {
        full(in, &q, 12 + 4, false);
        full(in, q.d, q.tx, false);
        ns = (int64_t)((uint64_t)q.us[1] << 32 | q.us[0]) * 1000;
        r.rc = 0;
        int pulses = imu_pulses();
        while (todo_at < todo_n && todo[todo_at].t * 1e9 <= ns) act(todo[todo_at++].what);
        if (every_s && ns >= stat_at) stat_at += every_s * 1000000000LL, say_stat = true;
        supply();
        switch (q.kind) {
        case 'B': say(q.dev ? "the battery is connected" : "the processor starts again"); port[0] = port[1] = port[2] = 0, led_en = false, supply(), radio_off(); break;
        case 'M': for (int i = 0; i < q.rx; i++) r.d[i] = mram_was < 0 ? (uint8_t)rand() : (uint8_t)mram_was; break;
        case 'F': r.rc = wrong[MRAM_] ? -5 : 0; break;
        case 'L': q.d[q.tx] = 0; say("  %s", (char *)q.d); radio_told((char *)q.d); break;
        case 'S': r.rc = spi(q.dev, q.d, q.tx, q.first, r.d, q.rx); break;
        case 'I': r.rc = i2c(q.dev, q.d, q.tx, r.d, q.rx); break;
        case 'R':
            for (int i = GAUGE; i <= CHARGER; i++) if (wrong[i] == HELD) wrong[i] = WELL;
            for (int i = GAUGE; i <= CHARGER; i++) if (wrong[i] == STUCK) r.rc = -16;
            break;
        case 'G': { uint32_t p; memcpy(&p, q.d, 4), pins(q.dev, p); break; }
        case 'O': r.rc = wrong[RADIO] == SILENT ? -90000 : 1200; break;
        case 'H': if (wrong[RADIO] != HANGS) radio_in(q.d, q.tx); break;
        case 'E': r.rc = radio_out(r.d, q.rx); break;
        case 'P': radio_tick(); break;
        default: say("rig: '%c'?", q.kind), exit(3);
        }
        r.flags = (radio_waits() ? 1 : 0) | (pack ? 2 : 0) | (imu_pulses() > pulses ? 4 : 0) | (say_stat ? 8 : 0) | (say_stacks ? 16 : 0);
        if (q.kind == 'P') say_stat = say_stacks = false;
        full(out, &r, 8 + q.rx, true);
    }
}
