#include "charger_sm.h"
#include "link_table.h"

static bool past(uint32_t now, uint32_t from, uint32_t ms) { return (uint32_t)(now - from) >= ms; }

/* A pin counts as changed once it held still for `ms`; letting go of the band counts sooner than sliding on. */
static bool debounce(struct ch_deb *d, bool raw, uint32_t now, uint32_t on_ms, uint32_t off_ms)
{
	if (raw != d->raw) {
		d->raw = raw;
		d->since = now;
	}
	if (d->raw != d->level && past(now, d->since, d->raw ? on_ms : off_ms)) {
		d->level = d->raw;
		return true;
	}
	return false;
}

uint8_t ch_level(uint16_t mv, bool sending, uint8_t last)
{
	static const uint16_t step[4] = {3500, 3700, 3850, 4000};
	uint16_t v = (uint16_t)(mv + (sending ? CH_LOAD_MV : 0));
	uint8_t n = 0;

	for (uint8_t i = 0; i < 4; i++) {
		/* 20 mV of play, so a light at the edge does not flicker */
		if (v >= (uint16_t)(step[i] - (last > i ? 20 : 0))) {
			n = (uint8_t)(i + 1);
		}
	}
	return n;
}

static void go(struct ch_sm *s, enum ch_state st, uint32_t now)
{
	s->st = st;
	s->since = now;
	s->rf = s->low = s->link = false;
	s->drive = 0;
}
static void clear(struct ch_sm *s, uint32_t now)
{
	s->set_since = s->t_bad = s->t_alone = s->t_metal = s->t_up = s->t_down = now;
}
/* true once `is` has held for ms */
static bool held(uint32_t *t, bool is, uint32_t now, uint32_t ms)
{
	if (!is) {
		*t = now;
	}
	return is && past(now, *t, ms);
}

void ch_init(struct ch_sm *s, uint32_t now)
{
	*s = (struct ch_sm){.t_hot = now, .t_cool = now};
	go(s, CH_IDLE, now);
}

static void start(struct ch_sm *s, const struct ch_in *in)
{
	s->why = CH_OK;
	if (s->hot) {
		s->why = CH_TEMP;
	}
	go(s, s->hot ? CH_PAUSE : in->cell_mv >= CH_RESTART_MV ? CH_SEND : CH_EMPTY, in->now_ms);
}

static void fail(struct ch_sm *s, enum ch_why why, uint32_t now)
{
	s->why = why;
	s->tries++;
	go(s, s->tries >= CH_FAULT_TRIES ? CH_GIVE_UP : CH_FAULT, now);
}

void ch_hung(struct ch_sm *s, uint32_t now)
{
	ch_init(s, now);
	s->band = (struct ch_deb){true, true, now}; /* if the pack is not on a band, the switch says so 60 ms later */
	fail(s, CH_HUNG, now);
}

