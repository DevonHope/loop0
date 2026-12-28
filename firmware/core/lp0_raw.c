#include "lp0_raw.h"
#define HEAD LP0_RAW_PAGE_SIZE
#define BIT(m, i) ((m)[(i) >> 3] >> ((i) & 7) & 1)
#define SET(m, i) ((m)[(i) >> 3] |= (uint8_t)(1 << ((i) & 7)))
static const uint8_t WIDE[4] = {4, 6, 2, 8}, FULL[4] = {25, 20, 64, 16}; /* bytes per sample; samples per run */
static const uint16_t STEP[4] = {40, 40, 4, 40};                 /* ms between samples */
uint32_t lp0_crc32(uint32_t c, const void *d, size_t n) {
    const uint8_t *p = d;
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}
static uint32_t le32(const uint8_t *b) {
    return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}
/* 1 = a sound page header, 0 = never written, -1 = damaged, -2 = the chip did not answer */
static int head(lp0_raw_t *r, uint32_t page, uint32_t *seq, uint16_t *used, uint32_t *crc) {
    uint8_t h[HEAD];
    int e = r->f->read(r->f->ctx, page, 0, h, HEAD);
    if (e < 0)
        return e == LP0_NAND_DAMAGED ? -1 : -2;
    bool blank = true;
    for (int i = 0; i < HEAD; i++)
        blank &= h[i] == 0xFF;
    if (blank)
        return 0;
    if (le32(h) != LP0_RAW_MAGIC || lp0_crc16(h, HEAD - 2) != (h[HEAD - 2] | h[HEAD - 1] << 8))
        return -1;
    *seq = le32(h + 4);
    *crc = le32(h + 16);
    *used = (uint16_t)(h[20] | h[21] << 8);
    if (h[23] & LP0_RAW_WIPED >> 8 && *seq >= r->cut)
        r->wiped = *seq, r->cut = *seq + !*used;
    return *used <= LP0_RAW_BYTES - HEAD ? 1 : -1;
}
void lp0_raw_open(lp0_raw_t *r, const lp0_nand_t *f) {
    memset(r, 0, sizeof *r);
    memset(r->base, 0xFF, sizeof r->base);
    r->f = f;
    r->state = LP0_RAW_SCANNING;
}
static void retire(lp0_raw_t *r, uint32_t b) {
    r->base[b] = LP0_RAW_NONE;
    if (!BIT(r->mark, b)) {
        SET(r->mark, b);
        r->bad++;
    }
}
/* not an answer: look at the same block again at the next tick. A chip that stays silent must not pass for an empty one */
static void again(lp0_raw_t *r) {
    if (++r->tries > 20) /* a dead bus takes 0.2 s each time */
        r->state = LP0_RAW_DEAD;
}
static void scan(lp0_raw_t *r) {
    uint32_t seq, crc;
    uint16_t used;
    for (int k = 0; k < LP0_RAW_SCAN && r->todo < LP0_RAW_BLOCKS; k++, r->todo++) {
        uint32_t b = r->todo;
        int bad = r->f->bad(r->f->ctx, b);
        if (bad < 0) {
            again(r);
            return;
        }
        if (bad) {
            retire(r, b);
            continue;
        }
        /* the first page numbers the block. If it is damaged a later one does it; a block with a torn first
         * page and nothing after it stays without a number and is reused like an old one */
        for (uint32_t p = 0; p < LP0_RAW_PAGES; p++) {
            int h = head(r, b * LP0_RAW_PAGES + p, &seq, &used, &crc);
            if (h == -2) {
                again(r);
                return;
            }
            if (h == 1)
                r->base[b] = seq - p;
            if (h >= 0)
                break;
        }
    }
    if (r->todo < LP0_RAW_BLOCKS)
        return;
    r->block = LP0_RAW_BLOCKS - 1;
    r->next = 0;
    bool any = false;
    for (uint32_t b = 0; b < LP0_RAW_BLOCKS; b++)
        if (r->base[b] != LP0_RAW_NONE && (!any || r->base[b] >= r->next)) {
            any = true;
            r->next = r->base[b];
            r->block = (uint16_t)b;
        }
    if (any) { /* count every page that holds anything, torn ones too */
        int p = LP0_RAW_PAGES - 1;
        while (p && head(r, r->block * LP0_RAW_PAGES + (uint32_t)p, &seq, &used, &crc) == 0)
            p--;
        r->next += (uint32_t)p + 1;
    }
    /* never write on into a block that may hold a half-written page: start a new one, but only when there is
     * a full page to store, so a band that keeps restarting does not eat its own log */
    r->page = LP0_RAW_PAGES;
    r->state = r->bad >= LP0_RAW_BLOCKS / 2 ? LP0_RAW_DEAD : LP0_RAW_READY;
    for (uint32_t b = 0; b < LP0_RAW_BLOCKS; b++)
        if (r->base[b] < r->wiped) { /* the phone had it erased, and the power failed before it was done: go on with that */
            r->base[b] = LP0_RAW_NONE;
            if (r->state == LP0_RAW_READY)
                r->state = LP0_RAW_ERASING, r->todo = 0;
        }
}
static bool store(lp0_raw_t *r);
void lp0_raw_tick(lp0_raw_t *r) {
    if (r->state == LP0_RAW_SCANNING)
        scan(r);
    else if (r->state == LP0_RAW_ERASING && r->unnumbered) {
        if (!r->used) /* a page without samples will do: it carries the numbers over a restart */
            r->t0 = r->now;
        if (!store(r) && ++r->tries > 20)
            r->unnumbered = false;
    } else if (r->state == LP0_RAW_ERASING) {
        for (int k = 0; k < 2 && r->todo < LP0_RAW_BLOCKS; r->todo++) {
            uint32_t b = r->todo;
            if (BIT(r->mark, b) || r->base[b] != LP0_RAW_NONE) /* bad, or already in use again */
                continue;
            k++;
            int e = r->f->erase(r->f->ctx, b);
            if (e == LP0_NAND_WORN) {
                r->f->mark(r->f->ctx, b);
                retire(r, b);
            } else if (e && r->tries++ < 20)
                break; /* the same block at the next tick */
        }
        if (r->todo >= LP0_RAW_BLOCKS)
            r->state = LP0_RAW_READY;
    }
}
static bool open_block(lp0_raw_t *r) {
    int worn = 0;
    for (uint32_t k = 0; k < LP0_RAW_BLOCKS; k++) {
        uint32_t b = r->block = (uint16_t)((r->block + 1u) % LP0_RAW_BLOCKS);
        if (BIT(r->mark, b))
            continue;
        int e = BIT(r->worn, b) ? LP0_NAND_WORN : r->f->erase(r->f->ctx, b);
        if (e && e != LP0_NAND_WORN)
            e = r->f->erase(r->f->ctx, b);
        if (e && e != LP0_NAND_WORN) { /* the chip does not answer, twice. The next page tries this block again */
            r->block = (uint16_t)((b + LP0_RAW_BLOCKS - 1) % LP0_RAW_BLOCKS);
            return false;
        }
        if (e) {
            r->f->mark(r->f->ctx, b);
            retire(r, b);
            if (r->bad >= LP0_RAW_BLOCKS / 2) /* not wear: the chip or its wiring has failed */
                break;
            if (++worn == 4) /* 10 ms each and more. The next page goes on from here: the main loop has other work */
                return false;
            continue;
        }
        r->base[b] = r->next;
        r->page = 0;
        return true;
    }
    r->state = LP0_RAW_DEAD;
    return false;
}
static bool store(lp0_raw_t *r) { /* also a page without samples, only for its number */
    lp0_raw_page_t h = {.magic = LP0_RAW_MAGIC,
                        .seq = r->next,
                        .time = r->epoch + r->t0 / 1000 - (r->t0 > r->now ? 4294967u : 0), /* started before the clock began again */
                        .uptime_ms = r->t0,
                        .crc32 = lp0_crc32(0, r->buf + HEAD, r->used),
                        .used = r->used,
                        .flags = (uint16_t)(r->flags | (r->unnumbered ? LP0_RAW_WIPED : 0))};
    lp0_raw_page_pack(&h, r->buf);
    uint16_t c = lp0_crc16(r->buf, HEAD - 2);
    r->buf[HEAD - 2] = (uint8_t)c;
    r->buf[HEAD - 1] = (uint8_t)(c >> 8);
    bool kept = false;
    for (int k = 0; k < 4; k++) {
        if (r->page >= LP0_RAW_PAGES && !open_block(r))
            break;
        uint32_t p = r->block * (uint32_t)LP0_RAW_PAGES + r->page;
        int e = r->f->program(r->f->ctx, p, r->buf, HEAD + r->used);
        if (e >= 0) {
            r->page++;
            r->next++;
            if (r->unnumbered)
                r->cut = h.seq + !r->used; /* a page without samples is not for the phone */
            r->unnumbered = false; /* said once. A second time would hide this page */
            kept = true;
            break;
        }
        /* the same page goes to the next block. This one keeps its good pages until its turn comes again */
        if (e != LP0_NAND_WORN) {
            if (!r->page) { /* erase the same block again: the page may be in it, and two blocks must not begin with one number */
                r->base[r->block] = LP0_RAW_NONE;
                r->block = (uint16_t)((r->block + LP0_RAW_BLOCKS - 1u) % LP0_RAW_BLOCKS);
            }
        } else if (r->page)
            SET(r->worn, r->block);
        else { /* nothing in it to keep */
            r->f->mark(r->f->ctx, r->block);
            retire(r, r->block);
        }
        r->page = LP0_RAW_PAGES;
    }
    if (!kept)
        r->lost++;
    r->used = 0;
    return kept;
}
static void put(lp0_raw_t *r, int k) { /* one run of samples into the page */
    lp0_raw_run_t *q = &r->run[k];
    uint16_t n = (uint16_t)(q->n * WIDE[k]);
    if (!q->n)
        return;
    int32_t dt = (int32_t)(q->t0 - r->t0);
    if (r->used && (HEAD + r->used + 4 + n > LP0_RAW_BYTES || dt > 30000 || dt < -30000))
        store(r);
    if (!r->used) {
        r->t0 = q->t0;
        dt = 0;
    }
    uint8_t *o = r->buf + HEAD + r->used;
    o[0] = (uint8_t)(k + 1);
    o[1] = q->n;
    o[2] = (uint8_t)dt;
    o[3] = (uint8_t)((uint32_t)dt >> 8);
    memcpy(o + 4, q->d, n);
    r->used += 4 + n;
    q->n = 0;
}
static void add(lp0_raw_t *r, int k, uint32_t now, const uint8_t *v) {
    lp0_raw_run_t *q = &r->run[k];
    if (r->state != LP0_RAW_READY && r->state != LP0_RAW_ERASING)
        return;
    /* a run holds evenly spaced samples: a gap starts a new one */
    if (q->n && ((int32_t)(now - q->last) > STEP[k] * 5 / 2 + 40 || (int32_t)(now - q->t0) > FULL[k] * STEP[k] * 2))
        put(r, k);
    if (!q->n)
        q->t0 = now;
    memcpy(q->d + q->n * WIDE[k], v, WIDE[k]);
    q->last = r->now = now;
    if (++q->n == FULL[k])
        put(r, k);
}
void lp0_raw_clock(lp0_raw_t *r, uint32_t unix_s, uint32_t now) {
    r->epoch = unix_s - now / 1000;
    r->now = now;
}
static void le(uint8_t *o, uint32_t v, int n) {
    for (int i = 0; i < n; i++)
        o[i] = (uint8_t)(v >> 8 * i);
}
void lp0_raw_ppg(lp0_raw_t *r, uint32_t now, uint32_t v) {
    uint8_t b[4];
    le(b, v, 4);
    add(r, 0, now, b);
}
void lp0_raw_red_ir(lp0_raw_t *r, uint32_t now, uint32_t red, uint32_t ir) {
    uint8_t b[8];
    le(b, red, 4);
    le(b + 4, ir, 4);
    add(r, 3, now, b);
}
void lp0_raw_acc(lp0_raw_t *r, uint32_t now, float x, float y, float z) {
    float g[3] = {x, y, z};
    uint8_t b[6];
    for (int i = 0; i < 3; i++) {
        float v = g[i] * 4096;
        le(b + 2 * i, (uint32_t)(int32_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v), 2);
    }
    add(r, 1, now, b);
}
void lp0_raw_ecg(lp0_raw_t *r, uint32_t now, const int16_t *uv, int n) {
    for (int i = 0; i < n; i++) {
        uint8_t b[2];
        le(b, (uint16_t)uv[i], 2);
        add(r, 2, now - (uint32_t)(n - 1 - i) * STEP[2], b);
    }
}
void lp0_raw_flush(lp0_raw_t *r) {
    if (r->state != LP0_RAW_READY && r->state != LP0_RAW_ERASING)
        return;
    for (int k = 0; k < 4; k++)
        put(r, k);
    if (r->used)
        store(r);
}
void lp0_raw_clear(lp0_raw_t *r) {
    if (r->state != LP0_RAW_READY && r->state != LP0_RAW_ERASING)
        return;
    memset(r->base, 0xFF, sizeof r->base);
    for (int k = 0; k < 4; k++)
        r->run[k].n = 0;
    r->used = 0;
    r->page = LP0_RAW_PAGES;
    r->todo = 0;
    r->unnumbered = true;
    r->tries = 0;
    r->state = LP0_RAW_ERASING;
}
uint32_t lp0_raw_first(const lp0_raw_t *r) {
    uint32_t f = r->next;
    for (uint32_t b = 0; b < LP0_RAW_BLOCKS; b++)
        if (r->base[b] < f)
            f = r->base[b];
    return f < r->cut ? r->cut : f;
}
uint32_t lp0_raw_after(const lp0_raw_t *r, uint32_t seq) {
    uint32_t to = r->next;
    seq = seq < r->cut ? r->cut : seq;
    for (uint32_t b = 0; b < LP0_RAW_BLOCKS; b++)
        if (r->base[b] < to && r->base[b] + LP0_RAW_PAGES > seq)
            to = r->base[b] > seq ? r->base[b] : seq;
    return to;
}
static int32_t find(const lp0_raw_t *r, uint32_t seq) {
    int32_t at = -1;
    if (seq >= r->next || seq < r->cut)
        return -1;
    for (uint32_t b = 0; b < LP0_RAW_BLOCKS; b++)
        if (r->base[b] <= seq && (at < 0 || r->base[b] > r->base[at]))
            at = (int32_t)b;
    if (at < 0 || seq - r->base[at] >= LP0_RAW_PAGES)
        return -1;
    return at * LP0_RAW_PAGES + (int32_t)(seq - r->base[at]);
}
int lp0_raw_length(lp0_raw_t *r, uint32_t seq) {
    uint32_t s, crc;
    uint16_t used;
    int32_t p = find(r, seq);
    return p < 0 || head(r, (uint32_t)p, &s, &used, &crc) != 1 || s != seq ? -1 : HEAD + used;
}
int lp0_raw_get(lp0_raw_t *r, uint32_t seq, uint16_t off, void *b, size_t n) {
    int32_t p = find(r, seq);
    return p < 0 || r->f->read(r->f->ctx, (uint32_t)p, off, b, n) < 0 ? -1 : 0;
}
