/* The band's rules for new firmware, app/src/update.c: when it lets one in, when it restarts, when it keeps it. */
#include "fake_mgmt.h"
#include "../app/src/update.c"
#include <stdio.h>
#include <stdlib.h>
static int n, writes;
#define CHECK(c, m) do { n++; if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, m); exit(1); } } while (0)
static struct mgmt_callback *cbs[4];
static int cb_n;
static bool confirmed, lights = true, write_fails;
void mgmt_callback_register(struct mgmt_callback *c) { cbs[cb_n++] = c; }
bool boot_is_img_confirmed(void) { return confirmed; }
int boot_write_img_confirmed(void) { return writes++, write_fails ? -5 : (confirmed = true, 0); }
void power_leds(bool on) { lights = on; }
static bool readable = true;
int lp0_log_get(lp0_log_t *l, uint32_t i, lp0_log_record_t *r) { (void)r; return readable && i >= l->first && i < l->next ? 0 : -1; }
static bool ask(uint32_t event, size_t off) { /* like mgmt_callback_notify: true = goes ahead */
    struct img_mgmt_upload_req r = {off};
    struct img_mgmt_upload_check c = {&r};
    int32_t rc = 0; uint16_t g = 0; bool stop = false;
    for (int i = 0; i < cb_n; i++)
        if (cbs[i]->event_id == event && cbs[i]->callback(event, MGMT_CB_OK, &rc, &g, &stop, event == MGMT_EVT_OP_IMG_MGMT_DFU_CHUNK ? (void *)&c : NULL, 0) != MGMT_CB_OK) {
            CHECK(rc == MGMT_ERR_EBUSY, "the phone is told it is busy");
            return false;
        }
    return true;
}
int main(void) {
    lp0_safety_t s = {0};
    lp0_log_t log = {.first = 100, .next = 500}; /* minutes from before this start */
    lp0_dev_t d = {.safety = &s, .log = &log};
    const uint32_t UP = MGMT_EVT_OP_IMG_MGMT_DFU_CHUNK, RESET = MGMT_EVT_OP_OS_MGMT_RESET;
    update_init(&d);
    for (int pct = 0; pct <= 100; pct++) for (int chg = 0; chg < 2; chg++) for (int ecg = 0; ecg < 2; ecg++) for (int ox = 0; ox < 2; ox++) {
        d.info.battery_pct = (uint8_t)pct; d.info.flags = chg ? LP0_FLAG_CHARGING : 0; s.ecg_phase = (uint8_t)ecg; d.spo2_on = ox;
        bool want = (chg || pct >= 30) && !ecg && !ox;
        CHECK(ask(UP, 0) == want, "start of an upload");
        CHECK(ask(UP, 512), "one that has begun may end");
        lights = true;
        CHECK(ask(RESET, 0) == want && lights == !want, "restart, with the light off first");
        CHECK(update_may_restart() == want, "the RESTART command follows the same rule");
    }
    CHECK(update_trial(), "on trial, and ble.c knows it");
    update_tick(60000, true); update_tick(179999, true); update_tick(400000, true); CHECK(!writes, "not kept before it has stored a minute, however long it runs");
    log.first = log.next = 600; update_tick(400000, true); CHECK(!writes, "the log was erased: its numbers moved on, but nothing was stored");
    log.next = 602; readable = false; update_tick(400000, true); CHECK(!writes, "a minute that cannot be read back does not count"); readable = true;
    d.log = NULL; update_tick(400000, true); CHECK(!writes, "and no log at all neither"); d.log = &log;
    update_tick(30000, true); update_tick(179999, true); CHECK(!writes, "on trial for 3 minutes");
    update_tick(180000, false); update_tick(4000000000u, false); CHECK(!writes, "never kept without a paired phone: MCUboot brings the old one back");
    write_fails = true; update_tick(180000, true); CHECK(writes == 1 && !confirmed, "a write that fails"); write_fails = false;
    update_tick(180040, true); CHECK(writes == 2 && confirmed && !update_trial(), "is tried again");
    for (int i = 0; i < 100; i++) update_tick(190000, true);
    CHECK(writes == 2, "kept once");
    printf("new firmware, rules: %d checks passed\n", n);
    return 0;
}
