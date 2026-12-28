#include "lp0_core.h"
#include "lp0_raw.h"
#include <math.h>

/* ------------------------------------------------------------------ PPG */
void lp0_ppg_init(lp0_ppg_t *p) {
    memset(p, 0, sizeof(*p));
}
static float at(const lp0_ppg_t *p, int i) {
    return p->win[(p->head + i) % LP0_PPG_WIN];
}
static void ppg_rate(lp0_ppg_t *p) {
    if (p->n < LP0_PPG_WIN) {
        p->conf = 0;
        return;
    }
    float mean = 0;
    for (int i = 0; i < LP0_PPG_WIN; i++)
        mean += at(p, i);
    mean /= LP0_PPG_WIN;
    float r[56];
    float best = 0;
    int bl = 0; /* lags 7..52 = 214..29 bpm */
    for (int l = 6; l <= 53; l++) {
        float s = 0, a = 1e-9f, b = 1e-9f;
        for (int i = 0; i + l < LP0_PPG_WIN; i++) {
            float x = at(p, i) - mean, y = at(p, i + l) - mean;
            s += x * y;
            a += x * x;
            b += y * y;
        }
        r[l] = s / sqrtf(a * b);
    }
    for (int l = 7; l <= 52; l++)
        if (r[l] > r[l - 1] && r[l] >= r[l + 1] && r[l] > best) {
            best = r[l];
            bl = l;
        }
    if (!bl) {
        p->conf = 0;
        return;
    }
    /* The first strong peak is the beat; later ones are whole multiples of it. */
    for (int l = 7; l < bl; l++)
        if (r[l] > r[l - 1] && r[l] >= r[l + 1] && r[l] > 0.85f * best) {
            bl = l;
            break;
        }
    float d = r[bl - 1] - 2 * r[bl] + r[bl + 1],
          off = fabsf(d) > 1e-6f ? 0.5f * (r[bl - 1] - r[bl + 1]) / d : 0;
    /* refine on the furthest clear multiple: k beats measured to the same lag error is k times finer */
    float lag = bl + off;
    for (int k = 2; k <= 6; k++) {
        int c = (int)lroundf(lag * k);
        if (c + 2 > 53)
            break;
        int m = c;
        for (int q = c - 1; q <= c + 1; q++)
            if (r[q] > r[m])
                m = q;
        if (r[m] < 0.6f * r[bl] || r[m] < r[m - 1] || r[m] < r[m + 1])
            break;
        d = r[m - 1] - 2 * r[m] + r[m + 1];
        off = fabsf(d) > 1e-6f ? 0.5f * (r[m - 1] - r[m + 1]) / d : 0;
        lag = (m + off) / k;
    }
    float hr = 60.0f * LP0_PPG_HZ / lag;
    p->conf = r[bl] < 0 ? 0 : r[bl] > 1 ? 1 : r[bl];
    if (p->conf > 0.45f)
        p->hr = p->hr > 0 && fabsf(hr - p->hr) < 25 ? p->hr + 0.5f * (hr - p->hr) : hr;
    if (p->ibi_n >= 5) {
        float s = 0;
        int c = 0;
        for (int i = 1; i < p->ibi_n; i++) {
            float q = p->ibi[i] - p->ibi[i - 1];
            if (fabsf(q) < 250) {
                s += q * q;
                c++;
            }
        }
        if (c >= 4)
            p->rmssd = sqrtf(s / c);
    }
}
bool lp0_ppg_push(lp0_ppg_t *p, float raw) {
    if (!p->primed) {
        p->dc = raw;
        p->primed = true;
    }
    p->dc += 0.06f * (raw - p->dc);
    float x = -(raw - p->dc); /* more blood = less light */
    p->lp1 += 0.62f * (x - p->lp1);
    p->lp2 += 0.62f * (p->lp1 - p->lp2);
    x = p->lp2;
    p->win[(p->head + p->n) % LP0_PPG_WIN] = x;
    if (p->n < LP0_PPG_WIN)
        p->n++;
    else
        p->head = (p->head + 1) % LP0_PPG_WIN;
    p->sample++;
    if (p->prev > p->prev2 && p->prev >= x && p->prev > 0.5f * p->thr &&
        p->sample - p->last_beat > LP0_PPG_HZ * 0.30f) {
        float d = p->prev2 - 2 * p->prev + x, off = fabsf(d) > 1e-9f ? 0.5f * (p->prev2 - x) / d : 0,
              t = (p->sample - 2 + off) * 1000.0f / LP0_PPG_HZ;
        float ibi = t - p->last_t;
        if (p->last_t > 0 && ibi > 280 && ibi < 2000) {
            if (p->ibi_n == 16) {
                memmove(p->ibi, p->ibi + 1, 15 * sizeof(float));
                p->ibi_n--;
            }
            p->ibi[p->ibi_n++] = ibi;
        } else
            p->ibi_n = 0;
        p->thr = p->thr > 0 ? 0.75f * p->thr + 0.25f * p->prev : p->prev;
        p->last_beat = p->sample;
        p->last_t = t;
    }
    if (p->sample - p->last_beat > LP0_PPG_HZ * 2)
        p->thr *= 0.9f;
    p->prev2 = p->prev;
    p->prev = x;
    if (p->sample % LP0_PPG_HZ)
        return false;
    ppg_rate(p);
    return true;
}
/* --------------------------------------------------------------- motion */
void lp0_motion_push(lp0_motion_t *m, float ax, float ay, float az) {
    float a = sqrtf(ax * ax + ay * ay + az * az);
    if (m->t++ == 0)
        m->avg = a;
    m->avg += 0.04f * (a - m->avg);
    m->g += 0.45f * (a - m->avg - m->g);
    m->activity += 0.04f * (fabsf(a - m->avg) - m->activity);
    if (!m->high && m->g > 0.09f && m->t - m->last > 6) {
        m->high = true;
        if (m->t - m->last < 50 || m->steps == 0)
            m->steps++;
        m->last = m->t;
    }
    if (m->g < 0.02f)
        m->high = false;
}
void lp0_minute_push(lp0_minute_t *m, uint16_t hr_x10) {
    m->sum += hr_x10;
    m->n += hr_x10 > 0;
}
uint16_t lp0_minute_take(lp0_minute_t *m) {
    uint16_t hr = m->n >= LP0_MINUTE_CLEAR ? (uint16_t)((m->sum + m->n / 2) / m->n) : 0;
    m->sum = m->n = 0;
    return hr;
}
/* ------------------------------------------------------------------ ECG */
bool lp0_ecg_push(lp0_ecg_t *e, float v) {
    if (e->t == 0)
        e->hp = v;
    e->hp += 0.02f * (v - e->hp);
    float x = v - e->hp, dv = (2 * x + e->d[0] - e->d[2] - 2 * e->d[3]) / 8; /* slope */
    e->d[3] = e->d[2];
    e->d[2] = e->d[1];
    e->d[1] = e->d[0];
    e->d[0] = x;
    e->xr[e->t % 64] = x;
    float s = dv * dv; /* energy over 150 ms */
    e->sum += s - e->ma[e->mi];
    e->ma[e->mi] = s;
    e->mi = (e->mi + 1) % 38;
    float y = e->sum > 0 ? e->sum / 38 : 0;
    e->t++;
    bool beat = false;
    if (e->t < LP0_ECG_HZ * 2) { /* learn the levels first */
        if (y > e->spk)
            e->spk = y;
        e->npk = 0.1f * e->spk;
    } else if (e->pp1 > e->pp2 && e->pp1 >= y) {
        float thr = e->npk + 0.3f * (e->spk - e->npk);
        if (e->pp1 > thr) {
            /* the energy hump is flat on top, so time the beat on the R peak itself */
            uint32_t r = e->t - 1;
            for (uint32_t k = 1; k < 60 && k < e->t; k++)
                if (e->xr[(e->t - k) % 64] > e->xr[r % 64])
                    r = e->t - k;
            if (r - e->last > LP0_ECG_HZ * 0.25f) {
                if (e->last) {
                    float q[8];
                    e->rr[e->rn++ % 8] = (float)(r - e->last);
                    int c = e->rn < 8 ? e->rn : 8;
                    memcpy(q, e->rr, c * sizeof(float));
                    for (int i = 1; i < c; i++)
                        for (int j = i; j && q[j] < q[j - 1]; j--) {
                            float z = q[j];
                            q[j] = q[j - 1];
                            q[j - 1] = z;
                        }
                    e->hr = 60.0f * LP0_ECG_HZ / (c % 2 ? q[c / 2] : 0.5f * (q[c / 2] + q[c / 2 - 1]));
                }
                e->last = r;
                e->beats++;
                e->spk += 0.125f * (e->pp1 - e->spk);
                beat = true;
            }
        } else
            e->npk += 0.125f * (e->pp1 - e->npk);
    }
    e->pp2 = e->pp1;
    e->pp1 = y;
    return beat;
}
/* ------------------------------------------------------------------ log */
static uint32_t addr(const lp0_log_t *l, uint32_t i) {
    uint32_t s = i % l->slots;
    return s / l->per * l->f->sector + s % l->per * LP0_REC;
}
static uint32_t le32(const uint8_t *b) {
    return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}
