/* The band's real radio code, app/src/ble.c, with a made-up radio and phone. No real radio has run it. */
#include "../app/src/ble.c"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
static int n;
#define CHECK(c, m) do { n++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, m); exit(1); } } while (0)
/* the radio */
const struct bt_uuid uuid_hr = {2};
static struct bt_gatt_attr hr_attr = {.uuid = &uuid_hr};
static void (*on_ready)(int);
static bool have_address, advertising, listening = true;
static int adv_fail, slots, sent_n, sent_hr, battery_n;
static int64_t now;
static struct { struct k_work_delayable *w; int64_t at; } jobs[4];
static struct bt_conn *cut; /* the band asked to end this link */
static int cut_fail, mtu = 247, enable_error, erases, erase_error;
static bool spoiled; /* the settings memory */
static struct { struct regs regs; int64_t at; int flushed; bool dark; } *kept; /* what a restart does not clear, and what the last one looked like */
struct regs *MCUCTRL;
static struct { void (*f)(struct bt_conn *, void *); struct bt_conn *c; } air[64]; /* frames on their way */
static int on_air;
static uint8_t last_sent[8]; static uint16_t last_len;
int bt_enable(void (*cb)(int)) { if (spoiled) return -EDEADLK; on_ready = cb; return enable_error; }
int settings_load(void) { have_address = true; return 0; }
int bt_le_adv_start(const struct bt_le_adv_param *p, const struct bt_data *a, size_t x, const struct bt_data *s, size_t y) {
    (void)s, (void)y;
    CHECK(p->opt == BT_LE_ADV_OPT_CONN, "a phone can connect");
    CHECK(x == 3, "flags, LOOP0 service, and HRS 0x180D");
    size_t len = 0; bool has_hrs = false;
    for (size_t i = 0; i < x; i++) {
        len += a[i].len + 2u;
        if (a[i].type == BT_DATA_UUID16_SOME && a[i].len == 2 && a[i].data[0] == 0x0d && a[i].data[1] == 0x18) has_hrs = true;
    }
    CHECK(len <= 31 && has_hrs, "advertising packet fits 31 bytes and includes 0x180D");
    if (!have_address) return -EAGAIN;
    if (adv_fail) return adv_fail--, -ENOMEM;
    return advertising = true, 0;
}
int bt_unpair(uint8_t id, const void *a) { (void)id; CHECK(!a, "all phones"); return slots = 0; }
int bt_bas_set_battery_level(uint8_t p) { (void)p; return battery_n++, 0; }
void k_work_init_delayable(struct k_work_delayable *w, void (*fn)(struct k_work *)) { w->fn = fn; for (int i = 0; ; i++) if (!jobs[i].w) { jobs[i].w = w, jobs[i].at = -1; return; } }
int k_work_reschedule(struct k_work_delayable *w, k_timeout_t t) { for (int i = 0; i < 4; i++) if (jobs[i].w == w) return jobs[i].at = now + t.ms, 1; CHECK(false, "a job that was never set up"); return 0; }
int k_work_schedule(struct k_work_delayable *w, k_timeout_t t) { for (int i = 0; i < 4; i++) if (jobs[i].w == w && jobs[i].at >= 0) return 0; return k_work_reschedule(w, t); }
static void gone_now(void) { if (cut) { struct bt_conn *c = cut; cut = NULL, c->up = false, cb.disconnected(c, 0x16), cb.recycled(); } }
static void later(int64_t ms) { for (int64_t e = now + ms; now <= e; now++) { gone_now(); for (int i = 0; i < 4; i++) if (jobs[i].w && jobs[i].at == now) { jobs[i].at = -1; jobs[i].w->fn(NULL); } } }
int bt_conn_disconnect(struct bt_conn *c, uint8_t why) { CHECK(why == 0x13, "a reason Bluetooth allows here"); if (cut_fail) return cut_fail--, -ENOBUFS; return cut = c, 0; }
void bt_foreach_bond(uint8_t id, void (*f)(const struct bt_bond_info *, void *), void *u) { (void)id; for (int i = 0; i < slots; i++) f(&(struct bt_bond_info){0}, u); }
int settings_subsys_init(void) { return spoiled ? -EDEADLK : 0; }
int flash_area_open(uint8_t id, const struct flash_area **a) { static const struct flash_area it = {0x4000}; CHECK(id == PART_storage_partition, "that memory and no other"); return *a = &it, 0; }
int flash_area_erase(const struct flash_area *a, long off, size_t k) { (void)a; CHECK(off == 0 && k == 0x4000, "all of it"); erases++; if (erase_error) return erase_error; return spoiled = false, slots = 0; }
void flash_area_close(const struct flash_area *a) { (void)a; }
static bool quiet, trial; static int flushed; static bool leds = true;
bool power_quiet(uint32_t t) { (void)t; return quiet; }
void power_leds(bool on) { leds = on; }
bool update_trial(void) { return trial; }
static bool thread_dead;
bool imu_hung(void) { return thread_dead; }
void dog_feed(void) {}
static uint32_t next_ring;
uint32_t lp0_alarms_next(const lp0_dev_t *d) { (void)d; return next_ring; }
void lp0_raw_flush(lp0_raw_t *r) { (void)r; flushed++; }
size_t lp0_frame(uint8_t *o, uint8_t t, uint8_t seq, const uint8_t *p, uint8_t k) { o[0] = t, o[1] = seq, o[2] = k; memcpy(o + 3, p, k); return k + 5u; }
void sys_reboot(int type) { (void)type; kept->at = now, kept->flushed = flushed, kept->dark = !leds; exit(0); }
uint32_t k_uptime_get_32(void) { return (uint32_t)now; }
int k_mutex_lock(struct k_mutex *m, k_timeout_t t) { (void)t; CHECK(!m->held, "no thread locks twice here"); return m->held = 1, 0; }
int k_mutex_unlock(struct k_mutex *m) { return m->held = 0; }
int k_spin_lock(struct k_spinlock *l) { CHECK(!l->held, "spin lock taken twice"); return l->held = 1; }
void k_spin_unlock(struct k_spinlock *l, int k) { (void)k; l->held = 0; }
struct bt_conn *bt_conn_ref(struct bt_conn *c) { CHECK(c->refs > 0, "used after it was freed"); c->refs++; return c; }
void bt_conn_unref(struct bt_conn *c) { CHECK(c->refs-- > 0, "given back twice"); }
int bt_conn_get_security(const struct bt_conn *c) { CHECK(c->refs > 0, "used after it was freed"); return c->security; }
uint16_t bt_gatt_get_mtu(struct bt_conn *c) { CHECK(c->refs > 0, "used after it was freed"); return (uint16_t)mtu; }
struct bt_gatt_attr *bt_gatt_find_by_uuid(const struct bt_gatt_attr *a, uint16_t k, const struct bt_uuid *u) { (void)a, (void)k; return u == &uuid_hr ? &hr_attr : NULL; }
int bt_gatt_notify_cb(struct bt_conn *c, struct bt_gatt_notify_params *p) {
    CHECK(c->refs > 1, "the radio's own reference and ours");
    if (!c->up) return -ENOTCONN;
    if (!listening) return -EINVAL;
    if (p->len > mtu - 3) return -ENOMEM;
    last_len = p->len; memcpy(last_sent, p->data, p->len < 8 ? p->len : 8);
    CHECK(on_air < CONFIG_BT_ATT_TX_COUNT, "Zephyr would block here for up to 30 s, longer than the watchdog waits");
    air[on_air].f = p->func, air[on_air++].c = c;
    sent_n++, sent_hr += p->attr == &hr_attr;
    return 0;
}
static void deliver(void) { while (on_air) on_air--, air[on_air].f(air[on_air].c, NULL); }
/* the band */
static uint8_t got; static uint32_t mid_left; static struct k_mutex lock;
void lp0_receive(lp0_dev_t *d, const uint8_t *b, size_t k) { (void)k; CHECK(lock.held, "commands run under the lock"); mid_left = d->log_left; got = b[0]; if (b[0] == 9) d->log_left = 100; }
static void base(void) {
    lp0_dev_t d = {0};
    CHECK(ble_init(&d, &lock) == 0, "starts");
    CHECK(!advertising, "and does not wait for the radio");
    on_ready(0); later(1);
    CHECK(advertising, "a phone can find the band"); /* before 26 Dec 2026 it never could: settings_load was missing */
    advertising = false; adv_fail = 2; cb.recycled(); later(1); CHECK(!advertising, "refused"); later(5000); CHECK(advertising, "tried again until it works");

    static struct bt_conn a = {.refs = 1, .security = 1, .up = true};
    CHECK(!ble_pairing() && !ble_paired() && !ble_room(&d), "no phone");
    cb.connected(&a, 0); CHECK(a.refs == 2 && ble_pairing() && !ble_paired(), "connected, not encrypted");
    a.security = 2; CHECK(ble_paired() && !ble_pairing(), "paired"); CHECK(ble_room(&d) && d.frame_max == 244, "room");
    CHECK(svc_a[2].perm == BT_GATT_PERM_WRITE_ENCRYPT, "commands only from a paired phone");

    /* a download runs, the phone walks away in the middle of the main loop's turn: the numbers must not change under it */
    uint8_t read = 9; on_cmd(&a, NULL, &read, 1, 0, 0); CHECK(got == 9 && d.log_left == 100, "download asked for"); d.stream = 3;
    a.up = false; cb.disconnected(&a, 8); CHECK(d.log_left == 100 && d.stream == 3, "nothing is touched outside the lock");
    CHECK(a.refs == 1 && !ble_paired(), "given back");
    ble_send(&d, &read, 1); CHECK(!sent_n, "nothing is sent to nobody");
    ble_tick(); CHECK(d.log_left == 0 && d.stream == 0 && d.raw_left == 0, "ended by the main loop");
    /* back before the main loop had its turn: the new download must live */
    cb.disconnected(&a, 8); d.log_left = 77; a.up = true; cb.connected(&a, 0); on_cmd(&a, NULL, &read, 1, 0, 0);
    CHECK(mid_left == 0, "the old one ended first"); ble_tick(); CHECK(d.log_left == 100, "the new one lives");

    /* a link that takes nothing: heart rate counts too, so the buffers never run out */
    uint8_t f[20] = {0}; for (int i = 0; i < 100; i++) { ble_send(&d, f, sizeof f); ble_standard(60, (uint8_t)(50 + (i > 3))); } /* the battery figure changes once on the way */
    CHECK(on_air + battery_n <= CONFIG_BT_ATT_TX_COUNT - 1, "room is left for the reply to a write"); CHECK(!ble_room(&d), "downloads wait");
    deliver(); CHECK(ble_room(&d), "and go on"); int h = sent_hr; ble_standard(61, 51); CHECK(sent_hr == h + 1, "heart rate");
    ble_standard(0, 51); CHECK(sent_hr == h + 1, "none without a pulse"); deliver();
    listening = false; for (int i = 0; i < 50; i++) ble_send(&d, f, sizeof f); listening = true; CHECK(ble_room(&d) && a.refs == 2, "a phone that does not listen uses nothing up");
    d.stream = 1; ccc(NULL, 0); ble_tick(); CHECK(!d.stream, "unsubscribed");
    slots = 1; CHECK(ble_forget() && !slots, "the pairing slot is free again");
}
/* Somebody connects and never pairs. There is one link, so the owner's phone waits outside */
static void stranger(void) {
    lp0_dev_t d = {0};
    static struct bt_conn s = {.refs = 1, .security = 1, .up = true}, own = {.refs = 1, .security = 2, .up = true};
    ble_init(&d, &lock); on_ready(0); later(1);
    for (int stored = 0; stored < 2; stored++) {
        slots = stored; s.up = true; advertising = false; cb.connected(&s, 0);
        int64_t t0 = now; later(1000 * (stored ? 29 : 119)); CHECK(s.up && !advertising, "time enough to pair");
        later(2000); CHECK(!s.up, stored ? "a stranger is sent off after 30 s when a phone is stored" : "and after two minutes when none is");
        CHECK(s.refs == 1 && now - t0 < 122000, "given back"); later(100); CHECK(advertising, "and the owner's phone can find the band");
    }
    /* the owner's phone stays, also one that takes its time */
    slots = 1; s.up = true; cb.connected(&s, 0); later(20000); s.security = 2; later(3600000); CHECK(s.up, "an encrypted link is left alone");
    s.up = false; cb.disconnected(&s, 8); cb.recycled(); later(10);
    /* each link has its own time: the second begins when the first is nearly over */
    s.security = 1; s.up = true; cb.connected(&s, 0); later(29000); s.up = false; cb.disconnected(&s, 8); cb.recycled(); later(10);
    own.security = 1; cb.connected(&own, 0); later(5000); CHECK(own.up, "a new link has its full time"); own.security = 2; later(100000); CHECK(own.up, "and stays");
    own.up = false; cb.disconnected(&own, 8); cb.recycled(); later(10);
    /* the wearer frees the band while the new phone is already connected */
    s.up = true; cb.connected(&s, 0); later(25000); ble_forget(); later(100000); CHECK(s.up, "a phone that may pair from now on gets the long time"); later(22000); CHECK(!s.up, "but not for ever");
    later(10); slots = 1; s.up = true; cut_fail = 3; cb.connected(&s, 0); later(40000); CHECK(!s.up, "a hang-up that fails is tried again");
}
/* Nothing about the wearer over a link that anybody can listen to */
static void open_link(void) {
    lp0_dev_t d = {0};
    static struct bt_conn s = {.refs = 1, .security = 1, .up = true};
    ble_init(&d, &lock); on_ready(0); later(1); ble_standard(0, 40); CHECK(battery_n == 1, "battery figure ready for later");
    cb.connected(&s, 0);
    uint8_t f[20] = {LP0_EVT_VITALS}; ble_send(&d, f, sizeof f); CHECK(!sent_n, "no frame");
    ble_standard(72, 41); CHECK(!sent_hr, "no heart rate"); CHECK(battery_n == 1, "no battery figure");
    CHECK(svc_a[4].perm == BT_GATT_PERM_READ_ENCRYPT, "the value of our events is for paired phones only");
    CHECK(svc_a[5].perm & BT_GATT_PERM_WRITE_ENCRYPT, "and so is subscribing");
    s.security = 2; ble_send(&d, f, sizeof f); ble_standard(72, 41); CHECK(sent_n == 2 && sent_hr == 1 && battery_n == 2, "all of it once it is encrypted");
}
/* A link that takes 20 bytes at a time: the phone never asked for more */
static void small(void) {
    lp0_dev_t d = {0};
    static struct bt_conn s = {.refs = 1, .security = 2, .up = true};
    ble_init(&d, &lock); on_ready(0); later(1); cb.connected(&s, 0); mtu = 23;
    uint8_t info[23] = {LP0_CMD_GET_INFO | LP0_REPLY, 7, 18}; ble_send(&d, info, sizeof info);
    CHECK(sent_n == 1 && last_len == 6 && last_sent[0] == (LP0_CMD_GET_INFO | LP0_REPLY) && last_sent[1] == 7 && last_sent[3] == LP0_ST_BUSY, "an answer that does not fit: BUSY, not silence");
    uint8_t ok[6] = {LP0_CMD_ALARM | LP0_REPLY, 8, 1}; ble_send(&d, ok, sizeof ok); CHECK(sent_n == 2 && last_sent[1] == 8 && last_sent[3] == 0, "a short one goes out");
    CHECK(ble_room(&d) && d.frame_max == 20, "downloads know the size");
    uint8_t ecg[6] = {LP0_CMD_ECG_START, 9, 1, 30}; got = 0;
    on_cmd(&s, NULL, ecg, 6, 0, 0); CHECK(!got && sent_n == 3 && last_sent[1] == 9 && last_sent[3] == LP0_ST_BUSY, "no ECG of which nothing arrives");
    mtu = 71; on_cmd(&s, NULL, ecg, 6, 0, 0); CHECK(!got, "one byte too few");
    mtu = 72; on_cmd(&s, NULL, ecg, 6, 0, 0); CHECK(got == LP0_CMD_ECG_START, "72 is enough");
    mtu = 26; ble_send(&d, info, sizeof info); CHECK(last_len == 23, "and 26 for the longest answer");
}
/* One start of the band in a program of its own, as after a real restart. Returns the seconds until it started again by itself, 0 = it did not */
enum { FINE, NO_START, NO_ANSWER, SILENT, NO_ADVERTISING, LATER, NEVER_FREE };
static lp0_dev_t made; static lp0_raw_t raw_mem; static lp0_safety_t safety_mem; static lp0_log_t log_mem;
static int64_t one_start(int how, int64_t hours, void (*world)(void)) {
    kept->at = -1; fflush(stdout);
    pid_t p = fork();
    if (!p) {
        static struct bt_conn c = {.refs = 1, .security = 2, .up = true};
        made = (lp0_dev_t){.raw = &raw_mem, .safety = &safety_mem, .log = &log_mem}; raw_mem.state = LP0_RAW_READY;
        enable_error = how == NO_START ? -ENODEV : 0;
        if (how == NO_ADVERTISING) adv_fail = 1 << 30;
        int e = ble_init(&made, &lock); CHECK(!!e == (how == NO_START), "start");
        if (how != NO_START && how != SILENT) on_ready(how == NO_ANSWER ? -5 : 0);
        for (int64_t end = hours * 3600000; now < end;) {
            later(39);
            if (now == 3600000 && how == LATER) { cb.connected(&c, 0); c.up = false; adv_fail = 1 << 30; cb.disconnected(&c, 8); cb.recycled(); }
            if (now == 3600000 && how == NEVER_FREE) { cb.connected(&c, 0); c.up = false; cb.disconnected(&c, 8); } /* Zephyr never says that the link is free again */
            if (world) world();
            ble_tick();
        }
        exit(0);
    }
    int st; waitpid(p, &st, 0); if (!WIFEXITED(st) || WEXITSTATUS(st)) exit(1); /* it has said why */
    return kept->at < 0 ? 0 : (kept->at + 500) / 1000;
}
static bool about(int64_t s, int64_t want) { return s >= want && s <= want + 2; }
static void w_hung(void) { thread_dead = now > 3600000; }
static void w_hung_alarm(void) { thread_dead = now > 3600000; made.alarm_at = now < 7200000 ? 1 : 0; }
static void w_setup(void) { thread_dead = now % 60000 < 6000; } /* setting the chip up takes 6 s */
static void dead_thread(void) { /* the motion sensor's thread hangs, the radio is well */
    static const int64_t wait[] = {30, 600, 3600, 6 * 3600, 24 * 3600, 24 * 3600};
    kept->regs.SCRATCH1 = 0; CHECK(about(one_start(FINE, 2, w_hung_alarm), 7200), "an alarm rings first");
    kept->regs.SCRATCH1 = 0; CHECK(!one_start(FINE, 5, w_setup), "a long start of the chip is no hang");
    kept->regs.SCRATCH1 = 0xDEADBEEF;
    for (int i = 0; i < 6; i++) { thread_dead = true; CHECK(about(one_start(FINE, 30, NULL), wait[i]), "it starts again, and waits longer each time, though the radio works"); CHECK(kept->flushed == 1 && kept->dark, "raw data saved and the light off first"); }
    thread_dead = false; CHECK(!one_start(FINE, 1, NULL) && !kept->regs.SCRATCH1, "well for ten minutes ends the count"); CHECK(about(one_start(FINE, 30, w_hung), 3630), "and the next trouble starts at 30 s");
    kept->regs.SCRATCH1 = 0x4C500200u; CHECK(about(one_start(SILENT, 1, NULL), 30) && kept->regs.SCRATCH1 == 0x4C500201u, "one count does not touch the other");
    thread_dead = false; kept->regs.SCRATCH1 = 0;
}
static void dead_radio(void) {
    static const int64_t wait[] = {30, 600, 3600, 6 * 3600, 24 * 3600, 24 * 3600, 24 * 3600};
    for (int how = NO_START; how <= NO_ADVERTISING; how++) {
        kept->regs.SCRATCH1 = 0xDEADBEEF; /* after an empty battery there is anything in it */
        for (int i = 0; i < 7; i++) {
            int64_t s = one_start(how, 30, NULL);
            CHECK(about(s, wait[i]), "a band whose radio does not start tries again, and waits longer each time");
            CHECK(kept->flushed == 1 && kept->dark, "raw data saved and the light off first");
        }
        CHECK(!one_start(FINE, 30, NULL) && kept->regs.SCRATCH1 == 0, "one that works again stays on"); CHECK(about(one_start(how, 30, NULL), 30), "and the next trouble starts at 30 s");
    }
    kept->regs.SCRATCH1 = 0;
    CHECK(about(one_start(LATER, 3, NULL), 3630), "advertising that never comes back after a link");
    kept->regs.SCRATCH1 = 0; CHECK(about(one_start(NEVER_FREE, 3, NULL), 3630), "a link that Zephyr never gives back");
}
/* Starts that never got an answer from the radio are counted, and nothing else is */
static void hanging_radio(void) {
    for (uint32_t i = 0; i < 3; i++) {
        kept->regs.SCRATCH0 = i ? 0x4C510000u | i : 0xDEADBEEF; on_ready = NULL; pid_t p = fork();
        if (!p) { static lp0_dev_t d; enable_error = 0; exit(ble_init(&d, &lock) || !on_ready); }
        int st; waitpid(p, &st, 0); CHECK(WIFEXITED(st) && !WEXITSTATUS(st) && kept->regs.SCRATCH0 == (0x4C510000u | (i + 1)), "a start without an answer counts");
    }
    pid_t p = fork();
    if (!p) { static lp0_dev_t d; on_ready = NULL; exit(!(ble_init(&d, &lock) && !on_ready)); }
    int st; waitpid(p, &st, 0); CHECK(WIFEXITED(st) && !WEXITSTATUS(st) && !kept->regs.SCRATCH0, "the fourth start leaves the radio alone, and the fifth tries again");
    kept->regs.SCRATCH1 = 0; kept->regs.SCRATCH0 = 0x4C510002u; one_start(FINE, 1, NULL); CHECK(!kept->regs.SCRATCH0, "an answer ends the count");
    kept->regs.SCRATCH1 = 0; kept->regs.SCRATCH0 = 0x4C510002u; one_start(NO_START, 1, NULL); CHECK(!kept->regs.SCRATCH0, "so does an error");
    kept->regs.SCRATCH1 = 0; one_start(SILENT, 1, NULL); CHECK(!kept->regs.SCRATCH0, "and a restart of our own");
}
static void w_ecg(void) { safety_mem.ecg_phase = now < 900000; }
static void w_oxygen(void) { made.spo2_on = now < 900000; }
static void w_alarm(void) { made.alarm_at = now < 900000 ? 5 : 0; }
static void w_rings(void) { made.alarm_on = now < 900000; }
static void w_wipe(void) { log_mem.wipe = now < 900000; }
static void w_erase(void) { raw_mem.state = now < 900000 ? LP0_RAW_ERASING : LP0_RAW_READY; }
static void w_quiet(void) { quiet = now < 900000; }
static void w_far(void) { made.alarm_at = 4000000000u; }
static void w_none(void) { made.raw = NULL; made.log = NULL; }
static void t_ecg(void) { w_ecg(); trial = true; }
static void not_now(void) {
    void (*const w[])(void) = {w_ecg, w_oxygen, w_alarm, w_rings, w_wipe, w_erase, w_quiet};
    for (size_t i = 0; i < ARRAY_SIZE(w); i++) { kept->regs.SCRATCH1 = 0; CHECK(about(one_start(SILENT, 2, w[i]), 900), "not while something would be lost, and right after it"); }
    kept->regs.SCRATCH1 = 0; CHECK(about(one_start(SILENT, 30, w_far), 24 * 3600 + 30), "an alarm next year holds it for a day, not longer");
    kept->regs.SCRATCH1 = 0; CHECK(about(one_start(SILENT, 2, w_none), 30), "without the memory chips");
    kept->regs.SCRATCH1 = 0; CHECK(about(one_start(SILENT, 2, t_ecg), 30), "firmware on trial waits for nothing: MCUboot brings the old one back");
}
static void bad_memory(void) {
    lp0_dev_t d = {0};
    spoiled = true; slots = 1; CHECK(ble_init(&d, &lock) == 0, "the radio starts although the memory for the pairing was unreadable");
    CHECK(erases == 1 && !slots, "erased once, and the phone has to pair again"); on_ready(0); later(1); CHECK(advertising, "a phone can find it");
}
static void broken_memory(void) {
    lp0_dev_t d = {0};
    spoiled = true; erase_error = -5; CHECK(ble_init(&d, &lock) != 0 && erases == 1, "memory that cannot be erased: one try per start");
}
static void good_memory(void) {
    lp0_dev_t d = {0};
    slots = 1; CHECK(ble_init(&d, &lock) == 0 && !erases && slots == 1, "good memory is never erased");
}
int main(int argc, char **argv) {
    static const struct { const char *name; void (*f)(void); } all[] = {{"base", base}, {"stranger", stranger}, {"open_link", open_link}, {"small", small}, {"dead_radio", dead_radio}, {"dead_thread", dead_thread}, {"hanging_radio", hanging_radio}, {"not_now", not_now}, {"bad_memory", bad_memory}, {"broken_memory", broken_memory}, {"good_memory", good_memory}};
    kept = mmap(NULL, sizeof *kept, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0); MCUCTRL = &kept->regs;
    int *sum = mmap(NULL, sizeof *sum, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0), bad = 0;
    for (size_t i = 0; i < ARRAY_SIZE(all); i++) { /* each in a program of its own: ble.c starts fresh */
        if (argc > 1 && strcmp(argv[1], all[i].name)) continue;
        fflush(stdout); pid_t p = fork(); if (!p) { all[i].f(); *sum += n; exit(0); }
        int st; waitpid(p, &st, 0); if (st) bad++, printf("  FAIL in %s\n", all[i].name);
    }
    if (bad) return 1;
    printf("radio: %d checks passed\n", *sum);
    return 0;
}
