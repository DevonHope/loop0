#include "sim.h"
#include <stdio.h>
#include <time.h>
static int bad, all;
#define CHECK(c, ...)                                                                                        \
    do {                                                                                                     \
        all++;                                                                                               \
        if (!(c)) {                                                                                          \
            bad++;                                                                                           \
            printf("FAIL line %d: ", __LINE__);                                                              \
            printf(__VA_ARGS__);                                                                             \
            puts("");                                                                                        \
        }                                                                                                    \
    } while (0)
static uint8_t rx[4096];
static size_t rxn;
static int frames, hapt, ecg_on;
static uint32_t tset;
static void s_send(lp0_dev_t *d, const uint8_t *f, size_t n) {
    (void)d;
    frames++;
    memcpy(rx, f, n);
    rxn = n;
}
static int restarts;
static int s_r(lp0_dev_t *d) { /* yes, then no */
    (void)d;
    return restarts++;
}
static int s_h(lp0_dev_t *d, uint8_t e) {
    (void)d;
    hapt = e;
    return 0;
}
static uint8_t lit[4];
static uint16_t lit_ms;
static int s_l(lp0_dev_t *d, const uint8_t v[4], uint16_t m) {
    (void)d;
    memcpy(lit, v, 4);
    lit_ms = m;
    return 0;
}
static int batt, skin;
static int s_b(lp0_dev_t *d) {
    (void)d;
    batt++;
    return 0;
}
static int s_c(lp0_dev_t *d) {
    (void)d;
    return skin;
}
/* run the clock in 40 ms steps like the firmware does. Returns how many ticks sent ECG */
static int run(lp0_dev_t *d, uint32_t ms) {
    int live = 0;
    for (uint32_t e = d->now_ms + ms; d->now_ms != e;) {
        d->now_ms += 40;
        lp0_safety_tick(d->safety, d->now_ms, d->safety->charging);
        live += lp0_ecg_tick(d);
    }
    return live;
}
static int s_e(lp0_dev_t *d, bool on) {
    (void)d;
    ecg_on = on;
    return 0;
}
static void s_t(lp0_dev_t *d, uint32_t u, int16_t z) {
    (void)d;
    (void)z;
    tset = u;
}
static uint8_t cmd(lp0_dev_t *d, uint8_t c, const void *p, uint8_t n) {
    uint8_t b[300];
    size_t k = lp0_frame(b, c, 9, p, n);
    lp0_receive(d, b, k);
    return rx[3];
}
static bool ox_lit;
static int ox_light(lp0_dev_t *d, bool on) {
    (void)d;
    ox_lit = on;
    return 0;
}
/* Is the band on a wrist? The light rests when it is not. Made-up light goes through the real pulse code; after every
   start the light needs 16 s to find its strength, the longest the sensor driver can take, and shows nothing until then. */
typedef struct {
    lp0_worn_t w;
    lp0_ppg_t p;
    heart_t h;
    uint32_t now, lit_at;
    bool lit;
    float drift;
} wrist_t;
typedef struct {
    float pulse; /* size of the beat, 0 = no skin under the light. The noise is 60 */
    float shake; /* g */
    bool keep;
} scene_t;
static int wear(wrist_t *b, int secs, scene_t s) { /* returns the seconds with the light on */
    int on = 0;
    for (int i = 0; i < secs * 25; i++) {
        b->now += 40;
        b->drift = b->drift * 0.9995f + 8 * gauss();
        heart(&b->h, 0.04, 58, 40);
        float light = 200000 + b->drift + 60 * gauss() - s.pulse * ppg_wave(SINCE(b->h, 58));
        if (b->lit)
            lp0_ppg_push(&b->p, b->now - b->lit_at < 16000 ? 200000 + 60 * gauss() : light);
        float g[3] = {s.shake * gauss(), 0.6f + s.shake * gauss(), 0.8f + s.shake * gauss()};
        bool want = lp0_worn_tick(&b->w, b->now, g, b->lit && b->p.conf > 0.45f, s.keep);
        if (want && !b->lit) {
            lp0_ppg_init(&b->p);
            b->lit_at = b->now;
        }
        b->lit = want;
        on += want;
    }
    return on / 25;
}
static void worn_test(void) {
    const scene_t table = {0, 0.003f, false}, asleep = {300, 0.004f, false}, faint = {120, 0.004f, false}, loose = {0, 0.004f, false},
                  bag = {0, 0.2f, false}, move = {300, 0.2f, false}, shown = {0, 0.003f, true};
    for (uint32_t t0 = 0;; t0 = 0xFFFFFFFFu - 4 * 3600000u) { /* also across the clock wrap */
        static wrist_t b;
        memset(&b, 0, sizeof b);
        b.now = t0;
        CHECK(wear(&b, 170, table) == 170, "a fresh start gets three minutes");
        CHECK(wear(&b, 30, table) < 30 && !b.lit, "then the light rests");
        int on = wear(&b, 8 * 3600, table);
        printf("light on a table: on for %.1f %% of 8 hours\n", on / 288.);
        CHECK(on < 8 * 3600 * 0.15, "rests on a table, on for %d s of 8 h", on);
        wear(&b, 1, move);
        CHECK(b.lit, "taken in the hand: on within a second");
        CHECK(wear(&b, 40, move) == 40 && wear(&b, 7 * 3600, asleep) == 7 * 3600, "worn all night, hardly moving: never rests");
        on = wear(&b, 7 * 3600, faint);
        printf("faint pulse, hardly moving: on for %.1f %% of 7 hours\n", on / 252.);
        CHECK(on > 7 * 3600 * 0.98, "a faint pulse is enough, on for %d s of 7 h", on);
        wear(&b, 3600, loose); /* the band sits badly in the night */
        CHECK(!b.lit || b.w.patience == LP0_LOOK_MS, "no pulse for an hour, not moving: rests, looks in between");
        int s = 0;
        while (s < 1000 && !(b.lit && b.p.conf > 0.45f))
            wear(&b, 1, asleep), s++;
        CHECK(s <= LP0_REST_MS / 1000 + LP0_LOOK_MS / 1000, "pulse back without a movement: found after %d s", s);
        CHECK(wear(&b, 1800, asleep) == 1800, "and then it stays");
        CHECK(wear(&b, 3600, bag) == 3600, "moving without a pulse: keeps looking, it may be a run");
        CHECK(wear(&b, 3600, shown) == 3600, "someone is watching, or it charges: stays on");
        CHECK(wear(&b, 170, table) == 170, "three minutes after that");
        wear(&b, 30, table);
        CHECK(!b.lit, "rests again");
        wear(&b, 1, shown);
        CHECK(b.lit, "opened in the app: on at once");
        lp0_worn_t w = {0};
        const float lie[3] = {0, 0, 1};
        uint32_t n = t0;
        for (; lp0_worn_tick(&w, n, lie, false, false); n += 40) {
        }
        for (; !lp0_worn_tick(&w, n, lie, false, false); n += 40) {
        }
        bool stays = true;
        for (uint32_t k = 0; k < 60000; k += 40)
            stays &= lp0_worn_tick(&w, n + k, lie, k > LP0_LOOK_MS - 4000, false);
        CHECK(stays, "a pulse that comes in the last seconds of a look is not cut off");
        if (t0)
            break;
    }
}
/* The search for the end of the log after a restart. A damaged record must never hide the good ones behind it: the next
 * minute would erase their sector. Record i holds the time 1000 + 60 i, so every record can be told from every other */
static uint32_t reads, blank_size;
static int counted_read(uint32_t a, void *b, size_t n) { return reads++, f_read(a, b, n); }
static int blank_read(uint32_t a, void *b, size_t n) { return reads++, a + n > blank_size ? -1 : (memset(b, 0xFF, n), 0); }
static uint32_t shaky_from, shaky_n;
static int shaky_read(uint32_t a, void *b, size_t n) { return reads++ - shaky_from < shaky_n ? -1 : f_read(a, b, n); }
static int no_write(uint32_t a, const void *b, size_t n) { return (void)a, (void)b, (void)n, 0; } /* this chip never says that a write failed */
static uint8_t *at(const lp0_log_t *l, uint32_t i) { return fl + i % l->slots / l->per * 4096 + i % l->slots % l->per * LP0_REC; }
static void log_fill(lp0_log_t *l, uint32_t count) { /* a new flash with this many records written to it */
    memset(fl, 0xFF, FSIZE);
    CHECK(!lp0_log_open(l, &FLASH) && !l->next, "new flash");
    while (l->next < count) {
        lp0_log_record_t r = {.time = 1000 + l->next * 60, .hr_x10 = 600};
        if (lp0_log_add(l, &r))
            break;
    }
    CHECK(l->next == count, "filled with %u of %u", l->next, count);
}
static bool log_good(lp0_log_t *l, uint32_t i) {
    lp0_log_record_t g;
    return !lp0_log_get(l, i, &g) && g.index == i && g.time == 1000 + i * 60;
}
/* Restart, then write the next minute, as the band does. was = the log before the restart. Every record that could be read then
 * must still be there, but for the oldest sector when a new one is begun. Returns how many good records were lost */