/* 0 good, -1 blank, -2 damaged, -3 cannot be read, tried three times. Never take -3 for blank: blank places get erased.
 * Rubbish has a right checksum once in 65,536 places, so the number must belong to the place as well */
static int raw_get(lp0_log_t *l, uint32_t slot, uint8_t *b) {
    int tries = 3;
    while (l->f->read(addr(l, slot), b, LP0_REC))
        if (!--tries)
            return -3;
    for (int i = 0; i < LP0_REC; i++)
        if (b[i] != 0xFF)
            return lp0_crc16(b, 18) == (b[18] | b[19] << 8) && le32(b) % l->slots == slot % l->slots ? 0 : -2;
    return -1;
}
/* Erased by the phone: this in place of a minute says that everything before it is gone, also when the power fails before
 * the old sectors are erased. No real minute has these flags. It carries the numbers over a restart too */
static void mark_pack(uint8_t b[LP0_REC], uint32_t i) {
    memset(b, 0xFF, 18);
    for (int k = 0; k < 4; k++)
        b[k] = (uint8_t)(i >> 8 * k), b[4 + k] = 0;
}
static bool is_mark(const uint8_t *b) {
    uint8_t m[LP0_REC];
    mark_pack(m, le32(b));
    return !memcmp(b, m, 18);
}
static int find_end(lp0_log_t *l, const lp0_flash_t *f) {
    l->f = f;
    l->per = f->sector / LP0_REC;
    l->slots = f->size / f->sector * l->per;
    l->next = l->first = l->wipe = 0;
    l->marking = false;
    uint8_t b[LP0_REC];
    bool any = false, marked = false;
    uint32_t mark = 0;
    uint32_t hi = 0;
    for (uint32_t s = 0; s < l->slots; s += l->per)
        for (uint32_t k = 0; k < l->per; k++) {
            int e = raw_get(l, s + k, b);
            if (e == -3) /* what cannot be read may be the newest minutes */
                return -1;
            if (e == 0) {
                uint32_t i = le32(b);
                if (is_mark(b) && (!marked || i > mark))
                    marked = true, mark = i;
                if (!any || i > hi)
                    hi = i;
                any = true;
                break;
            }
            if (k > 3 && e == -1) /* blank. Damaged ones do not count: good records may follow */
                break;
        }
    if (!any)
        return 0;
    uint32_t i = hi;
    for (uint32_t k = 0; k < l->per; k++) {
        int e = raw_get(l, hi / l->per * l->per + k, b);
        if (e == -3)
            return -1;
        if (e == 0 && le32(b) > i)
            i = le32(b);
    }
    l->next = i + 1;
    while (l->next % l->per) { /* step over a slot that a power cut left half written */
        int e = raw_get(l, l->next, b);
        if (e == -3)
            return -1;
        if (e == -1)
            break;
        l->next++;
    }
    uint32_t keep = l->slots - l->per, cur = (l->next - 1) / l->per * l->per; /* start of the sector in use */
    l->first = cur > keep ? cur - keep : 0;
    for (; l->first < cur; l->first += l->per) { /* erased sectors: a phone that starts from the first one would wait in vain */
        int e = -1;
        for (uint32_t k = 0; k < 5 && e == -1; k++)
            e = raw_get(l, l->first + k, b);
        if (e == -3)
            return -1;
        if (e != -1)
            break;
    }
    if (marked) { /* and finish the erasing */
        if (l->first <= mark)
            l->first = mark + 1;
        l->wipe0 = mark / l->per;
        l->wipe = f->size / f->sector - 1;
    }
    return 0;
}
int lp0_log_open(lp0_log_t *l, const lp0_flash_t *f) {
    int e = find_end(l, f);
    if (e)
        l->f = NULL; /* so that nothing can be written */
    return e;
}
static int put(lp0_log_t *l, uint8_t b[LP0_REC], bool mark) {
    uint8_t is[LP0_REC];
    while (l->next % l->per == 0) {
        /* Look before erasing. Newer minutes than the end we know mean that the search at the start went wrong: go on behind them */
        uint32_t end = l->next;
        for (uint32_t k = 0; k < l->per && !mark; k++) {
            int e = raw_get(l, l->next + k, is);
            if (e == -3)
                return -1;
            if (e == 0 && le32(is) >= end)
                end = le32(is) + 1;
        }
        if (end != l->next) {
            l->next = end;
            continue;
        }
        if (l->f->erase(addr(l, l->next)))
            return -1;
        uint32_t keep = l->slots - l->per;
        if (l->next > keep && l->next - keep > l->first) /* after an erase, first stays where it is */
            l->first = l->next - keep;
        break;
    }
    for (int k = 0; k < 4; k++)
        b[k] = (uint8_t)(l->next >> 8 * k);
    uint16_t c = lp0_crc16(b, 18);
    b[18] = (uint8_t)c;
    b[19] = (uint8_t)(c >> 8);
    l->f->write(addr(l, l->next), b, LP0_REC);
    int e = raw_get(l, l->next, is); /* this flash does not say when a write fails, so look */
    if (e == -1 || e == -3)
        return -1; /* nothing there: the same place next time. A row of blank places would hide what follows */
    l->next++;
    return e;
}
static int put_mark(lp0_log_t *l) {
    uint8_t b[LP0_REC];
    mark_pack(b, l->next);
    if (put(l, b, true))
        return l->next = l->wipe0 * l->per, -1; /* damaged: once more, in the sector erased again */
    l->first = l->next;
    l->marking = false;
    return 0;
}
int lp0_log_add(lp0_log_t *l, lp0_log_record_t *r) {
    if (!l->f || (l->marking && put_mark(l)))
        return -1;
    uint8_t b[LP0_REC];
    lp0_log_record_pack(r, b);
    int e = put(l, b, false);
    r->index = le32(b);
    return e;
}
int lp0_log_get(lp0_log_t *l, uint32_t i, lp0_log_record_t *r) {
    uint8_t b[LP0_REC];
    if (!l->f || i < l->first || i >= l->next || raw_get(l, i, b) || le32(b) != i || is_mark(b))
        return -1;
    r->index = i;
    r->time = le32(b + 4);
    r->hr_x10 = b[8] | b[9] << 8;
    r->rmssd_ms = b[10] | b[11] << 8;
    r->temp_c100 = (int16_t)(b[12] | b[13] << 8);
    r->steps = b[14] | b[15] << 8;
    r->confidence = b[16];
    r->flags = b[17];
    return 0;
}
int lp0_log_clear(lp0_log_t *l) { /* no writing here: the charger may want its quiet seconds */
    if (!l->f)
        return -1;
    l->wipe0 = (l->next + l->per - 1) / l->per; /* numbers go on, so a phone that asks "since 1440" misses nothing */
    l->next = l->first = l->wipe0 * l->per;
    l->wipe = l->f->size / l->f->sector - 1;
    l->marking = true;
    return 0;
}
/* 2,048 sectors at 45 ms (W25Q64JW, tSE) take minutes, and the watchdog allows 4 s: so one sector a call,
 * oldest-to-be-reused last. Blank sectors are skipped. First of all the mark: if the power fails half way, the old
 * minutes that are left stay hidden, and lp0_log_open goes on erasing. */
