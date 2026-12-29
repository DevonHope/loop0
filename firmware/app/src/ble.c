#include "app.h"
#include <am_mcu_apollo.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/services/bas.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/reboot.h>
LOG_MODULE_REGISTER(ble, LOG_LEVEL_INF);
#define ENC(...) BT_UUID_128_ENCODE(__VA_ARGS__) /* lets the generated id expand first */
static lp0_dev_t *dev;
static struct k_mutex *mtx;
static struct bt_conn *conn; /* the radio thread sets and clears it: others take it with held() and give it back */
static struct k_spinlock conn_lock;
static struct bt_conn *held(void) {
    k_spinlock_key_t k = k_spin_lock(&conn_lock);
    struct bt_conn *c = conn ? bt_conn_ref(conn) : NULL;
    k_spin_unlock(&conn_lock, k);
    return c;
}
static struct bt_conn *swap(struct bt_conn *c) {
    k_spinlock_key_t k = k_spin_lock(&conn_lock);
    struct bt_conn *old = conn;
    conn = c;
    k_spin_unlock(&conn_lock, k);
    return old;
}
static struct k_work_delayable adv_work, late_work;
/* 1 = no phone can find the band and none is connected. So from the start, and whenever a link ends, until it advertises */
static atomic_t lost = 1;
/* The phone has gone, or listens no more. Only code that holds the main lock may end a download, so this is just a note to it */
static atomic_t gone;
static void hang_up(void) {
    if (atomic_cas(&gone, 1, 0)) {
        dev->stream = 0;
        dev->log_left = 0;
        dev->raw_left = 0;
    }
}
/* Zephyr makes the caller wait, up to 30 s, when no send buffer is free. That would stall the sensors and trip the
 * 4 s watchdog. So we count frames on their way and never ask for a buffer that may not be there. */
static atomic_t flying;
#define FLY_MAX (CONFIG_BT_ATT_TX_COUNT - 3) /* spare: heart-rate, battery and the reply to a write */
#define FLY_BULK (FLY_MAX - 3)               /* downloads leave room for live data and replies */
BUILD_ASSERT(FLY_BULK >= 2, "raise CONFIG_BT_ATT_TX_COUNT");
/* An iPhone turns down a request outside these limits (Apple QA1931, 2017). Intervals in 1.25 ms, timeout in 10 ms */
#define IV_MIN CONFIG_BT_PERIPHERAL_PREF_MIN_INT
#define IV_MAX CONFIG_BT_PERIPHERAL_PREF_MAX_INT
#define GAP_MS (IV_MAX * 5 / 4 * (CONFIG_BT_PERIPHERAL_PREF_LATENCY + 1)) /* longest silence */
#define TIMEOUT_MS (CONFIG_BT_PERIPHERAL_PREF_TIMEOUT * 10)
BUILD_ASSERT(IV_MIN >= 12 && IV_MIN % 12 == 0 && IV_MIN + 12 <= IV_MAX, "interval");
BUILD_ASSERT(CONFIG_BT_PERIPHERAL_PREF_LATENCY <= 30 && GAP_MS <= 2000, "skips too much");
BUILD_ASSERT(TIMEOUT_MS >= 2000 && TIMEOUT_MS <= 6000 && GAP_MS * 3 < TIMEOUT_MS, "timeout");
#ifdef CONFIG_MCUMGR_TRANSPORT_BT_CONN_PARAM_CONTROL /* the faster link during an update, update.conf: the same limits */
#define UP(x) CONFIG_MCUMGR_TRANSPORT_BT_CONN_PARAM_CONTROL_##x
BUILD_ASSERT(UP(MIN_INT) >= 12 && UP(MIN_INT) % 12 == 0 && UP(MIN_INT) + 12 <= UP(MAX_INT), "interval of an update");
BUILD_ASSERT(UP(LATENCY) == 0 && UP(TIMEOUT) >= 200 && UP(TIMEOUT) <= 600 && UP(MAX_INT) * 15 / 4 < UP(TIMEOUT) * 10, "timeout of an update");
#endif
static void sent(struct bt_conn *c, void *u) {
    ARG_UNUSED(c);
    ARG_UNUSED(u);
    if (atomic_dec(&flying) <= 0) {
        atomic_set(&flying, 0);
    }
}
static const struct bt_uuid_128 u_svc = BT_UUID_INIT_128(ENC(LP0_UUID_SERVICE)),
                                u_cmd = BT_UUID_INIT_128(ENC(LP0_UUID_COMMAND)),
                                u_evt = BT_UUID_INIT_128(ENC(LP0_UUID_EVENT));
