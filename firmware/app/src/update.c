/* New firmware over the radio: Zephyr's MCUmgr takes it, the boot loader MCUboot checks its signature and swaps it in. Only a paired
 * phone may send one (CONFIG_MCUMGR_TRANSPORT_BT_PERM_RW_ENCRYPT). A new firmware is on trial. It is kept once it has run for 3 minutes,
 * has stored a minute that can be read back, and has its paired phone connected. If it starts again before that, for whatever reason,
 * MCUboot brings the old one back. One whose radio does not work starts again by itself after 30 s (ble.c), so it cannot stay. */
#include "app.h"
#ifndef CONFIG_BOOTLOADER_MCUBOOT
void update_init(lp0_dev_t *d) {
    ARG_UNUSED(d);
}
void update_tick(uint32_t now, bool phone) {
    ARG_UNUSED(now);
    ARG_UNUSED(phone);
}
bool update_trial(void) {
    return false;
}
bool update_may_restart(void) {
    return true;
}
#else
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/logging/log.h>
#include <zephyr/mgmt/mcumgr/mgmt/mgmt.h>
#include <zephyr/mgmt/mcumgr/mgmt/callbacks.h>
#include <zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt.h>
#include <zephyr/mgmt/mcumgr/grp/img_mgmt/img_mgmt_callbacks.h>
#ifdef CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_SLOT
#error "a phone could keep new firmware that never ran: switch it off in update.conf"
#endif
LOG_MODULE_REGISTER(update, LOG_LEVEL_INF);
#define KEEP_MS (3 * 60000)
static lp0_dev_t *dev;
static uint32_t first; /* number of the first minute of this start */
static bool ok_to_start(void) { /* a swap that dies half way goes on at the next start, but only if there is power for one */
    bool power = (dev->info.flags & LP0_FLAG_CHARGING) || dev->info.battery_pct >= 30;
    return power && !dev->safety->ecg_phase && !dev->spo2_on;
}
bool update_may_restart(void) {
    return ok_to_start();
}
static enum mgmt_cb_return asked(uint32_t event, enum mgmt_cb_return before, int32_t *rc, uint16_t *group, bool *stop, void *data,
                                 size_t n) {
    ARG_UNUSED(before);
    ARG_UNUSED(group);
    ARG_UNUSED(stop);
    ARG_UNUSED(n);
    if (event == MGMT_EVT_OP_IMG_MGMT_DFU_CHUNK && !((struct img_mgmt_upload_check *)data)->req->off && !ok_to_start()) {
        *rc = MGMT_ERR_EBUSY;
        return MGMT_CB_ERROR_RC;
    }
    if (event == MGMT_EVT_OP_OS_MGMT_RESET) {
        if (!ok_to_start()) {
            *rc = MGMT_ERR_EBUSY;
            return MGMT_CB_ERROR_RC;
        }
        power_leds(false); /* dark before the processor lets go of its pins */
    }
    return MGMT_CB_OK;
}
static struct mgmt_callback chunk = {.callback = asked, .event_id = MGMT_EVT_OP_IMG_MGMT_DFU_CHUNK},
                            reset = {.callback = asked, .event_id = MGMT_EVT_OP_OS_MGMT_RESET};
void update_init(lp0_dev_t *d) {
    dev = d;
    first = d->log ? d->log->next : 0;
    mgmt_callback_register(&chunk);
    mgmt_callback_register(&reset);
}
static bool stored(void) { /* a minute of its own, and it can be read. Not just the count: that also moves on when the log is erased */
    lp0_log_record_t r;
    return dev->log && dev->log->next != first && !lp0_log_get(dev->log, dev->log->next - 1, &r);
}
bool update_trial(void) {
    return !boot_is_img_confirmed();
}
void update_tick(uint32_t now, bool phone) {
    static bool kept;
    if (kept || now < KEEP_MS || !phone || !stored()) {
        return;
    }
    int e = boot_is_img_confirmed() ? 0 : boot_write_img_confirmed();
    if (e) {
        LOG_ERR("keep new firmware: %d", e);
        return;
    }
    kept = true;
}
#endif