static void send_step(struct ch_sm *s, const struct ch_in *in)
{
	uint32_t now = in->now_ms;

	if (in->cell_mv >= CH_EMPTY_MV) {
		s->low = false;
	} else if (!s->low) {
		s->low = true;
		s->low_since = now;
	} else if (past(now, s->low_since, CH_LOW_MS)) {
		go(s, CH_EMPTY, now);
		return;
	}
	if (s->hot) {
		s->why = CH_TEMP;
		go(s, CH_PAUSE, now);
		return;
	}
	if (past(now, s->since, CH_SEND_MAX_MS)) {
		s->why = CH_TOO_LONG;
		go(s, CH_GIVE_UP, now);
		return;
	}
	if (in->tx_zero_bad) {
		fail(s, CH_NO_SENSE, now);
		return;
	}
	bool gone = held(&s->t_gone, !in->tx_ready, now, CH_BAD_MS);

	if (!in->tx_ready) {
		/* not there yet, or gone silent while sending. One lost answer is nothing: this step just has no reading */
		if (s->rf ? gone : past(now, s->since, CH_READY_MS)) {
			fail(s, CH_NO_CHIP, now);
		}
		return;
	}
	if (!s->rf) {
		s->rf = true;
		s->rf_since = s->t_idle = now;
		s->sum = s->n = 0;
		clear(s, now);
		return;
	}
	uint8_t d = s->drive;

	if (held(&s->t_bad, in->tx_limit || in->tx_ma10 > LK_MAX[d], now, CH_BAD_MS)) {
		fail(s, CH_OVERLOAD, now);
		return;
	}
	if (!past(now, s->set_since, CH_SETTLE_MS)) {
		s->t_alone = s->t_metal = s->t_up = s->t_down = s->t_dead = s->t_low = now;
		return;
	}
	if (held(&s->t_dead, in->tx_ma10 < CH_DEAD_MA10 || in->tx_amp < CH_DEAD_AMP, now, CH_METAL_MS)) {
		fail(s, CH_NO_SENSE, now);
		return;
	}
	if (held(&s->t_alone, in->tx_amp > LK_ALONE[d], now, CH_BAD_MS)) {
		fail(s, CH_NO_BAND, now);
		return;
	}
	if (!past(now, s->rf_since, CH_RUN_MS)) {
		bool look = past(now, s->rf_since, CH_CHECK_MS);

		if (held(&s->t_metal, look && in->tx_ma10 > LK_QUIET[0], now, CH_METAL_MS)) {
			fail(s, CH_METAL, now);
		}
		if (look) {
			s->sum += in->tx_ma10;
			s->n++;
		}
		s->t_up = s->t_down = s->t_idle = s->t_low = s->t_clean = now;
		return;
	}
	if (s->n) { /* the look is over */
		s->first = (uint16_t)(s->sum / s->n);
		s->n = 0;
		/* without this, metal found late would pass the next look and count as part of the band */
		if (s->least && s->first > s->least + LK_GROW) {
			fail(s, CH_METAL, now);
			return;
		}
		if (!s->least || s->first < s->least) {
			s->least = s->first;
		}
	}
	uint32_t idle = (uint32_t)s->first * LK_IDLE[d] / 100u;
	bool busy = in->tx_ma10 >= idle;
	bool much = in->tx_ma10 > LK_QUIET[d]; /* more than any quiet band takes */

	if (held(&s->t_low, in->tx_ma10 <= idle + LK_SLACK && !much, now, CH_CLEAN_MS)) {
		s->t_clean = now;
		if (past(now, s->rf_since, CH_GOOD_MS)) {
			s->tries = 0;
		}
	}
	if (held(&s->t_metal, !busy && much, now, CH_CLEAN_MS) || past(now, s->t_clean, CH_CLEAN_MAX_MS)) {
		fail(s, CH_LATE_METAL, now);
		return;
	}
	bool full = held(&s->t_idle, !busy, now, CH_FULL_MS);

	s->link = busy || (s->link && !past(now, s->t_idle, CH_DOWN_MS)); /* the light stays on through the band's pause */
	if (full) {
		go(s, CH_FULL, now);
		s->tries = 0;
		return;
	}
	if (d + 1u < LK_DRIVES && held(&s->t_up, in->tx_ma10 > LK_UP[d], now, CH_UP_MS)) {
		s->drive++;
		clear(s, now);
	} else if (d && held(&s->t_down, in->tx_ma10 < LK_DOWN[d], now, CH_DOWN_MS)) {
		s->drive--;
		clear(s, now);
	}
}

static uint8_t lights(struct ch_sm *s, const struct ch_in *in)
{
	uint32_t now = in->now_ms;
	bool half = (now / 500u) & 1u, fast = (now / 125u) & 1u;
	uint8_t n = s->lvl = ch_level(in->cell_mv, s->st == CH_SEND, s->lvl);
	uint8_t bar = (uint8_t)((1u << n) - 1u);

	if (s->show && (int32_t)(now - s->show_until) >= 0) {
		s->show = false;
	}
	if (s->st == CH_GIVE_UP && !past(now, s->since, CH_SHOW_END_MS)) {
		return fast ? 0x6 : 0; /* the two middle lights: wireless fault */
	}
	if (s->st == CH_EMPTY && !past(now, s->since, 3000u)) {
		return fast ? 0x1 : 0; /* first light: pack is empty */
	}
	if (in->usb) {
		if (in->usb_full) {
			return 0xF;
		}
		if (!in->usb_chg) {
			return half ? 0x9 : 0; /* the two outer lights: charging paused, too hot or too cold */
		}
		return half && n < 4 ? (uint8_t)(bar | 1u << n) : bar;
	}
	if (s->show) {
		return n ? bar : (uint8_t)(half ? 1 : 0);
	}
	return 0;
}