void lp0_log_tick(lp0_log_t *l) {
    uint8_t b[64];
    if (!l->f || !l->wipe)
        return;
    if (l->marking) {
        put_mark(l);
        return;
    }
    if (l->wipe <= l->next / l->per - l->wipe0) { /* the new log has got here and erased it itself */
        l->wipe = 0;
        return;
    }
    uint32_t s = (l->wipe0 + l->wipe) % (l->f->size / l->f->sector);
    for (uint32_t k = 0; k < 5; k++) { /* never a minute that is newer than the mark, whatever went wrong before */
        int e = raw_get(l, s * l->per + k, b);
        if (e == -3)
            return;
        if (e == 0 && le32(b) >= l->wipe0 * l->per) {
            l->wipe--;
            return;
        }
    }
    bool blank = true;
    for (uint32_t i = 0; i < l->f->sector && blank; i += sizeof b) {
        blank = !l->f->read(s * l->f->sector + i, b, sizeof b);
        for (size_t k = 0; k < sizeof b; k++)
            blank &= b[k] == 0xFF;
    }
    if (!blank && l->f->erase(s * l->f->sector))
        return; /* the same one next time */
    l->wipe--;
}
/* --------------------------------------------------------------- on a wrist? */
bool lp0_worn_tick(lp0_worn_t *w, uint32_t now, const float g[3], bool pulse, bool keep) {
    if (!w->started) {
        *w = (lp0_worn_t){.started = true, .slow = {g[0], g[1], g[2]}, .since = now, .moved = now, .patience = LP0_DARK_AFTER_MS};
    }
    bool moved = false;
    for (int a = 0; a < 3; a++) {
        float d = g[a] - w->slow[a];
        w->slow[a] += 0.02f * d;
        moved |= fabsf(d) > LP0_MOVED_G;
    }
    if (moved)
        w->moved = now;
    w->sure += 0.004f * (pulse - w->sure);
    if (w->dark) {
        if (keep || moved || now - w->since >= LP0_REST_MS) {
            w->dark = false;
            w->since = now;
            w->patience = LP0_LOOK_MS;
        }
    } else if (keep || w->sure > LP0_SURE) {
        w->since = now;
        w->patience = LP0_DARK_AFTER_MS;
    } else if (w->sure < LP0_UNSURE && now - w->since >= w->patience && now - w->moved >= LP0_STILL_MS) {
        w->dark = true;
        w->since = now;
    }
    return !w->dark;
}
/* --------------------------------------------------------------- safety */
bool lp0_safety_ecg_allowed(const lp0_safety_t *s) {
    return !s->charging && !s->fault;
}
bool lp0_safety_tick(lp0_safety_t *s, uint32_t now, bool charging) {
    bool off = false;
    s->charging = charging;
    if (s->ecg_on && (charging || (int32_t)(now - s->ecg_until) >= 0)) {
        s->ecg_on = false;
        off = true;
    }
    /* the front end must keep delivering frames while its LEDs are powered */
    if (s->led_on && now - s->last_frame > LP0_LED_STUCK_MS && now - s->led_since > LP0_LED_STUCK_MS) {
        s->led_on = false;
        s->fault = true;
        off = true;
    }
    return off;
}
/* ------------------------------------------------------------- protocol */
uint16_t lp0_crc16(const uint8_t *d, size_t n) {
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= (uint16_t)(*d++ << 8);
        for (int i = 0; i < 8; i++)
            c = c & 0x8000 ? (uint16_t)(c << 1 ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}
size_t lp0_frame(uint8_t *o, uint8_t t, uint8_t s, const uint8_t *p, uint8_t n) {
    o[0] = t;
    o[1] = s;
    o[2] = n;
    if (n)
        memcpy(o + 3, p, n);
    uint16_t c = lp0_crc16(o, 3u + n);
    o[3 + n] = (uint8_t)c;
    o[4 + n] = (uint8_t)(c >> 8);
    return 5u + n;
}
void lp0_event(lp0_dev_t *d, uint8_t t, const uint8_t *p, uint8_t n) {
    uint8_t b[LP0_MAX_PAYLOAD + 5];
    if (n > LP0_MAX_PAYLOAD)
        return;
    d->send(d, b, lp0_frame(b, t, d->seq++, p, n));
}
static void reply(lp0_dev_t *d, uint8_t cmd, uint8_t seq, uint8_t st, const uint8_t *p, uint8_t n) {
    uint8_t q[64], b[72];
    q[0] = st;
    if (n)
        memcpy(q + 1, p, n);
    d->send(d, b, lp0_frame(b, cmd | LP0_REPLY, seq, q, n + 1));
}
static void alarm_off(lp0_dev_t *d) {
    uint8_t e = 2;
    d->alarm_on = false;
    lp0_event(d, LP0_EVT_ALARM_STATE, &e, 1);
}
static void alarm_start(lp0_dev_t *d, uint8_t effect) {
    uint8_t e = 1;
    d->alarm_on = true;
    d->alarm_ring = effect;
    d->alarm_t0 = d->now_ms;
    d->alarm_buzz = d->now_ms - LP0_ALARM_BUZZ_MS;
    lp0_event(d, LP0_EVT_ALARM_STATE, &e, 1);
}
#define DAY_S 86400u
static uint32_t local_s(const lp0_dev_t *d, uint32_t unix_s) {
    return unix_s + (uint32_t)(d->tz_min * 60);
}
/* does this entry ring on the day of this local time? 1 Jan 1970 was a Thursday, and Monday is bit 0 */
static bool rings_on(const lp0_alarm_entry_t *a, uint32_t local) {
    return !a->days || a->days >> (local / DAY_S + 3) % 7 & 1;
}
/* Rings what fell due since the last look. After every change of unix_s, before the zone or the list may change: so no change can swallow one. */
static void alarms_due(lp0_dev_t *d) {
    uint32_t now = d->unix_s, here = local_s(d, now), newest = 0;
    if (now < LP0_CLOCK_SET) {
        d->alarms_from = 0;
        return;
    }
    if (d->alarms_rang > now + LP0_ALARM_LATE_S) /* the clock was far ahead: that ring says nothing about today */
        d->alarms_rang = 0;
    if (!d->alarms_from || d->alarms_from > now)
        d->alarms_from = now;
    if (d->alarms_from == now)
        return;
    int n = 0;
    for (int i = 0; i < d->alarms_n; i++) {
        lp0_alarm_entry_t a = d->alarms[i];
        uint32_t ago = (here - a.minute * 60u) % DAY_S, at = now - ago; /* when the clock last showed that minute */
        if (ago <= LP0_ALARM_LATE_S && at > d->alarms_from && at > d->alarms_rang && rings_on(&a, here - ago)) {
            if (!newest)
                alarm_start(d, a.effect);
            if (at > newest)
                newest = at;
            if (!a.days)
                continue; /* once, and it leaves the list */
        }
        d->alarms[n++] = a;
    }
    d->alarms_n = (uint8_t)n;
    d->alarms_from = now;
    if (newest)
        d->alarms_rang = newest;
}
uint32_t lp0_alarms_next(const lp0_dev_t *d) {
    uint32_t from = d->unix_s, best = 0;
    if (from < LP0_CLOCK_SET)
        return 0;
    if (d->alarms_rang > from && d->alarms_rang - from <= LP0_ALARM_LATE_S) /* the clock was put back a little */
        from = d->alarms_rang;
    uint32_t here = local_s(d, from), midnight = here - here % DAY_S;
    for (int i = 0; i < d->alarms_n; i++)
        for (uint32_t k = 0; k <= 7; k++) {
            uint32_t t = midnight + k * DAY_S + d->alarms[i].minute * 60u;
            if (t <= here || !rings_on(&d->alarms[i], t))
                continue;
            if (!best || t < best)
                best = t;
            break;
        }
    return best ? best - (uint32_t)(d->tz_min * 60) : 0;
}
void lp0_receive(lp0_dev_t *d, const uint8_t *f, size_t n) {
    if (n < 5 || f[2] != n - 5 || lp0_crc16(f, n - 2) != (f[n - 2] | f[n - 1] << 8)) {
        reply(d, n ? f[0] & 0x7F : 0, n > 1 ? f[1] : 0, LP0_ST_BAD_FRAME, 0, 0);
        return;
    }
    const uint8_t *p = f + 3;
    uint8_t c = f[0], s = f[1], l = f[2], st = LP0_ST_OK, o[40], on = 0;
#define NEED(k)                                                                                              \
    if (l != (k)) {                                                                                          \
        st = LP0_ST_BAD_ARGUMENT;                                                                            \
        break;                                                                                               \
    }
    switch (c) {
    case LP0_CMD_GET_INFO:
        NEED(0) d->info.protocol = LP0_PROTOCOL;
        d->info.log_count = d->log ? d->log->next - d->log->first : 0;
        d->info.time = d->unix_s;
        lp0_info_pack(&d->info, o);
        on = LP0_INFO_SIZE;
        break;
    case LP0_CMD_SET_TIME:
        NEED(6) d->set_time(d, le32(p), (int16_t)(p[4] | p[5] << 8));
        d->unix_s = le32(p); /* now, not at the next tick: an ALARM can come right behind it */
        alarms_due(d); /* still in the old zone: a small step of the clock may pass an alarm */
        d->tz_min = (int16_t)(p[4] | p[5] << 8);
        break;
    case LP0_CMD_STREAM:
        NEED(1) if (p[0] & ~7) {
            st = LP0_ST_BAD_ARGUMENT;
            break;
        }
        d->stream = p[0];
        break;
    case LP0_CMD_ECG_START:
        NEED(1) if (p[0] < 5 || p[0] > 60) {
            st = LP0_ST_BAD_ARGUMENT;
            break;
        }
        if (!lp0_safety_ecg_allowed(d->safety)) {
            st = d->safety->charging ? LP0_ST_REFUSED_CHARGING : LP0_ST_NO_SENSOR; /* or the sensor failed */
            break;
        }
        if (d->safety->ecg_phase || d->spo2_on) {
            st = LP0_ST_BUSY;
            break;
        }
        {
            /* the frame must read as untouched first. If it already touches the wrist that wears the band,
             * a recording would look real and mean nothing */
            int skin = d->contact(d);
            if (skin) {
                st = skin > 0 ? LP0_ST_FRAME_ON_SKIN : LP0_ST_NO_SENSOR;
                break;
            }
        }
        if (d->ecg(d, true)) {
            st = LP0_ST_NO_SENSOR;
            break;
        }
        d->safety->ecg_on = true;
        d->safety->ecg_phase = 1;
        d->safety->ecg_len = p[0] * 1000u;
        d->safety->ecg_until = d->now_ms + LP0_ECG_WAIT_MS;
        break;
    case LP0_CMD_ECG_STOP:
        NEED(0) if (!d->safety->ecg_phase) { /* nothing runs: starting the sensor again would spoil its rest or a blood oxygen reading */
            break;
        }
        d->safety->ecg_on = false;
        d->safety->ecg_phase = 0;
        d->ecg(d, false);
        break;
    case LP0_CMD_SPO2_START:
        NEED(0) if (!lp0_safety_ecg_allowed(d->safety)) { /* on the charger the GreenPAK has cut the light */
            st = d->safety->charging ? LP0_ST_REFUSED_CHARGING : LP0_ST_NO_SENSOR; /* or the sensor failed */
            break;
        }
        if (d->safety->ecg_phase || d->spo2_on) {
            st = LP0_ST_BUSY;
            break;
        }
        if (!d->spo2 || d->spo2(d, true)) {
            st = LP0_ST_NO_SENSOR;
            break;
        }
        d->spo2_on = true;
        break;
    case LP0_CMD_SPO2_STOP:
        NEED(0) if (d->spo2_on) {
            d->spo2_on = false;
            d->spo2(d, false);
        }
        break;
    case LP0_CMD_HAPTIC:
        NEED(1) if (p[0] < 1 || p[0] > 123) {
            st = LP0_ST_BAD_ARGUMENT;
            break;
        }
        d->buzz_ms = d->now_ms;
        if (d->haptic(d, p[0]))
            st = LP0_ST_NO_SENSOR;
        break;
    case LP0_CMD_LIGHT:
        NEED(6) if (d->light(d, p, p[4] | p[5] << 8)) st = LP0_ST_NO_SENSOR;
        break;
    case LP0_CMD_SHOW_BATTERY:
        NEED(0) if (d->battery(d)) st = LP0_ST_NO_SENSOR;
        break;
    case LP0_CMD_ALARM: { /* u32 clock time, u8 buzz effect. Time 0 = no alarm, and stops one that rings */
        NEED(5) uint32_t at = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        if (at && (p[4] < 1 || p[4] > 123 || at <= d->unix_s || at - d->unix_s > LP0_ALARM_AHEAD_S)) {
            st = LP0_ST_BAD_ARGUMENT;
            break;
        }
        if (d->alarm_on)
            alarm_off(d);
        d->alarm_at = at;
        d->alarm_effect = p[4];
        break;
    }
    case LP0_CMD_ALARMS: {
        if (l) { /* checked as a whole first: a wrong list changes nothing */
            if (p[0] > LP0_ALARMS || l != 1 + p[0] * LP0_ALARM_ENTRY_SIZE) {
                st = LP0_ST_BAD_ARGUMENT;
                break;
            }
            lp0_alarm_entry_t a[LP0_ALARMS] = {0};
            for (int i = 0; i < p[0]; i++) {
                const uint8_t *q = p + 1 + i * LP0_ALARM_ENTRY_SIZE;
                a[i] = (lp0_alarm_entry_t){.minute = (uint16_t)(q[0] | q[1] << 8), .days = q[2], .effect = q[3]};
                if (a[i].minute >= 1440 || a[i].days > 127 || a[i].effect < 1 || a[i].effect > 123)
                    st = LP0_ST_BAD_ARGUMENT;
            }
            if (st)
                break;
            memcpy(d->alarms, a, sizeof a);
            d->alarms_n = p[0];
        }
        lp0_alarms_info_t i = {.next = lp0_alarms_next(d), .rings = d->alarm_on, .count = d->alarms_n};
        lp0_alarms_info_pack(&i, o);
        on = LP0_ALARMS_INFO_SIZE;
        for (int k = 0; k < d->alarms_n; k++, on += LP0_ALARM_ENTRY_SIZE)
            lp0_alarm_entry_pack(&d->alarms[k], o + on);
        break;
    }
    case LP0_CMD_RESTART:
        NEED(0) if (!d->restart) {
            st = LP0_ST_UNKNOWN;
            break;
        }
        if (d->safety->ecg_phase || d->spo2_on || d->restart(d))
            st = LP0_ST_BUSY;
        break;
    case LP0_CMD_LOG_INFO:
        NEED(0) if (!d->log) {
            st = LP0_ST_NO_SENSOR;
            break;
        }
        for (int i = 0; i < 4; i++) {
            o[i] = (uint8_t)(d->log->first >> 8 * i);
            o[4 + i] = (uint8_t)(d->log->next >> 8 * i);
        }
        on = 8;
        break;
    case LP0_CMD_LOG_READ:
        NEED(8) if (!d->log) {
            st = LP0_ST_NO_SENSOR;
            break;
        }
        if (d->log_left) {
            st = LP0_ST_BUSY;
            break;
        }
        {
            uint32_t a = le32(p), k = le32(p + 4);
            if (a < d->log->first)
                a = d->log->first;
            if (a > d->log->next)
                a = d->log->next;
            if (k > d->log->next - a)
                k = d->log->next - a;
            d->log_pos = a;
            d->log_left = k + 1;
        }
        break;
    case LP0_CMD_LOG_ERASE:
        NEED(4) if (!d->log) {
            st = LP0_ST_NO_SENSOR;
            break;
        }
        if (le32(p) != 0x45524153) {
            st = LP0_ST_BAD_ARGUMENT;
            break;
        }
        if (lp0_log_clear(d->log))
            st = LP0_ST_NO_SENSOR;
        break;
    case LP0_CMD_RAW_INFO:
        NEED(0) if (!d->raw) {
            st = LP0_ST_NO_SENSOR;
            break;
        }
        {
            lp0_raw_info_t i = {.first = lp0_raw_first(d->raw),
                                .next = d->raw->next,
                                .lost = d->raw->lost,
                                .bad_blocks = d->raw->bad,
                                .state = d->raw->state};
            lp0_raw_info_pack(&i, o);
            on = LP0_RAW_INFO_SIZE;
        }
        break;
    case LP0_CMD_RAW_READ:
        NEED(8) if (!d->raw || d->raw->state == LP0_RAW_DEAD) {
            st = LP0_ST_NO_SENSOR;
            break;
        }
        if (d->raw_left || d->raw->state == LP0_RAW_SCANNING) {
            st = LP0_ST_BUSY;
            break;
        }
        {
            uint32_t a = le32(p), k = le32(p + 4), lo = lp0_raw_first(d->raw), hi = d->raw->next;
            a = a < lo ? lo : a > hi ? hi : a;
            d->raw_pos = a;
            d->raw_left = (k > hi - a ? hi - a : k) + 1;
            d->raw_len = d->raw_off = 0;
        }
        break;
    case LP0_CMD_RAW_ERASE:
        NEED(4) if (!d->raw || d->raw->state == LP0_RAW_DEAD) {
            st = LP0_ST_NO_SENSOR;
            break;
        }
        if (le32(p) != 0x45524153) {
            st = LP0_ST_BAD_ARGUMENT;
            break;
        }
        if (d->raw->state == LP0_RAW_SCANNING) {
            st = LP0_ST_BUSY;
            break;
        }
        lp0_raw_clear(d->raw);
        break;
    default:
        st = LP0_ST_UNKNOWN;
    }
    reply(d, c, s, st, o, st == LP0_ST_OK ? on : 0);
}
bool lp0_ecg_tick(lp0_dev_t *d) {
    lp0_safety_t *s = d->safety;
    if (!s->ecg_phase)
        return false;
    uint8_t why = 0;
    if (!s->ecg_on) /* the safety tick or the charger ended it */
        why = s->charging ? LP0_ECG_CHARGER : s->ecg_phase == 1 ? LP0_ECG_NO_FINGER : LP0_ECG_FINISHED;
    else if (d->contact(d) == 1) {
        s->lift_at = d->now_ms;
        if (s->ecg_phase == 1) {
            uint8_t go = LP0_ECG_RECORDING;
            s->ecg_phase = 2;
            s->ecg_until = d->now_ms + s->ecg_len;
            lp0_event(d, LP0_EVT_ECG_STATE, &go, 1);
        }
    } else if (s->ecg_phase == 2 && d->now_ms - s->lift_at > LP0_ECG_LIFT_MS)
        why = LP0_ECG_FINGER_LIFTED;
    if (why) {
        s->ecg_on = false;
        s->ecg_phase = 0;
        d->ecg(d, false);
        lp0_event(d, LP0_EVT_ECG_STATE, &why, 1);
        return false;
    }
    return s->ecg_phase == 2;
}
int lp0_ecg_place(lp0_dev_t *d, lp0_ecg_place_t *p, uint32_t now, int more) {
    if (more <= 0)
        return 0;
    if (!p->run) {
        *p = (lp0_ecg_place_t){.run = true, .t0 = now - (uint32_t)more * 1000 / LP0_ECG_HZ};
    } else if (p->gap) {
        uint32_t here = (uint32_t)((uint64_t)(now - p->t0) * LP0_ECG_HZ / 1000), sent = p->n / 32 * 32;
        here = here > sent + (uint32_t)more ? here - (uint32_t)more : sent; /* place of the first new sample */
        uint32_t blocks = (here - sent + 31) / 32;
        d->seq += (uint8_t)blocks;
        p->n = sent + blocks * 32;
        p->skip = (int)(p->n - here);
        p->gap = false;
    }
    int drop = p->skip < more ? p->skip : more;
    p->skip -= drop;
    p->n += (uint32_t)(more - drop);
    return drop;
}
/* ----------------------------------------------------------- alarm, charging watch */
void lp0_alarm_tick(lp0_dev_t *d) {
    if (d->alarm_at && d->unix_s >= d->alarm_at) {
        bool late = d->unix_s - d->alarm_at > LP0_ALARM_LATE_S;
        d->alarm_at = 0;
        if (!late)
            alarm_start(d, d->alarm_effect);
    }
    alarms_due(d);
    if (!d->alarm_on)
        return;
    if (d->now_ms - d->alarm_t0 >= LP0_ALARM_LEN_MS) {
        alarm_off(d);
    } else if ((int32_t)(d->now_ms - d->alarm_buzz) >= LP0_ALARM_BUZZ_MS) {
        d->alarm_buzz = d->buzz_ms = d->now_ms;
        d->haptic(d, d->alarm_ring);
    }
}
bool lp0_double_tap(lp0_dev_t *d) {
    bool own_buzz = d->now_ms - d->buzz_ms < LP0_TAP_QUIET_MS;
    if (!d->alarm_on)
        return !own_buzz;
    if (own_buzz) /* a little longer than the usual pause: else somebody who taps every 2 s would meet a new buzz each time */
        d->alarm_buzz = d->now_ms + LP0_ALARM_HOLD_MS;
    else
        alarm_off(d);
    return false;
}
bool lp0_charge_stuck(lp0_charge_t *c, uint32_t now, bool charging, uint8_t pct) {
    if (!charging || !c->was || pct > c->pct || pct >= 95) { /* just put on, it gained, or it is full: the clock starts again */
        c->was = charging;
        c->pct = pct;
        c->t0 = now;
        return false;
    }
    if (now - c->t0 < LP0_CHARGE_WAIT_MS)
        return false;
    c->t0 = now - LP0_CHARGE_WAIT_MS; /* stays true across the 49-day clock wrap */
    return true;
}

/* ----------------------------------------------------------- four lights */
void lp0_bar(uint8_t mode, uint8_t pct, uint32_t ms, uint8_t o[4]) {
    memset(o, 0, 4);
    if (pct > 100)
        pct = 100;
    switch (mode) {
    case LP0_BAR_BATTERY: /* each light is a quarter; a started quarter counts */
        for (int i = 0; i < 4; i++)
            o[i] = pct > 25 * i || i == 0 ? 100 : 0;
        break;
    case LP0_BAR_CHARGING: { /* full quarters steady, the one being filled breathes over 2 s */
        uint32_t t = ms % 2000, up = t < 1000 ? t / 10 : (2000 - t) / 10;
        for (int i = 0; i < 4; i++)
            o[i] = pct >= 25 * (i + 1) ? 60 : pct >= 25 * i ? (uint8_t)(up * 6 / 10) : 0;
        break;
    }
    case LP0_BAR_LOW: /* one short blink */
        o[0] = ms < 150 ? 100 : 0;
        break;
    case LP0_BAR_PAIR: /* one light runs down the bar */
        o[3 - ms / 240 % 4] = 100;
        break;
    case LP0_BAR_READY:
        memset(o, 100, 4);
        break;
    case LP0_BAR_ECG:
        memset(o, 30, 4);
        break;
    }
}
static bool room(lp0_dev_t *d) {
    return !d->room || d->room(d);
}
bool lp0_log_pump(lp0_dev_t *d, int budget) {
    int look = 100; /* missing ones cost a read, not a frame: long gaps must not take longer than the phone waits */
    while (d->log_left && budget && look-- && room(d)) {
        if (d->frame_max && d->frame_max < LP0_LOG_RECORD_SIZE + 5) /* the link takes no whole record yet. Sent, they would be lost */
            break;
        if (d->log_left == 1) {
            uint8_t e[4];
            for (int i = 0; i < 4; i++)
                e[i] = (uint8_t)(d->log_pos >> 8 * i);
            d->log_left = 0;
            lp0_event(d, LP0_EVT_LOG_END, e, 4);
            break;
        }
        lp0_log_record_t r;
        if (lp0_log_get(d->log, d->log_pos, &r) == 0) {
            uint8_t b[LP0_LOG_RECORD_SIZE];
            lp0_log_record_pack(&r, b);
            lp0_event(d, LP0_EVT_LOG_RECORD, b, sizeof b);
            budget--;
        }
        d->log_pos++;
        d->log_left--;
    }
    return d->log_left != 0;
}
bool lp0_raw_pump(lp0_dev_t *d, int budget) {
    uint8_t b[LP0_MAX_PAYLOAD];
    while (d->raw_left && budget-- && room(d)) {
        int most = sizeof b - 6; /* after room(): that is what learns the size of this link */
        if (d->frame_max && d->frame_max < sizeof b + 5)
            most = d->frame_max > 11 + 5 ? d->frame_max - 11 : 5; /* 5 frame bytes and 6 in front of the data */
        for (int i = 0; i < 4; i++)
            b[i] = (uint8_t)(d->raw_pos >> 8 * i);
        if (d->raw_left == 1) {
            d->raw_left = 0;
            lp0_event(d, LP0_EVT_RAW_END, b, 4);
            break;
        }
        if (!d->raw_off) { /* thousands of erased pages one by one would take longer than the phone waits */
            uint32_t skip = lp0_raw_after(d->raw, d->raw_pos) - d->raw_pos;
            skip = skip < d->raw_left - 1 ? skip : d->raw_left - 1;
            d->raw_pos += skip;
            d->raw_left -= skip;
            if (skip)
                continue;
        }
        if (!d->raw_off)
            d->raw_len = lp0_raw_length(d->raw, d->raw_pos);
        int n = d->raw_len - d->raw_off;
        n = n > most ? most : n;
        b[4] = (uint8_t)d->raw_off;
        b[5] = (uint8_t)(d->raw_off >> 8);
        if (n > 0 && !lp0_raw_get(d->raw, d->raw_pos, (uint16_t)d->raw_off, b + 6, (size_t)n)) {
            lp0_event(d, LP0_EVT_RAW_PART, b, (uint8_t)(n + 6));
            d->raw_off += n;
            if (d->raw_off < d->raw_len)
                continue;
        }
        d->raw_off = 0; /* page finished, or missing: the phone sees the gap in the numbers */
        d->raw_pos++;
        d->raw_left--;
    }
    return d->raw_left != 0;
}