static uint32_t log_restart(lp0_log_t *was, lp0_log_t *l, uint32_t want_next) {
    static uint8_t ok[FSIZE / LP0_REC];
    uint32_t lost = 0;
    for (uint32_t i = was->first; i < was->next; i++)
        ok[i - was->first] = log_good(was, i);
    CHECK(!lp0_log_open(l, &FLASH), "open");
    CHECK(l->next == want_next, "goes on at %u, wanted %u", l->next, want_next);
    lp0_log_record_t r = {.time = 1000 + l->next * 60, .hr_x10 = 600};
    CHECK(!lp0_log_add(l, &r) && log_good(l, l->next - 1), "the next minute");
    for (uint32_t i = was->first; i < was->next; i++)
        lost += ok[i - was->first] && !log_good(l, i) && i + l->slots >= l->next / l->per * l->per + l->per;
    return lost;
}
static void log_scan_test(void) {
    lp0_log_t l, q;
    log_fill(&l, 0);
    const uint32_t per = l.per, ring = l.slots;
    /* the sector in use starts here: the only one, after two full ones, after the log has gone round twice */
    const uint32_t start[3] = {0, 2 * per, 2 * ring + 3 * per};
    for (int w = 0; w < 3; w++) {
        const uint32_t s = start[w];
        for (uint32_t k = 4; k <= 5; k++) { /* k damaged ones, then a single good one */
            log_fill(&l, s + k + 1);
            for (uint32_t i = 0; i < k; i++)
                at(&l, s + i)[10] ^= 1;
            CHECK(log_restart(&l, &q, s + k + 1) == 0 && log_good(&q, s + k), "%u damaged, then a good one, sector at %u", k, s);
        }
        log_fill(&l, s + per); /* all but the last one of the sector */
        for (uint32_t i = 0; i + 1 < per; i++)
            at(&l, s + i)[10] ^= 1;
        CHECK(log_restart(&l, &q, s + per) == 0 && log_good(&q, s + per - 1), "only the last of the sector is good, sector at %u", s);
        /* every count of damaged ones in front, and three kinds of damage */
        uint32_t lost = 0;
        for (uint32_t k = 0; k < per; k += k < 12 ? 1 : 13)
            for (int kind = 0; kind < 3; kind++) {
                log_fill(&l, s + (k + 9 < per ? k + 9 : per));
                for (uint32_t i = 0; i < k; i++)
                    if (kind == 0)
                        at(&l, s + i)[i % LP0_REC] ^= 1 << i % 8; /* one bit */
                    else if (kind == 1)
                        memset(at(&l, s + i), 0, LP0_REC); /* all zeros */
                    else
                        memset(at(&l, s + i) + 1 + i % 18, 0xFF, LP0_REC - 1 - i % 18); /* cut off */
                lost += log_restart(&l, &q, l.next);
            }
        CHECK(!lost, "%u good records lost behind damaged ones, sector at %u", lost, s);
    }
    /* older records and the numbers go on, also for the restart after this one */
    log_fill(&l, 2 * ring + 3 * per + 40);
    for (uint32_t i = 0; i < 5; i++)
        at(&l, 2 * ring + 3 * per + i)[4] ^= 0x10;
    CHECK(log_restart(&l, &q, l.next) == 0 && q.first == l.first, "after going round: first %u, wanted %u", q.first, l.first);
    CHECK(log_good(&q, q.first) && log_good(&q, 2 * ring + 3 * per - 1), "the older sectors");
    for (int i = 0; i < 300; i++) {
        lp0_log_record_t r = {.time = 1000 + q.next * 60};
        CHECK(!lp0_log_add(&q, &r) && log_good(&q, q.next - 1), "and on");
    }
    CHECK(!lp0_log_open(&l, &FLASH) && l.next == q.next && l.first == q.first, "the restart after that");
    /* nothing good in the newest sector: it is used again from its start, and nothing older is lost */
    log_fill(&l, 2 * per + 30);
    for (uint32_t i = 0; i < 30; i++)
        at(&l, 2 * per + i)[0] ^= 1;
    CHECK(log_restart(&l, &q, 2 * per) == 0, "a sector with nothing good in it");
    /* random damage, a random number of records, restart after restart */
    uint32_t lost = 0, spoiled = 0;
    for (int round = 0; round < 400; round++) {
        uint32_t n = (uint32_t)((rnd() + 1) * 1.4f * ring), end = 0;
        log_fill(&l, n);
        float share = (rnd() + 1) * 0.5f;
        for (uint32_t i = l.first; i < l.next; i++)
            if ((i >= (n ? n - 1 : 0) / per * per || i % 7 == 0) && (rnd() + 1) * 0.5f < share)
                at(&l, i)[(int)((rnd() + 1) * 9.99f)] ^= 0x20, spoiled++;
        for (uint32_t i = l.first; i < l.next; i++)
            end = log_good(&l, i) ? i + 1 : end;
        /* the damaged ones behind the last good one are stepped over, up to the end of their sector */
        lost += log_restart(&l, &q, !end || end % per == 0 ? end : end / per == (n - 1) / per ? n : (end / per + 1) * per);
    }
    CHECK(!lost, "%u good records lost in 400 random restarts", lost);
    printf("log search: %u records damaged at random, %u good ones lost\n", spoiled, lost);
    /* a power cut after each byte of the last record: that record is refused, the rest stays, the next slot is used */
    for (int cut = 0; cut < LP0_REC; cut++)
        for (uint32_t n = 1; n < 2 * per; n += 67) {
            log_fill(&l, n);
            lp0_log_t was = l;
            lp0_log_record_t r = {.time = 77, .hr_x10 = 600};
            fail_after = cut;
            CHECK(lp0_log_add(&l, &r), "power cut");
            fail_after = -1;
            CHECK(log_restart(&was, &q, n + (cut > 0)) == 0 && (!cut || !log_good(&q, n)), "cut after %d bytes of record %u", cut, n);
        }
    /* a right checksum in the wrong place is chance, one in 65,536: it must not move the end of the log */
    log_fill(&l, per + 30);
    {
        uint8_t *p = at(&l, 9 * per + 7);
        lp0_log_record_t odd = {.index = 4000000123u, .time = 5};
        lp0_log_record_pack(&odd, p);
        uint16_t c = lp0_crc16(p, 18);
        p[18] = (uint8_t)c, p[19] = (uint8_t)(c >> 8);
        memset(at(&l, 9 * per), 0, 7 * LP0_REC);
        CHECK(log_restart(&l, &q, per + 30) == 0 && log_good(&q, 0), "a record in the wrong place");
        /* the same in the sector in use */
        log_fill(&l, per + 30);
        lp0_log_record_pack(&odd, at(&l, per + 12));
        c = lp0_crc16(at(&l, per + 12), 18);
        at(&l, per + 12)[18] = (uint8_t)c, at(&l, per + 12)[19] = (uint8_t)(c >> 8);
        CHECK(log_restart(&l, &q, per + 30) == 0 && log_good(&q, 0), "a record in the wrong place, sector in use");
    }
    /* the rest of the flash full of rubbish, again and again */
    lost = 0;
    for (int round = 0; round < 60; round++) {
        log_fill(&l, per + 30);
        for (uint32_t i = 2 * 4096; i < FSIZE; i++)
            fl[i] = (uint8_t)((rnd() + 1) * 127.99f);
        CHECK(!lp0_log_open(&q, &FLASH), "open");
        lost += q.next != per + 30 || q.first || !log_good(&q, 0) || !log_good(&q, per + 29);
    }
    CHECK(!lost, "rubbish hid the log in %u of 60 starts", lost);
    /* reads that fail: up to two in a row are tried again. Three refuse the log, and nothing is written. It opens later as it was */
    log_fill(&l, 2 * per + 150);
    const lp0_flash_t shaky = {shaky_read, f_write, f_erase, FSIZE, 4096};
    shaky_from = 1u << 30, reads = 0;
    CHECK(!lp0_log_open(&q, &shaky), "open");
    lost = 0;
    for (uint32_t at_read = 0, all_reads = reads; at_read < all_reads; at_read++)
        for (uint32_t n = 1; n <= 8; n++) {
            reads = 0, shaky_from = at_read, shaky_n = n;
            int e = lp0_log_open(&q, &shaky);
            lost += n < 3 ? e || q.next != l.next || q.first != l.first : !e;
        }
    CHECK(!lost, "failed reads: %u wrong answers", lost);
    CHECK(log_restart(&l, &q, l.next) == 0, "and later all of it is there");
    /* writes that do nothing must not leave a row of blank places: behind it the restart would not find the good ones */
    log_fill(&l, 3 * per);
    const lp0_flash_t mute = {f_read, no_write, f_erase, FSIZE, 4096};
    l.f = &mute;
    for (int i = 0; i < 9; i++) {
        lp0_log_record_t r = {0};
        CHECK(lp0_log_add(&l, &r) && l.next == 3 * per, "a write that did nothing is noticed");
    }
    l.f = &FLASH;
    while (l.next < 3 * per + 20) {
        lp0_log_record_t r = {.time = 1000 + l.next * 60};
        CHECK(!lp0_log_add(&l, &r), "add");
    }
    CHECK(log_restart(&l, &q, 3 * per + 20) == 0, "minutes after failed writes");
    /* a silent chip reads as blank without an error: nothing may be erased for that */
    log_fill(&l, 2 * ring + 3 * per + 40);
    blank_size = FSIZE;
    const lp0_flash_t silent = {blank_read, f_write, f_erase, FSIZE, 4096};
    CHECK(!lp0_log_open(&q, &silent) && !q.next, "looks empty");
    q.f = &FLASH;
    {
        lp0_log_record_t r = {.time = 1000 + l.next * 60};
        CHECK(!lp0_log_add(&q, &r) && q.next == l.next + 1, "goes on at %u, wanted %u", q.next, l.next + 1);
        lost = 0;
        for (uint32_t i = l.first; i < l.next; i++)
            lost += !log_good(&l, i);
        CHECK(!lost, "%u minutes lost to a silent chip", lost);
    }
    /* erased, then a restart before and after the first new minute: numbers never go back, and the log begins where its minutes are */
    log_fill(&l, 5 * per + 20);
    CHECK(!lp0_log_clear(&l), "clear");
    for (int i = 0; i < 200; i++)
        lp0_log_tick(&l);
    CHECK(!lp0_log_open(&q, &FLASH) && q.next == 6 * per + 1 && q.first == q.next, "restart before a new minute: goes on at %u", q.next);
    log_fill(&l, 5 * per + 20);
    lp0_log_clear(&l);
    {
        lp0_log_record_t r = {.time = 1};
        lp0_log_add(&l, &r);
    }
    for (int i = 0; i < 200; i++)
        lp0_log_tick(&l);
    CHECK(!lp0_log_open(&q, &FLASH) && q.first == 6 * per + 1 && q.next == 6 * per + 2, "restart after it: %u to %u", q.first, q.next);
    /* the power fails at any moment of the erasing: what the phone was told is gone stays gone, and the rest is erased later */
    for (uint32_t count = ring + 3 * per + 40, stop = 1; stop < FSIZE / 4096 + 3; stop++) {
        log_fill(&l, stop % 2 ? count : 5 * per + 20);
        uint32_t was = l.next;
        lp0_log_clear(&l);
        for (uint32_t i = 0; i < stop; i++) {
            lp0_log_tick(&l);
            if (stop % 5 == 0 && i % 7 == 6) {
                lp0_log_record_t r = {.time = 1000 + l.next * 60};
                CHECK(!lp0_log_add(&l, &r), "a new minute");
            }
        }
        uint32_t new_ = l.next - l.first;
        CHECK(!lp0_log_open(&q, &FLASH) && q.first > was && q.next == l.next && q.next - q.first == new_, "stopped after %u: shows %u to %u, was %u", stop, q.first, q.next, was);
        for (uint32_t i = q.first; i < q.next; i++)
            CHECK(log_good(&q, i), "new minute %u", i);
        for (int i = 0; i < 100; i++)
            lp0_log_tick(&q);
        uint32_t old = 0;
        for (uint32_t s = 0; s < FSIZE; s += 4096)
            for (uint32_t k = 0; k < per; k++) {
                const uint8_t *b = fl + s + k * LP0_REC;
                uint32_t i = b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
                old += i != 0xFFFFFFFF && i < q.first - 1;
            }
        CHECK(!q.wipe && !old, "stopped after %u: %u old minutes still on the chip", stop, old);
    }
    /* an empty flash: five reads a sector and no more, or the start takes too long */
    const lp0_flash_t small = {counted_read, f_write, f_erase, FSIZE, 4096}, big = {blank_read, f_write, f_erase, 8u << 20, 4096};
    memset(fl, 0xFF, FSIZE);
    reads = 0;
    CHECK(!lp0_log_open(&q, &small) && !q.next && reads == 5 * FSIZE / 4096, "empty flash: %u reads", reads);
    blank_size = 8u << 20;
    reads = 0;
    CHECK(!lp0_log_open(&q, &big) && !q.next && reads == 10240, "empty 8 MB: %u reads", reads);
    /* a full and healthy one: one read a sector, then the newest sector once and the oldest one's first */
    log_fill(&l, 2 * ring);
    reads = 0;
    CHECK(!lp0_log_open(&q, &small) && reads == FSIZE / 4096 + per + 1, "full flash: %u reads", reads);
}
static uint8_t seq_was;
static uint32_t ecg_place, ecg_wrong, ecg_got;
static void ecg_seen(lp0_dev_t *d, const uint8_t *f, size_t n) { /* a phone that rebuilds the time from the numbers of the events */
    (void)d, (void)n;
    ecg_place += 32u * (uint8_t)(f[1] - seq_was - 1);
    seq_was = f[1];
    for (int i = 0; i < 32; i++, ecg_place++, ecg_got++) {
        int16_t v;
        memcpy(&v, f + 3 + 2 * i, 2);
        ecg_wrong += abs((int)ecg_place - v) > 1; /* each sample says when it was taken. 4 ms is the clock's own step */
    }
}
static void hole_test(void) { /* samples lost in the middle of an ECG: the rest must stay in its place in time */
    lp0_safety_t s = {0};
    for (int hole = 0; hole <= 400; hole += 23) {
        lp0_dev_t d = {.send = ecg_seen, .safety = &s};
        lp0_ecg_place_t p = {0};
        int16_t b[64];
        int en = 0, t = 0;
        seq_was = 255, ecg_place = ecg_wrong = ecg_got = 0;
        for (uint32_t now = 40000; now < 60000; now += 40) {
            int more = 10;
            t = (int)(now - 40000 + 40) / 4 - 10;
            if (t >= 1250 && t < 1250 + hole) { /* nothing comes in, then the driver says so */
                p.gap = true;
                en = 0;
                more = t + 10 > 1250 + hole ? t + 10 - 1250 - hole : 0;
                t += 10 - more;
            }
            for (int i = 0; i < more; i++)
                b[en + i] = (int16_t)(t + i);
            int drop = lp0_ecg_place(&d, &p, now, more);
            memmove(b + en, b + en + drop, (size_t)(more - drop) * 2);
            en += more - drop;
            if (en >= 32) {
                lp0_event(&d, LP0_EVT_ECG, (uint8_t *)b, 64);
                en -= 32;
                memmove(b, b + 32, (size_t)en * 2);
            }
        }
        CHECK(!ecg_wrong && (int)ecg_got > 5000 - hole - 100, "hole of %d samples: %u of %u in the wrong place", hole, ecg_wrong, ecg_got);
    }
}
static uint16_t mtu;
static int records, ends, lost;
static void small_send(lp0_dev_t *d, const uint8_t *f, size_t n) { /* Zephyr refuses a frame longer than the link takes */
    (void)d;
    lost += mtu && n > mtu;
    records += f[0] == LP0_EVT_LOG_RECORD && n <= mtu;
    ends += f[0] == LP0_EVT_LOG_END;
}
static bool learn(lp0_dev_t *d) { return d->frame_max = mtu, true; } /* as ble_room does */
static void link_test(void) { /* a download over a link that takes only 20 bytes, until the phone asks for more */
    memset(fl, 0xFF, sizeof fl);
    lp0_log_t l;
    lp0_log_open(&l, &FLASH);
    for (uint32_t i = 0; i < 50; i++) {
        lp0_log_record_t r = {.time = i};
        lp0_log_add(&l, &r);
    }
    lp0_safety_t s = {0};
    lp0_dev_t d = {.send = small_send, .room = learn, .log = &l, .safety = &s};
    uint8_t b[64], p[8] = {0, 0, 0, 0, 255, 255, 255, 255};
    mtu = 20;
    lp0_receive(&d, b, lp0_frame(b, LP0_CMD_LOG_READ, 1, p, 8));
    for (int i = 0; i < 20; i++)
        lp0_log_pump(&d, 8);
    CHECK(!records && !ends && !lost, "small link: %d records, %d ends, %d thrown away", records, ends, lost);
    mtu = 244;
    while (lp0_log_pump(&d, 8)) {
    }
    CHECK(records == 50 && ends == 1 && !lost, "then all of them: %d", records);
}
/* ---------------------------------------------------------------- the list of alarms */
#define SET 1766966400u /* Monday 29 December 2025, 00:00 UTC */
#define HM(h, m) ((h) * 3600u + (m) * 60u)
#define EVERY 127
static int rings, stops, buzzes, buzz_fx;
static uint32_t rang_at[64];
static void al_send(lp0_dev_t *d, const uint8_t *f, size_t n) {
    memcpy(rx, f, n);
    rxn = n;
    if (f[0] == LP0_EVT_ALARM_STATE && f[3] == 1)
        rang_at[rings++ % 64] = d->unix_s;
    if (f[0] == LP0_EVT_ALARM_STATE && f[3] == 2)
        stops++;
}
static int al_buzz(lp0_dev_t *d, uint8_t e) {
    (void)d;
    buzzes++;
    buzz_fx = e;
    return 0;
}
static uint8_t al_set(lp0_dev_t *d, int n, const lp0_alarm_entry_t *a) {
    uint8_t b[1 + 16 * 4] = {(uint8_t)n};
    for (int i = 0; i < n; i++)
        lp0_alarm_entry_pack(a + i, b + 1 + 4 * i);
    return cmd(d, LP0_CMD_ALARMS, b, (uint8_t)(1 + 4 * n));
}
#define LIST(...) al_set(&d, (int)(sizeof((lp0_alarm_entry_t[]){__VA_ARGS__}) / sizeof(lp0_alarm_entry_t)), (lp0_alarm_entry_t[]){__VA_ARGS__})
static void al_time(lp0_dev_t *d, uint32_t u, int z) {
    uint8_t b[6] = {(uint8_t)u, (uint8_t)(u >> 8), (uint8_t)(u >> 16), (uint8_t)(u >> 24), (uint8_t)z, (uint8_t)(z >> 8)};
    cmd(d, LP0_CMD_SET_TIME, b, 6);
}
/* the band's life at `hz` looks a second, until its clock shows `end` */
static void al_run(lp0_dev_t *d, uint32_t end, int hz) {
    static int part;
    while (d->unix_s < end) {
        d->now_ms += 1000u / hz;
        if (++part >= hz)
            part = 0, d->unix_s++;
        lp0_alarm_tick(d);
    }
}
static lp0_dev_t al_new(uint32_t clock, int zone) {
    static lp0_safety_t s;
    lp0_dev_t d = {.send = al_send, .haptic = al_buzz, .set_time = s_t, .safety = &s, .now_ms = 5000, .unix_s = 77};
    lp0_alarm_tick(&d);
    if (clock)
        al_time(&d, clock, zone);
    rings = stops = buzzes = buzz_fx = 0;
    return d;
}
/* the same question answered another way: the C library's calendar, minute by minute */
static uint32_t next_by_calendar(const lp0_alarm_entry_t *a, int n, uint32_t now, int zone) {
    for (time_t t = (time_t)(now / 60 + 1) * 60, last = t + 9 * 86400; t < last; t += 60) {
        time_t here = t + zone * 60;
        struct tm c;
        gmtime_r(&here, &c);
        for (int i = 0; i < n; i++)
            if (c.tm_hour * 60 + c.tm_min == a[i].minute && (!a[i].days || a[i].days & 1 << (c.tm_wday + 6) % 7))
                return (uint32_t)t;
    }
    return 0;
}
static uint32_t dice(uint32_t n) { /* the same throws on every computer */
    static uint32_t x = 14;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return x % n;
}
static void alarms_test(void) {
    { /* what the list may hold, and how it reads back */
        lp0_dev_t d = al_new(SET + HM(6, 0), 0);
        CHECK(!cmd(&d, LP0_CMD_ALARMS, 0, 0) && rxn == 5 + 1 + 6 && !rx[4] && !rx[8] && !rx[9], "empty at first");
        CHECK(!LIST({405, 31, 14}, {600, 96, 1}, {1439, 0, 123}) && rxn == 5 + 1 + 6 + 12 && rx[9] == 3, "three alarms");
        static const uint8_t want[12] = {405 & 255, 405 >> 8, 31, 14, 600 & 255, 600 >> 8, 96, 1, 1439 & 255, 1439 >> 8, 0, 123};
        CHECK(!memcmp(rx + 10, want, 12), "the answer holds the list");
        CHECK(!cmd(&d, LP0_CMD_ALARMS, 0, 0) && rx[9] == 3 && !memcmp(rx + 10, want, 12), "reading changes nothing");
        CHECK((rx[4] | rx[5] << 8 | rx[6] << 16 | (uint32_t)rx[7] << 24) == SET + HM(6, 45), "and says when the next one rings");
        CHECK(LIST({1440, 1, 1}) == LP0_ST_BAD_ARGUMENT && LIST({1, 128, 1}) == LP0_ST_BAD_ARGUMENT && LIST({1, 1, 0}) == LP0_ST_BAD_ARGUMENT && LIST({1, 1, 124}) == LP0_ST_BAD_ARGUMENT, "values out of range");
        CHECK(LIST({1, 1, 1}, {2, 1, 0}) == LP0_ST_BAD_ARGUMENT, "one wrong alarm spoils the list");
        lp0_alarm_entry_t nine[9];
        for (int i = 0; i < 9; i++)
            nine[i] = (lp0_alarm_entry_t){(uint16_t)i, EVERY, 1};
        CHECK(al_set(&d, 9, nine) == LP0_ST_BAD_ARGUMENT, "nine are too many");
        uint8_t odd[6] = {1, 0, 0, 0, 1, 1};
        CHECK(cmd(&d, LP0_CMD_ALARMS, odd, 6) == LP0_ST_BAD_ARGUMENT && cmd(&d, LP0_CMD_ALARMS, odd, 4) == LP0_ST_BAD_ARGUMENT, "count and length must agree");
        CHECK(!cmd(&d, LP0_CMD_ALARMS, 0, 0) && rx[9] == 3 && !memcmp(rx + 10, want, 12), "a refused list changes nothing");
        CHECK(!al_set(&d, 8, nine) && rx[9] == 8 && rxn == 5 + 1 + 6 + 32, "eight fit");
        CHECK(!al_set(&d, 0, NULL) && !rx[9] && !lp0_alarms_next(&d), "count 0 clears it");
        for (int i = 0; i < 200000; i++) { /* rubbish */
            uint8_t b[60];
            for (size_t k = 0; k < sizeof b; k++)
                b[k] = (uint8_t)dice(256);
            b[0] = (uint8_t)dice(10);
            cmd(&d, LP0_CMD_ALARMS, b, (uint8_t)(dice(4) ? 1u + 4u * b[0] : (uint32_t)dice(60)));
            CHECK(d.alarms_n <= LP0_ALARMS, "count");
        }
    }
    { /* seven days without a phone, 25 looks a second as in the band */
        lp0_dev_t d = al_new(SET + HM(5, 0), 60); /* Monday, 06:00 in Berlin */
        CHECK(!LIST({405, 31, 10}, {570, 96, 20}, {405, 0, 30}, {1410, 4, 40}, {0, 64, 50}), "a week");
        const uint32_t B = SET - 3600, D = 86400; /* midnight in Berlin */
        const uint32_t want[] = {B + HM(6, 45), B + D + HM(6, 45), B + 2 * D + HM(6, 45), B + 2 * D + HM(23, 30), B + 3 * D + HM(6, 45), B + 4 * D + HM(6, 45), B + 5 * D + HM(9, 30), B + 6 * D, B + 6 * D + HM(9, 30)};
        for (int i = 0; i < 9; i++) {
            CHECK(lp0_alarms_next(&d) == want[i], "next %d: %u, wanted %u", i, lp0_alarms_next(&d), want[i]);
            al_run(&d, want[i] - 1, 25);
            CHECK(rings == i, "%d rings before %d", rings, i);
            int b0 = buzzes;
            al_run(&d, want[i] + 90, 25);
            CHECK(rings == i + 1 && rang_at[i] == want[i] && buzzes - b0 == 30 && stops == i + 1, "ring %d at %u, %d buzzes", i, rang_at[i], buzzes - b0);
            if (!i)
                CHECK(d.alarms_n == 4 && buzz_fx == 10, "two on the same minute ring as one, and the one without days is gone");
        }
        CHECK(buzz_fx == 20, "each with its own buzz");
        al_run(&d, B + 7 * D + HM(6, 0), 25);
        CHECK(rings == 9, "nothing else in the week: %d", rings);
    }
    { /* no clock */
        lp0_dev_t d = al_new(0, 0);
        CHECK(!LIST({1, EVERY, 9}, {2, 0, 9}) && !lp0_alarms_next(&d), "taken without a clock, but nothing is due");
        al_run(&d, 3 * 86400, 1);
        d.unix_s = LP0_CLOCK_SET - 400;
        al_run(&d, LP0_CLOCK_SET - 1, 1);
        CHECK(!rings && d.alarms_n == 2, "never rings on a clock that counts from the start");
        al_time(&d, SET + HM(0, 5), 0);
        al_run(&d, SET + HM(23, 0), 1);
        CHECK(!rings, "told the time at 00:05: the alarms from before that are not made up for");
        al_run(&d, SET + 86400 + HM(1, 0), 1);
        CHECK(rings == 2 && rang_at[0] == SET + 86400 + 60 && d.alarms_n == 1, "the next day they ring");
    }
    { /* the clock is put right a little, across an alarm */
        const uint32_t A = SET + HM(7, 0);
        lp0_dev_t d = al_new(A - 5, 0);
        LIST({420, EVERY, 9});
        al_time(&d, A + 3, 0);
        LIST({420, EVERY, 9}); /* the app sends the list straight after, before the band looks again */
        CHECK(rings == 1 && d.alarm_on, "forward over it: rings, and the new list does not stop it");
        al_run(&d, A + 20, 25);
        CHECK(buzzes > 5, "goes on");
        al_time(&d, A - 10, 0);
        LIST({420, EVERY, 9});
        al_run(&d, A + 300, 25);
        CHECK(rings == 1 && lp0_alarms_next(&d) == A + 86400, "back over it: not a second time");
        al_time(&d, A - LP0_ALARM_LATE_S + 300, 0);
        CHECK(lp0_alarms_next(&d) == A + 86400, "and it says so");
        al_run(&d, A + 300, 1);
        CHECK(rings == 1, "back again");
        al_time(&d, A + 86400 + LP0_ALARM_LATE_S, 0);
        CHECK(rings == 2, "ten minutes late: still rings");
        al_time(&d, A + 2 * 86400 + LP0_ALARM_LATE_S + 1, 0);
        al_run(&d, A + 2 * 86400 + 4000, 1);
        CHECK(rings == 2, "later than that: not at a wrong hour");
        al_time(&d, A + 2 * 86400 - 1800, 0);
        al_run(&d, A + 2 * 86400 + 100, 1);
        CHECK(rings == 3, "the clock was half an hour wrong: the right 07:00 counts");
        al_time(&d, A + 2 * 86400 - 3600, 0);
        al_run(&d, A + 2 * 86400 + 100, 1);
        CHECK(rings == 4, "and an hour wrong");
        /* one without days */
        d = al_new(A - 5, 0);
        LIST({420, 0, 9});
        al_time(&d, A + 700, 0);
        al_run(&d, A + 800, 1);
        CHECK(!rings && d.alarms_n == 1 && lp0_alarms_next(&d) == A + 86400, "jumped over: it never rang, so it waits for the next 07:00");
        al_time(&d, A + 86400 - 2, 0);
        al_run(&d, A + 86400, 25);
        CHECK(rings == 1 && !d.alarms_n, "rings once and is gone");
        al_time(&d, A + 86400 - 2, 0);
        LIST({420, 0, 9}); /* an app that is two seconds behind sends it once more */
        al_run(&d, A + 86400 + 100, 1);
        CHECK(rings == 1 && lp0_alarms_next(&d) == A + 2 * 86400, "not twice for the same minute");
    }
    { /* set in the very minute: that one has begun, so the next one counts */
        lp0_dev_t d = al_new(SET + HM(7, 0) + 20, 0);
        LIST({420, 0, 9});
        al_run(&d, SET + 86400 + HM(6, 59), 1);
        CHECK(!rings, "not at once");
        al_run(&d, SET + 86400 + HM(7, 1), 1);
        CHECK(rings == 1, "tomorrow");
    }
    { /* one while another rings, the single alarm beside the list, and who stops what */
        const uint32_t A = SET + HM(7, 0);
        lp0_dev_t d = al_new(A - 60, 0);
        uint8_t one[5] = {0, 0, 0, 0, 77}, none[5] = {0};
        uint32_t t = A + 30;
        for (int i = 0; i < 4; i++)
            one[i] = (uint8_t)(t >> 8 * i);
        CHECK(!cmd(&d, LP0_CMD_ALARM, one, 5) && !LIST({420, EVERY, 9}, {421, EVERY, 11}), "both kinds");
        al_run(&d, A + 10, 25);
        CHECK(rings == 1 && buzz_fx == 9, "the list keeps its own buzz while the single one waits");
        al_run(&d, A + 40, 25);
        CHECK(rings == 2 && buzz_fx == 77 && !stops, "the single one takes over");
        al_run(&d, A + 70, 25);
        CHECK(rings == 3 && buzz_fx == 11 && !stops, "and the next of the list");
        al_run(&d, A + 119, 25);
        CHECK(d.alarm_on && !stops, "a full minute from there");
        al_run(&d, A + 121, 25);
        CHECK(!d.alarm_on && stops == 1, "one end");
        al_run(&d, A + 86400 + 5, 25);
        CHECK(d.alarm_on, "next day");
        CHECK(!al_set(&d, 0, NULL) && d.alarm_on && rx[8] == 1, "an empty list lets it ring, and the answer says that it rings");
        CHECK(!cmd(&d, LP0_CMD_ALARM, none, 5) && !d.alarm_on && stops == 2, "ALARM 0 stops it");
        CHECK(!LIST({420, EVERY, 9}) && !rx[8], "silence");
        CHECK(!cmd(&d, LP0_CMD_ALARM, none, 5) && d.alarms_n == 1, "ALARM 0 leaves the list alone");
        al_run(&d, A + 2 * 86400 + 3, 25);
        d.now_ms += LP0_TAP_QUIET_MS - d.now_ms + d.buzz_ms;
        CHECK(d.alarm_on && !lp0_double_tap(&d) && !d.alarm_on, "two taps stop it");
        al_run(&d, A + 2 * 86400 + 400, 25);
        CHECK(rings == 5, "and it stays silent");
        t = A + 3 * 86400;
        for (int i = 0; i < 4; i++)
            one[i] = (uint8_t)(t >> 8 * i);
        CHECK(!cmd(&d, LP0_CMD_ALARM, one, 5), "an older app sets the same minute");
        al_run(&d, t + 100, 25);
        CHECK(!d.alarm_on && d.now_ms - d.alarm_t0 >= 60000 && d.now_ms - d.alarm_t0 < 101000, "they ring as one");
    }
    { /* the short clock starts again while it rings */
        lp0_dev_t d = al_new(SET + HM(7, 0) - 10, 0);
        d.now_ms = 0u - 30000u;
        LIST({420, EVERY, 9});
        al_run(&d, SET + HM(7, 5), 25);
        CHECK(rings == 1 && buzzes == 30 && !d.alarm_on, "%d buzzes across the wrap", buzzes);
    }
    { /* other zones, and summer time */
        lp0_dev_t d = al_new(SET + HM(12, 0), -480); /* 04:00 in Los Angeles, still Monday */
        LIST({1200, 1, 9});
        CHECK(lp0_alarms_next(&d) == SET + 86400 + HM(4, 0), "Monday 20:00 there is Tuesday 04:00 UTC");
        al_run(&d, SET + 3 * 86400, 1);
        CHECK(rings == 1 && rang_at[0] == SET + 86400 + HM(4, 0), "rings then");
        const uint32_t S = 1774746000; /* Sunday 29 March 2026, 01:00 UTC: Berlin goes from 02:00 to 03:00 */
        d = al_new(S - 7200, 60);
        LIST({420, EVERY, 9}, {150, 0, 8});
        CHECK(lp0_alarms_next(&d) == S + 1800, "02:30, as far as the band knows");
        al_run(&d, S, 1);
        al_time(&d, S, 120);
        CHECK(lp0_alarms_next(&d) == S + HM(4, 0), "07:00 comes an hour earlier");
        al_run(&d, S + 86400, 1);
        CHECK(rings == 2 && rang_at[0] == S + HM(4, 0) && rang_at[1] == S + HM(23, 30), "02:30 does not exist that night: the next one counts");
        d = al_new(SET + HM(5, 55), 60);
        LIST({420, EVERY, 9});
        al_run(&d, SET + HM(6, 1), 1);
        CHECK(rings == 1, "07:00 in Berlin");
        al_time(&d, SET + HM(6, 5), 120);
        al_run(&d, SET + HM(7, 30), 1);
        CHECK(rings == 1, "a zone further east: 07:00 has passed there");
        al_time(&d, SET + HM(9, 0), -300);
        al_run(&d, SET + HM(12, 5), 1);
        CHECK(rings == 2 && rang_at[1] == SET + HM(12, 0), "New York: its 07:00 is a new one");
        d = al_new(SET + HM(6, 3), 0); /* 06:03 */
        LIST({420, EVERY, 9});
        al_time(&d, SET + HM(6, 4), 60);
        al_run(&d, SET + HM(8, 0), 1);
        CHECK(!rings, "a zone that jumps over a minute does not make up for it");
        d = al_new(SET + HM(6, 59) + 58, 0);
        LIST({420, EVERY, 9});
        al_time(&d, SET + HM(7, 0) + 3, 60);
        CHECK(rings == 1, "clock and zone at once: due in the old zone still rings");
    }
    { /* against the calendar: any list, moment and zone. Also that it rings then, and not before */
        int none = 0, late = 0;
        for (int k = 0; k < 4000; k++) {
            uint32_t now = LP0_CLOCK_SET + dice(500000000);
            int zone = ((int)dice(27 * 4 + 1) - 12 * 4) * 15, n = (int)dice(LP0_ALARMS + 1);
            lp0_alarm_entry_t a[LP0_ALARMS];
            for (int i = 0; i < n; i++)
                a[i] = (lp0_alarm_entry_t){(uint16_t)(dice(4) ? dice(1440) : (now + zone * 60) / 60 % 1440), (uint8_t)(dice(3) ? 1u << dice(7) : dice(128)), 9};
            lp0_dev_t d = al_new(now, zone);
            al_set(&d, n, a);
            uint32_t want = next_by_calendar(a, n, now, zone), got = lp0_alarms_next(&d);
            CHECK(got == want, "list %d of %d at %u, zone %d: %u, the calendar says %u", k, n, now, zone, got, want);
            none += !want;
            if (!want)
                continue;
            al_run(&d, want - 1, 1);
            CHECK(!rings, "early");
            al_run(&d, want, 1);
            CHECK(rings == 1 && rang_at[0] == want, "on time");
            late += want - now > 6 * 86400;
        }
        CHECK(none > 100 && late > 20, "the dice also threw empty lists and long waits: %d, %d", none, late);
    }
    { /* 400 days with a phone that comes by at any moment, mostly around the alarm, moves the clock by up to ten minutes and sends the list again */
        lp0_dev_t d = al_new(SET + HM(12, 0), 0);
        int met = 0, off = 0; /* the clock is never more than five minutes from the truth */
        for (int day = 1; day <= 400; day++) {
            uint32_t A = SET + (uint32_t)day * 86400 + HM(7, 0);
            int before = rings;
            LIST({420, EVERY, 9});
            al_run(&d, A - 1500 + dice(900), 1);
            for (int v = (int)dice(6); v > 0; v--) {
                al_run(&d, d.unix_s + dice(400), 1);
                int was = off;
                off = (int)dice(601) - 300;
                al_time(&d, d.unix_s + (uint32_t)(off - was), 0);
                if (dice(3))
                    LIST({420, EVERY, 9});
                met++;
            }
            al_run(&d, A + 3600, 1);
            CHECK(rings == before + 1, "day %d: rang %d times", day, rings - before);
        }
        printf("alarm list: 7 days alone, 4,000 lists as the calendar says, 400 days with %d visits of a phone: once a day\n", met);
    }
}
int main(void) {
    CHECK(lp0_crc16((const uint8_t *)"123456789", 9) == 0x29B1, "crc");
    /* pulse: clean, noisy, drifting */
    float worst = 0;
    for (int bpm = 40; bpm <= 200; bpm += 5)
        for (int lvl = 0; lvl < 3; lvl++) {
            lp0_ppg_t p;
            lp0_ppg_init(&p);
            heart_t h = {0};
            float noise[] = {0.01f, 0.08f, 0.15f};
            for (int i = 0; i < 25 * 40; i++) {
                float v = 200000 - 1500 * ppg_wave((heart(&h, 0.04, bpm, 3), SINCE(h, bpm))) +
                          1500 * noise[lvl] * gauss() + 4000 * sinf(i * 0.04f * 2 * 3.14159f * 0.05f);
                lp0_ppg_push(&p, v);
            }
            float e = fabsf(p.hr - bpm);
            if (e > worst)
                worst = e;
            CHECK(e < 3.0f, "pulse %d level %d read %.1f conf %.2f", bpm, lvl, p.hr, p.conf);
        }
    printf("pulse: worst error %.2f bpm over 40 to 200 bpm, 3 noise levels\n", worst);
    {
        lp0_ppg_t p;
        lp0_ppg_init(&p);
        for (int i = 0; i < 1500; i++)
            lp0_ppg_push(&p, 200000 + 300 * gauss());
        CHECK(p.conf < 0.45f, "noise alone looked like a pulse: conf %.2f hr %.1f", p.conf, p.hr);
        printf("no pulse, only noise: confidence %.2f, rate shown %.0f\n", p.conf, p.hr);
    }
    for (int j = 20; j <= 80; j += 20) {
        lp0_ppg_t p;
        lp0_ppg_init(&p);
        heart_t h = {0};
        float s = 0;
        int c = 0;
        for (int i = 0; i < 25 * 300; i++)
            if (lp0_ppg_push(&p, 200000 - 1500 * ppg_wave((heart(&h, 0.04, 60, j), SINCE(h, 60))) +
                                     15 * gauss()) &&
                i > 1500) {
                s += p.rmssd;
                c++;
            }
        printf("variability: true RMSSD %.0f ms, read %.0f ms\n", j * 1.414f, s / c);
        CHECK(fabsf(s / c - j * 1.414f) < 0.35f * j * 1.414f, "rmssd");
    }
    float eworst = 0; /* heart trace */
    for (int bpm = 45; bpm <= 180; bpm += 15) {
        lp0_ecg_t e = {0};
        heart_t h = {0};
        int beats = 0;
        for (int i = 0; i < LP0_ECG_HZ * 30; i++) {
            heart(&h, 1.0 / LP0_ECG_HZ, bpm, 1);
            float v = ecg_wave((float)(h.t - h.beat), 60.0f / bpm) + 0.03f * gauss() +
                      0.3f * sinf(i * 0.0061f) + 0.03f * sinf(i * 2 * 3.14159f * 50 / LP0_ECG_HZ);
            beats += lp0_ecg_push(&e, v);
        }
        if (fabsf(e.hr - bpm) > eworst)
            eworst = fabsf(e.hr - bpm);
        CHECK(fabsf(e.hr - bpm) < 1.5f, "ecg %d read %.1f", bpm, e.hr);
        CHECK(abs(beats - (int)(28 * bpm / 60.0f)) <= 3, "ecg beats %d at %d", beats, bpm);
    }
    printf("ecg rate: worst error %.2f bpm over 45 to 180 bpm\n", eworst);
    {
        lp0_motion_t m = {0};
        for (int i = 0; i < 25 * 60; i++) {
            float s = sinf(2 * 3.14159f * 1.8f * i / 25.0f);
            lp0_motion_push(&m, 0.02f * gauss(), 0, 1 + 0.25f * s);
        }
        printf("steps: 108 taken, counted %u\n", m.steps);
        CHECK(abs((int)m.steps - 108) <= 5, "steps %u", m.steps);
        lp0_motion_t q = {0};
        for (int i = 0; i < 1500; i++)
            lp0_motion_push(&q, 0.01f * gauss(), 0.01f * gauss(), 1);
        CHECK(q.steps == 0, "steps at rest %u", q.steps);
    }
    /* log: wrap, reboot, power cut, damage */
    memset(fl, 0xFF, FSIZE);
    lp0_log_t l;
    CHECK(!lp0_log_open(&l, &FLASH) && l.next == 0, "empty log");
    lp0_log_record_t r = {0}, g;
    uint32_t total = l.slots * 2 + 37;
    for (uint32_t i = 0; i < total; i++) {
        r.time = 1000 + i * 60;
        r.hr_x10 = (uint16_t)(600 + i % 90);
        CHECK(!lp0_log_add(&l, &r), "add");
        if (i % 977 == 0) {
            lp0_log_t q;
            lp0_log_open(&q, &FLASH);
            CHECK(q.next == l.next && q.first == l.first, "reopen at %u gives %u..%u want %u..%u", i, q.first,
                  q.next, l.first, l.next);
        }
    }
    CHECK(!lp0_log_get(&l, l.next - 1, &g) && g.time == 1000 + (total - 1) * 60, "newest");
    CHECK(!lp0_log_get(&l, l.first, &g) && g.index == l.first, "oldest");
    CHECK(lp0_log_get(&l, l.first - 1, &g), "expired must be gone");
    printf("log: %u records written into %u slots, kept %u\n", total, l.slots, l.next - l.first);
    fail_after = 7;
    lp0_log_add(&l, &r);
    fail_after = -1;
    {
        lp0_log_t q;
        lp0_log_open(&q, &FLASH);
        r.time = 77;
        CHECK(!lp0_log_add(&q, &r), "add after power cut");
        CHECK(!lp0_log_get(&q, q.next - 1, &g) && g.time == 77, "record after power cut");
        CHECK(lp0_log_get(&q, q.next - 2, &g), "half-written record must be refused");
        l = q;
    }
    /* safety */
    lp0_safety_t s = {0};
    s.ecg_on = true;
    s.ecg_until = 30000;
    CHECK(!lp0_safety_tick(&s, 1000, false), "ecg may run");
    CHECK(lp0_safety_tick(&s, 1100, true) && !s.ecg_on, "charger must stop ecg");
    CHECK(!lp0_safety_ecg_allowed(&s), "ecg blocked on charger");
    s = (lp0_safety_t){0};
    s.led_on = true;
    s.led_since = 0;
    for (uint32_t t = 0; t < 5000; t += 100) {
        s.last_frame = t;
        lp0_safety_tick(&s, t, false);
    }
    CHECK(s.led_on, "healthy leds stay on");
    for (uint32_t t = 5000; t < 7200; t += 100)
        lp0_safety_tick(&s, t, false);
    CHECK(!s.led_on && s.fault, "stuck leds must go off");
    s = (lp0_safety_t){0};
    {
        lp0_safety_t w = {0};
        w.ecg_on = true;
        w.ecg_until = 500;
        CHECK(!lp0_safety_tick(&w, 0xFFFFFF00u, false), "clock wrap keeps ecg");
        CHECK(lp0_safety_tick(&w, 600, false), "clock wrap ends ecg");
    }
    /* protocol */
    lp0_dev_t d = {
        .send = s_send, .haptic = s_h, .light = s_l, .battery = s_b, .contact = s_c, .ecg = s_e, .set_time = s_t, .log = &l, .safety = &s};
    CHECK(cmd(&d, LP0_CMD_GET_INFO, 0, 0) == 0 && rxn == 5 + 1 + LP0_INFO_SIZE, "info");
    uint8_t t6[6] = {1, 2, 3, 4, 74, 1};
    CHECK(!cmd(&d, LP0_CMD_SET_TIME, t6, 6) && tset == 0x04030201, "time");
    CHECK(cmd(&d, LP0_CMD_SET_TIME, t6, 5) == LP0_ST_BAD_ARGUMENT, "short time");
    uint8_t u = 14;
    CHECK(!cmd(&d, LP0_CMD_HAPTIC, &u, 1) && hapt == 14, "haptic");
    CHECK(cmd(&d, 99, 0, 0) == LP0_ST_UNKNOWN, "unknown");
    /* alarm: rings on time, every 2 s for a minute, stops when told, never at a wrong hour. Also across the clock wrap */
    for (uint32_t t0 = 50000;; t0 = 0xFFFFF000u) {
        uint8_t al[5] = {0, 0, 0, 0, 47};
#define AT(x) (al[0] = (uint8_t)(x), al[1] = (uint8_t)((x) >> 8), al[2] = (uint8_t)((x) >> 16), al[3] = (uint8_t)((x) >> 24), cmd(&d, LP0_CMD_ALARM, al, 5))
        const uint32_t U = 1800000000u;
        d.unix_s = U;
        d.now_ms = t0;
        CHECK(AT(U) == LP0_ST_BAD_ARGUMENT && AT(U - 5) == LP0_ST_BAD_ARGUMENT && AT(U + 9 * 86400u) == LP0_ST_BAD_ARGUMENT && !d.alarm_at, "alarm in the past or too far");
        al[4] = 0;
        CHECK(AT(U + 10) == LP0_ST_BAD_ARGUMENT, "alarm without a buzz");
        al[4] = 47;
        CHECK(!AT(U + 10), "alarm set");
        int buzz = 0, first = -1, last = -1;
        for (int i = 0; i < 25 * 90; i++) {
            d.now_ms = t0 + i * 40;
            d.unix_s = U + i / 25;
            hapt = 0;
            lp0_alarm_tick(&d);
            if (hapt == 47) {
                buzz++;
                last = i / 25;
                if (first < 0)
                    first = i / 25;
            }
        }
        CHECK(buzz == 30 && first == 10 && last == 68 && !d.alarm_on && !d.alarm_at, "alarm rings 30 times in one minute");
        d.unix_s = U;
        CHECK(!AT(U + 1), "alarm again");
        d.unix_s = U + 1;
        lp0_alarm_tick(&d);
        CHECK(d.alarm_on && rx[0] == LP0_EVT_ALARM_STATE && rx[3] == 1, "alarm reports");
        CHECK(!AT(0) && !d.alarm_on, "alarm stopped by the phone");
        d.now_ms += 5000;
        hapt = 0;
        lp0_alarm_tick(&d);
        CHECK(!hapt, "silent after the stop");
        /* double tap: stops a ringing alarm, else asks for the battery. The motor's own shaking must not count */
        CHECK(lp0_double_tap(&d) && !d.alarm_on, "tap without an alarm shows the battery");
        d.unix_s = U;
        CHECK(!AT(U + 1), "alarm to tap away");
        d.unix_s = U + 1;
        lp0_alarm_tick(&d); /* buzzes now */
        uint32_t b0 = d.now_ms;
        d.now_ms = b0 + LP0_TAP_QUIET_MS - 1;
        CHECK(!lp0_double_tap(&d) && d.alarm_on, "a tap during the buzz is not trusted");
        hapt = 0;
        d.now_ms = b0 + LP0_ALARM_BUZZ_MS;
        lp0_alarm_tick(&d);
        CHECK(!hapt, "but it holds the next buzz back");
        rx[0] = 0;
        CHECK(!lp0_double_tap(&d) && !d.alarm_on && rx[0] == LP0_EVT_ALARM_STATE && rx[3] == 2, "so the next tap stops the alarm, and the phone hears it");
        d.now_ms += 5000;
        lp0_alarm_tick(&d);
        CHECK(!hapt, "silent after the tap");
        CHECK(!cmd(&d, LP0_CMD_HAPTIC, &u, 1) && !lp0_double_tap(&d), "a buzz from the phone is no tap");
        d.now_ms += LP0_TAP_QUIET_MS;
        CHECK(lp0_double_tap(&d), "after it, a tap counts again");
        /* a person who taps in step with the buzz, whatever the first moment: heard at the second try */
        for (uint32_t first = 0; first < 2000; first += 40) {
            d.now_ms += 5000;
            d.unix_s = U;
            CHECK(!AT(U + 1), "alarm");
            d.unix_s = U + 1;
            for (uint32_t t1 = d.now_ms; d.now_ms - t1 <= first + 2000; d.now_ms += 40) {
                lp0_alarm_tick(&d);
                if (d.now_ms - t1 == first || d.now_ms - t1 == first + 2000)
                    lp0_double_tap(&d);
            }
            CHECK(!d.alarm_on, "a tap every 2 s stops the alarm at the second one");
        }
        /* the motor fools the chip at every buzz: the alarm must still ring its minute out */
        d.unix_s = U;
        CHECK(!AT(U + 1), "alarm with a false tap at every buzz");
        d.unix_s = U + 1;
        buzz = 0;
        for (uint32_t t1 = d.now_ms, tap = 0; d.now_ms - t1 < 70000; d.now_ms += 40) {
            hapt = 0;
            lp0_alarm_tick(&d);
            if (hapt) {
                buzz++;
                tap = d.now_ms + 600;
            }
            if (d.now_ms == tap)
                lp0_double_tap(&d);
            if (d.now_ms - t1 < 59000)
                CHECK(d.alarm_on, "false taps never stop it");
        }
        CHECK(buzz >= 20 && !d.alarm_on, "false taps leave most of the buzzes");
        hapt = 0;
        CHECK(!AT(U + 100), "alarm before a clock jump");
        d.unix_s = U + 100 + LP0_ALARM_LATE_S + 1;
        lp0_alarm_tick(&d);
        CHECK(!hapt && !d.alarm_on && !d.alarm_at, "far too late: dropped");
        /* charging watch */
        lp0_charge_t c = {0};
        uint32_t m = 60000;
        CHECK(!lp0_charge_stuck(&c, t0, true, 40) && !lp0_charge_stuck(&c, t0 + 29 * m, true, 40) && lp0_charge_stuck(&c, t0 + 31 * m, true, 40), "no gain in 30 minutes");
        CHECK(!lp0_charge_stuck(&c, t0 + 32 * m, true, 41) && !lp0_charge_stuck(&c, t0 + 60 * m, true, 41) && lp0_charge_stuck(&c, t0 + 63 * m, true, 41), "a gain clears it");
        CHECK(!lp0_charge_stuck(&c, t0 + 64 * m, false, 41) && !lp0_charge_stuck(&c, t0 + 200 * m, false, 41) && !lp0_charge_stuck(&c, t0 + 201 * m, true, 41), "off the charger");
        CHECK(!lp0_charge_stuck(&c, t0 + 202 * m, true, 97) && !lp0_charge_stuck(&c, t0 + 300 * m, true, 97), "nearly full is no fault");
        CHECK(!lp0_charge_stuck(&c, t0 + 301 * m, true, 94) && lp0_charge_stuck(&c, t0 + 332 * m, true, 94), "full for hours, then 94 %%: 30 minutes from there");
        if (t0 == 0xFFFFF000u)
            break;
    }
    u = 30;
    s.charging = true;
    CHECK(cmd(&d, LP0_CMD_ECG_START, &u, 1) == LP0_ST_REFUSED_CHARGING && !ecg_on, "ecg on charger");
    s.fault = true;
    CHECK(cmd(&d, LP0_CMD_ECG_START, &u, 1) == LP0_ST_REFUSED_CHARGING && !ecg_on, "ecg on charger after a sensor fault");
    s.charging = false;
    CHECK(cmd(&d, LP0_CMD_ECG_START, &u, 1) == LP0_ST_NO_SENSOR && !ecg_on, "ecg after a sensor fault");
    s.fault = false;
    CHECK(!cmd(&d, LP0_CMD_ECG_START, &u, 1) && ecg_on && s.ecg_on, "ecg start");
    CHECK(cmd(&d, LP0_CMD_ECG_START, &u, 1) == LP0_ST_BUSY, "second start");
    CHECK(!cmd(&d, LP0_CMD_ECG_STOP, 0, 0) && !ecg_on && !s.ecg_on && !s.ecg_phase, "ecg stop");
#define LAST (rx[0] == LP0_EVT_ECG_STATE ? rx[3] : 0)
    for (uint32_t t0 = 0;; t0 = 0xFFFFF000u) { /* again across the 49-day clock wrap */
        d.now_ms = t0;
        skin = 1;
        CHECK(cmd(&d, LP0_CMD_ECG_START, &u, 1) == LP0_ST_FRAME_ON_SKIN && !ecg_on, "frame on wrist refused");
        skin = -1;
        CHECK(cmd(&d, LP0_CMD_ECG_START, &u, 1) == LP0_ST_NO_SENSOR && !ecg_on, "no contact sensor");
        skin = 0;
        CHECK(!cmd(&d, LP0_CMD_ECG_START, &u, 1) && ecg_on, "start untouched");
        CHECK(run(&d, 4000) == 0 && s.ecg_phase == 1, "nothing sent before the finger");
        skin = 1;
        int live = run(&d, 30000);
        CHECK(live == 750 && s.ecg_on, "live %d", live);
        CHECK(LAST == LP0_ECG_RECORDING, "recording event");
        run(&d, 80);
        CHECK(!ecg_on && !s.ecg_phase && LAST == LP0_ECG_FINISHED, "30 s after the finger, it ends");
        skin = 0;
        CHECK(!cmd(&d, LP0_CMD_ECG_START, &u, 1), "again");
        run(&d, 10400);
        CHECK(!ecg_on && LAST == LP0_ECG_NO_FINGER, "gives up without a finger");
        cmd(&d, LP0_CMD_ECG_START, &u, 1);
        run(&d, 400);
        skin = 1;
        run(&d, 2000);
        skin = 0;
        CHECK(run(&d, 400) == 10, "a short slip is forgiven");
        skin = 1;
        run(&d, 400);
        CHECK(ecg_on, "still recording");
        skin = 0;
        run(&d, 600);
        CHECK(!ecg_on && LAST == LP0_ECG_FINGER_LIFTED, "a real lift ends it");
        cmd(&d, LP0_CMD_ECG_START, &u, 1);
        skin = 1;
        run(&d, 1000);
        s.charging = true;
        run(&d, 40);
        CHECK(!ecg_on && LAST == LP0_ECG_CHARGER, "charger ends it");
        s.charging = false;
        if (t0)
            break;
    }
    skin = 0;
    /* lights */
    uint8_t li[6] = {1, 2, 3, 4, 0xF4, 1};
    CHECK(!cmd(&d, LP0_CMD_LIGHT, li, 6) && !memcmp(lit, li, 4) && lit_ms == 500, "light");
    CHECK(cmd(&d, LP0_CMD_LIGHT, li, 5) == LP0_ST_BAD_ARGUMENT, "old light format");
    CHECK(!cmd(&d, LP0_CMD_SHOW_BATTERY, 0, 0) && batt == 1, "show battery");
    for (int pct = 0; pct <= 255; pct++) {
        uint8_t v[4], n = 0;
        int q = pct > 100 ? 100 : pct, want = q == 0 ? 1 : (q + 24) / 25;
        lp0_bar(LP0_BAR_BATTERY, (uint8_t)pct, 0, v);
        for (int i = 0; i < 4; i++)
            n += v[i] == 100;
        CHECK(n == want && v[0], "battery %d lights %d", pct, n);
        for (uint32_t t = 0; t < 4000; t += 40) {
            uint8_t w[4];
            lp0_bar(LP0_BAR_CHARGING, (uint8_t)pct, t, w);
            for (int i = 0; i < 4; i++)
                CHECK(w[i] <= 60 && (i < q / 25 ? w[i] == 60 : i > q / 25 ? !w[i] : 1), "charging %d", pct);
        }
    }
    for (uint32_t t = 0; t < 3000; t += 40) {
        uint8_t v[4];
        lp0_bar(LP0_BAR_PAIR, 50, t, v);
        CHECK(v[0] + v[1] + v[2] + v[3] == 100 && v[3 - t / 240 % 4], "pair sweep");
        lp0_bar(LP0_BAR_LOW, 5, t, v);
        CHECK(!v[1] && !v[2] && !v[3] && (v[0] == 100) == (t < 150), "low blink");
    }
    u = 61;
    CHECK(cmd(&d, LP0_CMD_ECG_START, &u, 1) == LP0_ST_BAD_ARGUMENT, "ecg too long");
    { /* blood oxygen: refused where it cannot work, never together with an ECG */
        bool was = s.charging, had = s.fault;
        uint8_t ph = s.ecg_phase, five = 5;
        s.charging = s.fault = false, s.ecg_phase = 0, d.spo2 = NULL, d.spo2_on = false;
        CHECK(cmd(&d, LP0_CMD_SPO2_START, 0, 0) == LP0_ST_NO_SENSOR && !d.spo2_on, "no red and infrared");
        d.spo2 = ox_light;
        s.charging = true;
        CHECK(cmd(&d, LP0_CMD_SPO2_START, 0, 0) == LP0_ST_REFUSED_CHARGING && !ox_lit, "on the charger");
        s.charging = false, s.fault = true;
        CHECK(cmd(&d, LP0_CMD_SPO2_START, 0, 0) == LP0_ST_NO_SENSOR && !ox_lit, "after a sensor fault");
        s.fault = false, s.ecg_phase = 1;
        CHECK(cmd(&d, LP0_CMD_SPO2_START, 0, 0) == LP0_ST_BUSY && !ox_lit, "during an ECG");
        s.ecg_phase = 0;
        CHECK(cmd(&d, LP0_CMD_SPO2_START, &five, 1) == LP0_ST_BAD_ARGUMENT, "takes no argument");
        CHECK(!cmd(&d, LP0_CMD_SPO2_START, 0, 0) && d.spo2_on && ox_lit, "start");
        CHECK(cmd(&d, LP0_CMD_SPO2_START, 0, 0) == LP0_ST_BUSY && cmd(&d, LP0_CMD_ECG_START, &five, 1) == LP0_ST_BUSY, "one at a time");
        CHECK(!cmd(&d, LP0_CMD_SPO2_STOP, 0, 0) && !d.spo2_on && !ox_lit, "stop");
        CHECK(!cmd(&d, LP0_CMD_SPO2_STOP, 0, 0), "stop twice");
        s.charging = was, s.fault = had, s.ecg_phase = ph;
    }
    { /* a restart: only when the band can, never during a reading */
        uint8_t one = 1;
        CHECK(cmd(&d, LP0_CMD_RESTART, 0, 0) == LP0_ST_UNKNOWN, "a band that cannot restart says so");
        d.restart = s_r;
        CHECK(cmd(&d, LP0_CMD_RESTART, &one, 1) == LP0_ST_BAD_ARGUMENT && !restarts, "takes no argument");
        s.ecg_phase = 1;
        CHECK(cmd(&d, LP0_CMD_RESTART, 0, 0) == LP0_ST_BUSY && !restarts, "not during an ECG");
        s.ecg_phase = 0, d.spo2_on = true;
        CHECK(cmd(&d, LP0_CMD_RESTART, 0, 0) == LP0_ST_BUSY && !restarts, "nor a blood oxygen reading");
        d.spo2_on = false;
        CHECK(cmd(&d, LP0_CMD_RESTART, 0, 0) == LP0_ST_OK && restarts == 1, "asked for once");
        CHECK(cmd(&d, LP0_CMD_RESTART, 0, 0) == LP0_ST_BUSY && restarts == 2, "the band may say no");
        d.restart = NULL;
    }
    uint8_t er[4] = {1, 2, 3, 4};
    CHECK(cmd(&d, LP0_CMD_LOG_ERASE, er, 4) == LP0_ST_BAD_ARGUMENT && d.log->next, "erase needs its key");
    uint8_t rd[8] = {0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};
    frames = 0;
    CHECK(!cmd(&d, LP0_CMD_LOG_READ, rd, 8), "log read");
    while (lp0_log_pump(&d, 8)) {
    }
    CHECK(rx[0] == LP0_EVT_LOG_END, "log end");
    printf("log sync: %d frames for %u slots\n", frames, l.next - l.first);
    /* erasing 2,048 sectors at once would take 92 s; the watchdog bites after 4 */
    uint8_t key[4] = {0x53, 0x41, 0x52, 0x45};
    uint32_t end = l.next;
    erases = 0;
    CHECK(!cmd(&d, LP0_CMD_LOG_ERASE, key, 4) && erases == 0, "erase command: %d sectors in one go", erases);
    CHECK(l.first == l.next && l.next >= end, "empty at once, numbers go on");
    uint32_t from = l.next;
    for (int i = 0; l.wipe && i < 1000; i++) {
        int was = erases;
        lp0_log_tick(&l);
        CHECK(erases - was <= 1, "one sector per tick");
        if (i % 3 == 0) {
            lp0_log_record_t r = {.time = 5000 + i};
            CHECK(!lp0_log_add(&l, &r), "add while erasing");
        }
    }
    CHECK(!l.wipe, "erase finishes");
    lp0_log_record_t mark;
    CHECK(lp0_log_get(&l, from, &mark) && l.first == from + 1, "the mark is no minute");
    for (uint32_t i = from + 1; i < l.next; i++) {
        lp0_log_record_t r;
        CHECK(!lp0_log_get(&l, i, &r) && r.time >= 5000, "record %u added while erasing", i);
    }
    for (int s = 0; s < FSIZE; s += 4096) {
        lp0_log_record_t r;
        bool blank = fl[s] == 0xFF && fl[s + 1] == 0xFF && fl[s + 2] == 0xFF && fl[s + 3] == 0xFF;
        uint32_t i = fl[s] | fl[s + 1] << 8 | fl[s + 2] << 16 | (uint32_t)fl[s + 3] << 24;
        CHECK(blank || i == from || (i > from && !lp0_log_get(&l, i, &r)), "old data left in sector %d", s / 4096);
    }
    lp0_log_t again;
    lp0_log_open(&again, &FLASH);
    CHECK(again.next == l.next, "found again after a restart");
    for (int i = 0; i < 400000; i++) {
        uint8_t b[64];
        int n = (int)((rnd() + 1) * 31.9f);
        for (int k = 0; k < n; k++)
            b[k] = (uint8_t)((rnd() + 1) * 127.9f);
        if (n > 5 && i % 2) {
            b[2] = (uint8_t)(n - 5);
            b[0] %= 20; /* every command there is, and two there are not */
            if (b[0] == LP0_CMD_LOG_ERASE)
                b[0] = 0;
            uint16_t c = lp0_crc16(b, n - 2);
            b[n - 2] = (uint8_t)c;
            b[n - 1] = (uint8_t)(c >> 8);
        }
        lp0_receive(&d, b, n);
        lp0_log_pump(&d, 2);
        lp0_ecg_tick(&d);
    }
    CHECK(d.log->next >= d.log->first, "state after 400,000 random frames");
    printf("random input: 400,000 frames, no crash\n");
    lp0_minute_t mi = {0}; /* the log holds the average of the minute, not its last second */
    CHECK(lp0_minute_take(&mi) == 0, "a minute without a pulse");
    for (int i = 0; i < 60; i++)
        lp0_minute_push(&mi, i < 20 ? 0 : i < 40 ? 500 : 601);
    uint16_t av = lp0_minute_take(&mi);
    CHECK(av == 551, "average of the seconds with a pulse: %d", av);
    CHECK(lp0_minute_take(&mi) == 0, "the next minute starts empty");
    for (int good = LP0_MINUTE_CLEAR - 1; good <= LP0_MINUTE_CLEAR; good++) { /* noise has a clear second now and then */
        for (int i = 0; i < 60; i++)
            lp0_minute_push(&mi, i < good ? 700 : 0);
        av = lp0_minute_take(&mi);
        CHECK(av == (good < LP0_MINUTE_CLEAR ? 0 : 700), "%d clear seconds: %d", good, av);
    }
    link_test();
    hole_test();
    alarms_test();
    log_scan_test();
    worn_test();
    printf("%d checks, %d failed\n", all, bad);
    return bad != 0;
}