void ch_step(struct ch_sm *s, const struct ch_in *in, struct ch_out *out)
{
	uint32_t now = in->now_ms;
	bool slid = debounce(&s->band, in->band, now, CH_SLIDE_MS, CH_DEBOUNCE_MS) && s->band.level;
	bool pressed = debounce(&s->button, in->button, now, CH_DEBOUNCE_MS, CH_DEBOUNCE_MS) && s->button.level;

	/* USB is in and its charger neither charges nor is done: the cell is too hot or too cold. Without USB nobody can tell */
	bool rests = in->usb && !in->usb_chg && !in->usb_full;

	if (held(&s->t_hot, rests, now, CH_HOT_MS)) {
		s->hot = true;
	}
	if (held(&s->t_cool, !rests, now, CH_COOL_MS)) {
		s->hot = false;
	}
	if (slid || pressed) {
		s->show = true;
		s->show_until = now + CH_SHOW_MS;
	}
	if (!s->band.level) {
		if (s->st != CH_IDLE) {
			go(s, CH_IDLE, now);
		}
		s->tries = 0;
		s->least = 0;
		s->lost = false;
	} else if (!in->band && s->st == CH_SEND) {
		/* off the band: power stops in this very step, before the switch has settled. If it was only a bad contact, that is a fault */
		go(s, CH_IDLE, now);
		s->lost = true;
	}
	if (slid) {
		start(s, in);
	} else if (s->band.level && in->band) {
		switch (s->st) {
		case CH_IDLE:
			if (s->lost) {
				s->lost = false;
				fail(s, CH_BOUNCE, now);
			} else {
				start(s, in);
			}
			break;
		case CH_SEND:
			send_step(s, in);
			break;
		case CH_FULL:
			if (past(now, s->since, CH_TOPUP_MS)) {
				start(s, in);
			}
			break;
		case CH_FAULT:
			if (past(now, s->since, CH_FAULT_RETRY_MS)) {
				start(s, in);
			}
			break;
		case CH_GIVE_UP:
			if (pressed) {
				s->tries = 0;
				s->least = 0;
				start(s, in);
			}
			break;
		case CH_EMPTY:
			if (in->cell_mv >= CH_RESTART_MV + (in->usb ? 100u : 0u) && (in->usb || pressed)) {
				start(s, in);
			}
			break;
		case CH_PAUSE:
			if (!s->hot) {
				start(s, in);
			}
			break;
		}
	}
	out->boost = s->st == CH_SEND;
	out->rf = out->boost && s->rf;
	out->drive = s->drive;
	out->link = out->rf && s->link;
	out->err = (s->st == CH_FULL && !past(now, s->since, CH_SHOW_END_MS)) ||
		   ((s->st == CH_FAULT || s->st == CH_GIVE_UP) && !past(now, s->since, CH_SHOW_END_MS) && (now / 250u) & 1u);
	out->lights = lights(s, in);
	out->sleep_ok = s->st != CH_SEND && !s->show && !in->usb && !in->button && !out->lights && !((s->st == CH_FULL || s->st == CH_FAULT) && !past(now, s->since, CH_SHOW_END_MS)) &&
			s->band.level == in->band && s->button.level == in->button &&
			!((s->st == CH_GIVE_UP && !past(now, s->since, CH_SHOW_END_MS)) || (s->st == CH_EMPTY && !past(now, s->since, 3000u)));
}
