/* The radio chip as Zephyr's host sees it (HCI commands and events), and a phone on the other side: it connects, pairs with LE Secure
 * Connections, encrypts, and talks to the band's own service. Bluetooth Core 5.4, Vol 4 Part E and Vol 3 Parts A, F, G, H. The cipher on
 * the air itself is not computed: nothing here could listen in. */
#include "whole.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "../../core/lp0_core.h"
#include "p256-m.h"
#include "rig.h"
static struct { int64_t due; int size; uint8_t d[300]; } line_[2][256]; /* 0: from the radio chip itself, at once. 1: over the air, at the next meeting, every 30 ms */
static unsigned head[2], tail[2];
static bool adv, open_, up, secret, bonded, subscribed;
static uint8_t band_addr[7], random_[7] = {1}, me[7] = {0, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11}, ltk[16];
static int64_t adv_at;
static int air;
static void put(const uint8_t *p, int n) {
    int w = air || p[0] == 2;
    if (tail[w] - head[w] >= 256) { say("radio: too much waits"); return; }
    int i = tail[w]++ % 256;
    memcpy(line_[w][i].d, p, (size_t)n), line_[w][i].size = n, line_[w][i].due = w ? (ns / 30000000 + 1) * 30000000 : ns;
}
static int ready(void) {
    for (int w = 0; w < 2; w++) if (open_ && head[w] != tail[w] && line_[w][head[w] % 256].due <= ns) return w;
    return -1;
}
bool radio_waits(void) { return ready() >= 0; }
int radio_out(uint8_t *p, size_t n) {
    int w = ready();
    if (w < 0) return 0;
    int i = head[w]++ % 256, k = line_[w][i].size;
    memcpy(p, line_[w][i].d, (size_t)k < n ? (size_t)k : n);
    return k;
}
void radio_off(void) { head[0] = head[1] = tail[0] = tail[1] = 0, adv = open_ = up = secret = subscribed = false; }
static void event(uint8_t code, const uint8_t *p, int n) {
    uint8_t b[260] = {4, code, (uint8_t)n};
    memcpy(b + 3, p, (size_t)n), put(b, n + 3);
}
static void done(uint16_t op, const uint8_t *p, int n) {
    uint8_t b[200] = {1, (uint8_t)op, (uint8_t)(op >> 8)};
    memcpy(b + 3, p, (size_t)n), event(0x0E, b, n + 3);
}
static void status(uint16_t op) { event(0x0F, (uint8_t[]){0, 1, (uint8_t)op, (uint8_t)(op >> 8)}, 4); }
/* ---- AES-128 and AES-CMAC (FIPS 197, RFC 4493) */
static uint8_t sbox[256];
static uint8_t x2(uint8_t v) { return (uint8_t)(v << 1 ^ (v & 0x80 ? 0x1B : 0)); }
static void aes(const uint8_t *key, const uint8_t *in, uint8_t *out) {
    if (!sbox[0]) {
        uint8_t p = 1, q = 1;
        do {
            p = (uint8_t)(p ^ x2(p)), q ^= (uint8_t)(q << 1), q ^= (uint8_t)(q << 2), q ^= (uint8_t)(q << 4), q ^= q & 0x80 ? 9 : 0;
            sbox[p] = (uint8_t)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4) ^ 0x63);
        } while (p != 1);
        sbox[0] = 0x63;
    }
    uint8_t k[16], s[16], t[16], rc = 1;
    memcpy(k, key, 16);
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ k[i];
    for (int round = 1; round <= 10; round++) {
        for (int i = 0; i < 16; i++) t[i] = sbox[s[(i + i % 4 * 4) % 16]];
        for (int c = 0; c < 4 && round < 10; c++) {
            uint8_t *a = t + 4 * c, all = a[0] ^ a[1] ^ a[2] ^ a[3], f = a[0];
            for (int i = 0; i < 4; i++) a[i] ^= all ^ x2(a[i] ^ (i < 3 ? a[i + 1] : f));
        }
        for (int i = 0; i < 4; i++) k[i] ^= sbox[k[12 + (i + 1) % 4]] ^ (i ? 0 : rc);
        for (int i = 4; i < 16; i++) k[i] ^= k[i - 4];
        rc = x2(rc);
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ k[i];
    }
    memcpy(out, s, 16);
}
static void cmac(const uint8_t *key, const uint8_t *m, int n, uint8_t *out) {
    uint8_t l[16] = {0}, x[16] = {0}, b[16] = {0};
    aes(key, l, l);
    for (int twice = 0; twice < (n && n % 16 == 0 ? 1 : 2); twice++) {
        uint8_t top = l[0] & 0x80;
        for (int i = 0; i < 16; i++) l[i] = (uint8_t)(l[i] << 1 | (i < 15 ? l[i + 1] >> 7 : 0));
        l[15] ^= top ? 0x87 : 0;
    }
    int last = n ? (n - 1) / 16 * 16 : 0;
    for (int k = 0; k < last; k += 16) {
        for (int i = 0; i < 16; i++) x[i] ^= m[k + i];
        aes(key, x, x);
    }
    memcpy(b, m + last, (size_t)(n - last));
    if (n - last < 16) b[n - last] = 0x80;
    for (int i = 0; i < 16; i++) x[i] ^= b[i] ^ l[i];
    aes(key, x, out);
}
int psa_generate_random(uint8_t *o, size_t n) { while (n--) *o++ = (uint8_t)rand(); return 0; }
static void turn(uint8_t *o, const uint8_t *i, int n) { for (int k = 0; k < n; k++) o[k] = i[n - 1 - k]; }
/* ---- the link */
static void acl(uint16_t cid, const uint8_t *p, int n) {
    uint8_t b[300] = {2, 0, 0x20, (uint8_t)(n + 4), 0, (uint8_t)n, 0, (uint8_t)cid, 0};
    memcpy(b + 9, p, (size_t)n), put(b, n + 9);
}
static uint8_t ka[32], pka[64], pkb[64], na[16], nb[16], dh[32], cb[16], req[7], rsp[7];
static void check(const uint8_t *k, const uint8_t *n1, const uint8_t *n2, const uint8_t *io, const uint8_t *a, const uint8_t *b, uint8_t *o) { /* f6 */
    uint8_t m[65] = {0};
    memcpy(m, n1, 16), memcpy(m + 16, n2, 16), m[48] = io[3], m[49] = io[2], m[50] = io[1];
    m[51] = a[0], turn(m + 52, a + 1, 6), m[58] = b[0], turn(m + 59, b + 1, 6), cmac(k, m, 65, o);
}
static void lock(void) {
    uint8_t e[13] = {5, 0, 0};
    air = 1, event(0x3E, e, 13), air = 0;
}
static uint16_t h_cmd, h_evt;
static void smp(const uint8_t *p, int n) {
    static uint8_t mac[16];
    uint8_t o[65], m[65], t[16];
    switch (p[0]) {
    case 0x02:
        memcpy(rsp, p, 7);
        p256_gen_keypair(ka, pka);
        o[0] = 0x0C, turn(o + 1, pka, 32), turn(o + 33, pka + 32, 32), acl(6, o, 65);
        break;
    case 0x0C: {
        turn(pkb, p + 1, 32), turn(pkb + 32, p + 33, 32);
        int e = p256_ecdh_shared_secret(dh, ka, pkb);
        if (e) say("phone: the band's key is no point on the curve");
        break;
    }
    case 0x03: turn(cb, p + 1, 16), psa_generate_random(na, 16), o[0] = 4, turn(o + 1, na, 16), acl(6, o, 17); break;
    case 0x04: {
        static const uint8_t salt[16] = {0x6C, 0x88, 0x83, 0x91, 0xAA, 0xF5, 0xA5, 0x38, 0x60, 0x37, 0x0B, 0xDB, 0x5A, 0x60, 0x83, 0xBE};
        turn(nb, p + 1, 16);
        memcpy(m, pkb, 32), memcpy(m + 32, pka, 32), m[64] = 0, cmac(nb, m, 65, t);
        if (memcmp(t, cb, 16)) say("phone: the band's confirm value is wrong");
        cmac(salt, dh, 32, t);
        memcpy(m + 1, "btle", 4), memcpy(m + 5, na, 16), memcpy(m + 21, nb, 16), m[37] = me[0], turn(m + 38, me + 1, 6), m[44] = band_addr[0], turn(m + 45, band_addr + 1, 6), m[51] = 1, m[52] = 0;
        m[0] = 0, cmac(t, m, 53, mac), m[0] = 1, cmac(t, m, 53, ltk);
        check(mac, na, nb, req, me, band_addr, t), o[0] = 0x0D, turn(o + 1, t, 16), acl(6, o, 17);
        break;
    }
    case 0x0D:
        check(mac, nb, na, rsp, band_addr, me, t), turn(o, t, 16);
        if (memcmp(o, p + 1, 16)) say("phone: the band's last check is wrong");
        lock();
        break;
    case 0x05: say("phone: pairing failed, reason %d", p[1]); break;
    case 0x0B: break;
    default: say("phone: pairing message %02x of %d", p[0], n);
    }
}
static uint8_t seq;
static unsigned events[256];
static void att(const uint8_t *p, int n) {
    static const uint8_t uuid[13] = {0x31, 0x6e, 0x6f, 0x6d, 0x6d, 0x6f, 0x63, 0x30, 0x70, 0x6f, 0x6f, 0x6c, 0};
    if (p[0] == 0x03) { acl(4, (uint8_t[]){0x08, 1, 0, 0xFF, 0xFF, 0x03, 0x28}, 7); return; }
    if (p[0] == 0x09) { /* the list of what there is */
        uint16_t at = 0;
        for (int i = 2; i + p[1] <= n; i += p[1]) {
            at = (uint16_t)(p[i] | p[i + 1] << 8);
            if (p[1] == 21 && !memcmp(p + i + 5, uuid, 12) && p[i + 17] <= 3) *(p[i + 17] == 2 ? &h_cmd : &h_evt) = (uint16_t)(p[i + 3] | p[i + 4] << 8);
        }
        at++;
        acl(4, (uint8_t[]){0x08, (uint8_t)at, (uint8_t)(at >> 8), 0xFF, 0xFF, 0x03, 0x28}, 7);
        return;
    }
    if (p[0] == 0x01 && p[1] == 0x08) { /* the end of the list: pair, or use the old key */
        say("phone: the band's service is there, command %u, events %u", h_cmd, h_evt);
        if (bonded) lock();
        else memcpy(req, (uint8_t[]){1, 3, 0, 0x09, 16, 0, 0}, 7), acl(6, req, 7);
        return;
    }
    if (p[0] == 0x01) { say("phone: refused, request %02x, handle %u, error %02x", p[1], p[2] | p[3] << 8, p[4]); return; }
    if (p[0] == 0x13) { if (!subscribed) subscribed = true, say("phone: the band's messages are on"); return; }
    if (p[0] == 0x02) { acl(4, (uint8_t[]){0x03, 247, 0}, 3); return; }
    if (p[0] == 0x1B) {
        const uint8_t *f = p + 3;
        if ((p[1] | p[2] << 8) != h_evt) return;
        if (n - 3 != f[2] + 5 || lp0_crc16(f, (size_t)n - 5) != (f[n - 5] | f[n - 4] << 8)) { say("phone: a damaged message"); return; }
        events[f[0]]++;
        if (f[0] & 0x80 && f[0] < 0xC0) say("phone: answer to command %d: %d", f[0] & 0x7F, f[3]);
        return;
    }
    say("phone: message %02x", p[0]);
}
static void order(uint8_t cmd, const uint8_t *p, uint8_t n) {
    uint8_t b[260] = {0x12, (uint8_t)h_cmd, (uint8_t)(h_cmd >> 8)};
    if (!subscribed) { say("phone: not ready for command %d", cmd); return; }
    acl(4, b, 3 + (int)lp0_frame(b + 3, cmd, seq++, p, n));
}
static void call(void) {
    uint8_t e[19] = {1, 0, 0, 0, 1};
    memcpy(e + 5, me, 7), e[12] = 24, e[14] = 0, e[16] = 500 & 255, e[17] = 500 >> 8;
    adv = false, up = true, h_cmd = h_evt = 0, event(0x3E, e, 19);
    acl(4, (uint8_t[]){0x02, 247, 0}, 3);
}
void radio_in(const uint8_t *p, size_t n) {
    open_ = true;
    if (p[0] == 2) { /* data for the phone */
        air = 1, event(0x13, (uint8_t[]){1, 0, 0, 1, 0}, 5), air = 0; /* it is through */
        if (!up) return;
        static uint8_t whole[600];
        static int have;
        if ((p[2] >> 4 & 3) != 1) have = 0;
        memcpy(whole + have, p + 5, n - 5), have += (int)n - 5;
        if (have < 4 || have < 4 + (whole[0] | whole[1] << 8)) return;
        uint16_t cid = whole[2];
        int k = whole[0] | whole[1] << 8;
        have = 0;
        if (cid == 6) smp(whole + 4, k);
        else if (cid == 4) att(whole + 4, k);
        else if (cid == 5 && whole[4] == 0x12) acl(5, (uint8_t[]){0x13, whole[5], 2, 0, 0, 0}, 6); /* other timing: yes */
        return;
    }
    uint16_t op = (uint16_t)(p[1] | p[2] << 8);
    uint8_t o[80] = {0};
    switch (op) {
    case 0x1001: memcpy(o + 1, (uint8_t[]){12, 0, 0, 12, 0x09, 0, 0, 0}, 8), done(op, o, 9); return;
    case 0x1002: o[1 + 27] = 0x80, o[1 + 39] = 0; done(op, o, 65); return; /* LE Rand is there */
    case 0x1003: o[1 + 4] = 0x60, done(op, o, 9); return; /* no classic Bluetooth, LE */
    case 0x1009: memcpy(o + 1, (uint8_t[]){1, 2, 3, 4, 5, 6}, 6), done(op, o, 7); return;
    case 0x2002: o[1] = 251, o[3] = 8, done(op, o, 4); return;
    case 0x2003: o[1] = 0x01 | 0x20, done(op, o, 9); return; /* encryption, long packets */
    case 0x2018: for (int i = 1; i < 9; i++) o[i] = (uint8_t)rand(); done(op, o, 9); return;
    case 0x202F: memcpy(o + 1, (uint8_t[]){251, 0, 0x48, 8, 251, 0, 0x48, 8}, 8), done(op, o, 9); return;
    case 0x2005: memcpy(random_ + 1, p + 4, 6); break;
    case 0x2006: memcpy(band_addr, p[9] & 1 ? random_ : (uint8_t[]){0, 1, 2, 3, 4, 5, 6}, 7); break; /* which of its addresses it shows */
    case 0x200A:
        if (p[4] && !adv) say("ADVERTISING"), adv_at = ns;
        adv = p[4];
        break;
    case 0x201A:
        turn(o + 10, p + 6, 16);
        if (memcmp(o + 10, ltk, 16)) say("phone: the band has another key");
        done(op, o, 3), event(0x08, (uint8_t[]){0, 0, 0, 1}, 4);
        secret = bonded = true, say("phone: PAIRED and encrypted");
        acl(4, (uint8_t[]){0x12, (uint8_t)(h_evt + 1), (uint8_t)((h_evt + 1) >> 8), 1, 0}, 5);
        return;
    case 0x201B: done(op, o, 3), say("phone: the band has forgotten the key"), bonded = false; return;
    case 0x0406: status(op), event(0x05, (uint8_t[]){0, 0, 0, 0x16}, 4), up = secret = subscribed = false, say("the band ends the link"); return;
    case 0x2013: status(op), event(0x3E, (uint8_t[]){3, 0, 0, 0, 24, 0, 9, 0, 0xF4, 1}, 10); return;
    case 0x2016: status(op), event(0x3E, (uint8_t[]){4, 0, 0, 0, 0x21, 0, 0, 0, 0, 0, 0, 0}, 12); return;
    case 0x041D: status(op), event(0x0C, (uint8_t[]){0, 0, 0, 12, 9, 0, 0, 0}, 8); return;
    case 0x2022: done(op, o, 3), event(0x3E, (uint8_t[]){7, 0, 0, 251, 0, 0x48, 8, 251, 0, 0x48, 8}, 11); return;
    case 0x0C35: return;
    }
    done(op, o, 1);
}
void radio_tick(void) {}
void radio_told(const char *s) { (void)s; }
bool radio_act(const char *s) {
    int a = 0, b = 0;
    if (!strcmp(s, "call")) { if (adv) call(); else say("phone: the band cannot be found"); return true; }
    if (!strcmp(s, "hangup")) { if (up) event(0x05, (uint8_t[]){0, 0, 0, 0x13}, 4), up = secret = subscribed = false; return true; }
    if (!strcmp(s, "ecg")) return order(LP0_CMD_ECG_START, (uint8_t[]){20}, 1), true;
    if (!strcmp(s, "info")) return order(LP0_CMD_GET_INFO, NULL, 0), true;
    if (!strcmp(s, "time")) return order(LP0_CMD_SET_TIME, (uint8_t[]){0, 0, 0x50, 0x69, 0, 0}, 6), true;
    if (sscanf(s, "send %d %n", &a, &b) >= 1) { /* a command with any number of bytes, in hex */
        uint8_t p[100], n = 0;
        for (unsigned v; n < 100 && sscanf(s + b + 2 * n, "%2x", &v) == 1; n++) p[n] = (uint8_t)v;
        return order((uint8_t)a, p, n), true;
    }
    if (sscanf(s, "order %d %d", &a, &b) >= 1) return order((uint8_t)a, (uint8_t[]){(uint8_t)b}, strchr(s + 6, ' ') ? 1 : 0), true;
    if (!strcmp(s, "events")) { char l[600]; int n = 0; for (int i = 0; i < 256; i++) if (events[i]) n += snprintf(l + n, sizeof l - (size_t)n, " %02x:%u", i, events[i]); say("phone got:%s", n ? l : " nothing"); return true; }
    return false;
}