static void notify(const struct bt_gatt_attr *a, const void *b, size_t n);
static void refuse(uint8_t cmd, uint8_t seq);
#define ECG_FRAME (5 + 2 * 32) /* a block of 32 values */
static ssize_t on_cmd(struct bt_conn *c, const struct bt_gatt_attr *a, const void *b, uint16_t n,
                      uint16_t off, uint8_t fl) {
    ARG_UNUSED(a);
    ARG_UNUSED(fl);
    if (off) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
    }
    k_mutex_lock(mtx, K_FOREVER);
    hang_up(); /* what an earlier phone left behind, before this one's command */
    dev->now_ms = k_uptime_get_32();
    const uint8_t *f = b;
    if (n > 1 && f[0] == LP0_CMD_ECG_START && bt_gatt_get_mtu(c) - 3 < ECG_FRAME) {
        refuse(f[0], f[1]); /* not one block of it would arrive */
    } else {
        lp0_receive(dev, b, n);
    }
    k_mutex_unlock(mtx);
    return n;
}
static void ccc(const struct bt_gatt_attr *a, uint16_t v) {
    ARG_UNUSED(a);
    if (!v) {
        atomic_set(&gone, 1);
    }
}
/* health data: only a paired, encrypted phone may write or subscribe. The value has no read function, so nobody can read it either */
BT_GATT_SERVICE_DEFINE(svc, BT_GATT_PRIMARY_SERVICE(&u_svc),
                       BT_GATT_CHARACTERISTIC(&u_cmd.uuid, BT_GATT_CHRC_WRITE, BT_GATT_PERM_WRITE_ENCRYPT,
                                              NULL, on_cmd, NULL),
                       BT_GATT_CHARACTERISTIC(&u_evt.uuid, BT_GATT_CHRC_NOTIFY, BT_GATT_PERM_READ_ENCRYPT, NULL,
                                              NULL, NULL),
                       BT_GATT_CCC(ccc, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE_ENCRYPT));
static const struct bt_data ad[] = {BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
                                    BT_DATA_BYTES(BT_DATA_UUID128_ALL, ENC(LP0_UUID_SERVICE)),
                                    BT_DATA_BYTES(BT_DATA_UUID16_SOME, BT_UUID_16_ENCODE(BT_UUID_HRS_VAL))};
static const struct bt_data sd[] = {
    BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1)};
/* Starts in a row that the band made by itself, kept in a register that no reset clears (Apollo4 Plus registers, MCUCTRL SCRATCH1); a
 * flat battery does. The lowest byte for the radio, the next for the motion sensor's thread */
enum { RADIO, MOTION };
#define TRIES 0x4C500000u
static uint32_t tries(int who) {
    uint32_t v = MCUCTRL->SCRATCH1;
    return (v & 0xFFFF0000u) == TRIES ? v >> 8 * who & 0xFF : 0;
}
static void tries_set(int who, uint32_t n) {
    uint32_t other = tries(!who) << 8 * !who, mine = MIN(n, 0xFF) << 8 * who;
    MCUCTRL->SCRATCH1 = other | mine ? TRIES | other | mine : 0;
}
static void adv(struct k_work *w) {
    ARG_UNUSED(w);
    int e = bt_le_adv_start(BT_LE_ADV_PARAM(BT_LE_ADV_OPT_CONN, 1600, 1920, NULL), ad, ARRAY_SIZE(ad), sd,
                            ARRAY_SIZE(sd));
    if (e && e != -EALREADY) { /* a band that cannot be found is useless: keep trying */
        LOG_ERR("advertising %d", e);
        k_work_schedule(&adv_work, K_SECONDS(2));
    } else {
        atomic_set(&lost, 0);
        tries_set(RADIO, 0); /* it works: the next trouble is a new one */
    }
} /* about once a second */
/* There is one link. Somebody who connects and never encrypts would keep the owner's phone away for ever, so he is sent off.
 * A phone is stored: 30 s. Zephyr asks it to encrypt as soon as it is back (CONFIG_BT_GATT_AUTO_SEC_REQ), which takes a few packets,
 * and 30 s is what Bluetooth itself gives a stuck request (ATT, SMP). None is stored: 2 minutes. The app connects first and asks "Is
 * one light running down the bar?", for at most 50 s (pair.dart), and then the phone's own question to pair may stand for 60 s. */
#define KNOWN_S 30
#define NEW_S 120
static void late(struct k_work *w) {
    ARG_UNUSED(w);
    struct bt_conn *c = held();
    if (!c) {
        return;
    }
    if (bt_conn_get_security(c) < BT_SECURITY_L2) {
        int e = bt_conn_disconnect(c, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
        LOG_INF("link without encryption ended %d", e);
        if (e) {
            k_work_schedule(&late_work, K_SECONDS(2));
        }
    }
    bt_conn_unref(c);
}
static void count(const struct bt_bond_info *i, void *n) {
    ARG_UNUSED(i);
    ++*(int *)n;
}
static void up(struct bt_conn *c, uint8_t e) {
    if (!e) {
        atomic_set(&flying, 0);
        struct bt_conn *old = swap(bt_conn_ref(c));
        if (old) {
            bt_conn_unref(old);
        }
        atomic_set(&lost, 0);
        int phones = 0;
        bt_foreach_bond(BT_ID_DEFAULT, count, &phones);
        k_work_reschedule(&late_work, K_SECONDS(phones ? KNOWN_S : NEW_S));
    }
}
static void down(struct bt_conn *c, uint8_t r) {
    ARG_UNUSED(c);
    ARG_UNUSED(r);
    struct bt_conn *old = swap(NULL);
    if (old) {
        bt_conn_unref(old);
    }
    atomic_set(&gone, 1);
    atomic_set(&lost, 1);
}
static void recycled(void) {
    k_work_schedule(&adv_work, K_NO_WAIT);
}
BT_CONN_CB_DEFINE(cb) = {.connected = up, .disconnected = down, .recycled = recycled};
/* A full link drops it: the phone sees the gap in seq. An open one gets nothing: Zephyr itself would let the heart rate out there */
static void notify(const struct bt_gatt_attr *a, const void *b, size_t n) {
    struct bt_conn *c = held();
    if (!c) {
        return;
    }
    if (a && bt_conn_get_security(c) >= BT_SECURITY_L2 && atomic_get(&flying) < FLY_MAX) {
        struct bt_gatt_notify_params p = {.attr = a, .data = b, .len = (uint16_t)n, .func = sent};
        atomic_inc(&flying);
        if (bt_gatt_notify_cb(c, &p)) { /* not listening, or no longer there */
            sent(c, NULL);
        }
    }
    bt_conn_unref(c);
}
static void refuse(uint8_t cmd, uint8_t seq) {
    uint8_t f[6], st = LP0_ST_BUSY;
    notify(&svc.attrs[4], f, lp0_frame(f, cmd | LP0_REPLY, seq, &st, 1));
}
static size_t link_takes(void) { /* bytes in one frame. The phone picks it, some time after connecting. 0 = no phone */
    struct bt_conn *c = held();
    size_t n = c ? bt_gatt_get_mtu(c) - 3 : 0;
    if (c) {
        bt_conn_unref(c);
    }
    return n;
}
void ble_send(lp0_dev_t *d, const uint8_t *f, size_t n) {
    ARG_UNUSED(d);
    if ((f[0] & LP0_REPLY) && n > link_takes()) { /* Zephyr would drop it, and the phone wait for an answer that never comes */
        refuse(f[0] & (uint8_t)~LP0_REPLY, f[1]);
    } else {
        notify(&svc.attrs[4], f, n);
    }
}
bool ble_room(lp0_dev_t *d) {
    size_t n = link_takes();
    if (!n) {
        return false;
    }
    d->frame_max = (uint16_t)n;
    return atomic_get(&flying) < FLY_BULK;
}
static int level(void) { /* 0 = no phone, 1 = not encrypted yet, 2 = paired */
    struct bt_conn *c = held();
    int l = !c ? 0 : bt_conn_get_security(c) < BT_SECURITY_L2 ? 1 : 2;
    if (c) {
        bt_conn_unref(c);
    }
    return l;
}
bool ble_pairing(void) {
    return level() == 1;
}
bool ble_paired(void) {
    return level() == 2;
}
/* There is room for one phone only. Without this a lost phone, or a stranger's that was first, would own the band for ever */
bool ble_forget(void) {
    k_work_reschedule(&late_work, K_SECONDS(NEW_S)); /* whoever is connected right now is a new phone from here on */
    return bt_unpair(BT_ID_DEFAULT, NULL) == 0;
}
#define HUNG 0x4C510000u /* SCRATCH0: starts in a row in which the radio never answered */
/* A band that no phone can find for 30 s starts again, because the radio is only set up at the start. So does one whose motion sensor's
 * thread hangs for 30 s: nothing else brings it back. If that does not help it waits longer each time: every start costs the clock, and
 * the minutes until a phone sets it again have no date. */
static void revive(int who, bool bad) {
    static const uint32_t wait_s[] = {30, 10 * 60, 3600, 6 * 3600, 24 * 3600};
    static uint32_t since[2], good[2];
    uint32_t now = k_uptime_get_32(), n = MIN(tries(who), ARRAY_SIZE(wait_s) - 1);
    if (!bad) {
        since[who] = now;
        if (who == MOTION && now - good[who] > 10 * 60000 && n) { /* well for ten minutes: the next trouble is a new one */
            tries_set(who, 0);
        }
        return;
    }
    good[who] = now;
    if (now - since[who] < wait_s[n] * 1000) {
        return;
    }
    /* Not while something would be lost: a reading, an alarm that is set, or data half erased, which would come back. For a day at
     * most. New firmware on trial does not wait: this start is what brings the old one back */
    const lp0_raw_t *r = dev->raw;
    bool busy = (dev->safety && dev->safety->ecg_phase) || dev->spo2_on || dev->alarm_on || dev->alarm_at || lp0_alarms_next(dev) || (dev->log && dev->log->wipe) ||
                (r && (r->state == LP0_RAW_SCANNING || r->state == LP0_RAW_ERASING)) || power_quiet(now);
    if (busy && !update_trial() && now - since[who] < wait_s[n] * 1000 + 24 * 3600000u) {
        return;
    }
    LOG_ERR("%s: starting again, try %u", who == RADIO ? "no phone can find the band" : "the motion thread hangs", (unsigned)n + 1);
    tries_set(who, n + 1);
    MCUCTRL->SCRATCH0 = 0;
    if (dev->raw) {
        lp0_raw_flush(dev->raw);
    }
    power_leds(false); /* dark before the processor lets go of its pins */
    sys_reboot(SYS_REBOOT_COLD);
}
void ble_tick(void) {
    hang_up();
    revive(RADIO, atomic_get(&lost));
    revive(MOTION, imu_hung());
}
/* The standard heart rate service, for other apps and sports watches: paired phones only, CONFIG_BT_HRS_DEFAULT_PERM_RW_ENCRYPT */
void ble_standard(uint16_t bpm, uint8_t bat) {
    static uint8_t last = 255;
    if (bpm) { /* sent from here, not with bt_hrs_notify, so that it is counted and cannot block */
        const uint8_t b[2] = {0x06, bpm > 255 ? 255 : (uint8_t)bpm}; /* one byte, on the skin */
        notify(bt_gatt_find_by_uuid(NULL, 0, BT_UUID_HRS_MEASUREMENT), b, sizeof b);
    }
    if (bat != last && level() != 1 && atomic_get(&flying) < FLY_BULK) {
        bt_bas_set_battery_level(bat);
        last = bat;
    }
}
static void ready(int e) {
    MCUCTRL->SCRATCH0 = 0; /* the radio has answered, whatever it said */
    if (e) {
        LOG_ERR("radio %d", e);
        return;
    }
    /* Zephyr keeps the radio's address and the paired phone here, and does not advertise before they are loaded */
    e = settings_load();
    if (e) {
        LOG_ERR("saved pairing %d", e);
    }
    k_work_schedule(&adv_work, K_NO_WAIT);
}
/* Zephyr does not start the radio when the memory for its address and the paired phone cannot be used (bt_enable, hci_core.c). Better a
 * band that has to be paired again than one that nobody can reach: that memory is erased, once per start, and holds nothing else */
static void memory(void) {
    const struct flash_area *a;
    int e = settings_subsys_init();
    if (!e) {
        return;
    }
    LOG_ERR("memory for the pairing %d: erasing it", e);
    if (!flash_area_open(PARTITION_ID(storage_partition), &a)) {
        e = flash_area_erase(a, 0, a->fa_size);
        flash_area_close(a);
        if (!e) {
            e = settings_subsys_init();
        }
    }
    LOG_ERR("and now %d", e);
}
int ble_init(lp0_dev_t *d, struct k_mutex *l) {
    dev = d;
    mtx = l;
    k_work_init_delayable(&adv_work, adv);
    k_work_init_delayable(&late_work, late);
    memory();
    /* bt_enable waits for the radio chip, 1.2 s if all is well and up to a minute and a half if it never gets ready, and the watchdog
     * allows 4 s. A chip that opens and then says nothing is worse: Zephyr stops the whole processor after 10 s (BT_ASSERT in hci_core.c),
     * and the watchdog restarts it. So a start counts until ready() has been called. After three that never got there the band runs
     * without its radio: pulse and minutes go on, and revive() tries again */
    uint32_t n = MCUCTRL->SCRATCH0;
    n = (n & 0xFFFF0000u) == HUNG ? n & 0xFFFF : 0;
    if (n >= 3) {
        LOG_ERR("the radio hangs: going on without it");
        MCUCTRL->SCRATCH0 = 0;
        return -ETIMEDOUT;
    }
    MCUCTRL->SCRATCH0 = HUNG | (n + 1);
    dog_feed();
    int e = bt_enable(ready);
    if (e) {
        MCUCTRL->SCRATCH0 = 0;
    }
    return e;
}
