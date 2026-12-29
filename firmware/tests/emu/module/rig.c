/* The band's firmware in QEMU: what the processor's own hardware does on a real band. The parts around the processor (sensors, memories,
 * chargers, the radio's inside) live in ../host.c, another program on the computer. Every transfer goes there and back while the made-up
 * processor stands still, so the models cost no time in here and keep their state over a reset, as real parts do.
 * Real in this build: Zephyr's kernel, its drivers for the parts, its Bluetooth host, its NVS and settings, and all of the band's code. */
#include "app.h"
#include <am_mcu_apollo.h>
#include <string.h>
#include <stdio.h>
#include <cmsis_core.h>
#include <zephyr/arch/arm/nmi.h>
#include <zephyr/arch/common/semihost.h>
#include <zephyr/bluetooth/buf.h>
#include <zephyr/drivers/bluetooth.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_utils.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/spi.h>
#ifdef CONFIG_SPI_RTIO
void spi_rtio_iodev_default_submit(const struct device *dev, struct rtio_iodev_sqe *iodev_sqe);
#endif
#include <zephyr/drivers/watchdog.h>
#include <zephyr/drivers/timer/system_timer.h>
#include <zephyr/fatal.h>
#include <zephyr/init.h>
#include <zephyr/linker/linker-defs.h>
#include <zephyr/pm/pm.h>
/* ---- memory that no reset clears */
#define ALIVE 0x52494721u
__noinit struct rig_regs rig_regs;
static __noinit struct {
    uint32_t magic, resets, us_was;
    uint64_t us;
    long out, in;
    char why[600]; /* told at the next start */
} keep;
/* ---- the wire to host.c */
#define MOST 4500
struct ask { char kind; uint8_t dev; uint16_t first, tx, rx; uint32_t us[2]; uint8_t d[MOST]; } __packed;
struct answer { int32_t rc; uint32_t flags; uint8_t d[MOST]; } __packed;
#define F_RADIO 1  /* a packet from the radio waits */
#define F_PACK 2   /* on the charger pack */
#define F_TAP 4    /* the motion chip pulls its wire */
#define F_STAT 8   /* say how you are */
#define F_STACKS 16
static struct ask q;
static struct answer r;
static uint32_t inputs;
static atomic_t tapped, stat, stacks;
static struct k_sem radio;
static bool radio_open;
#define COUNTER (*(volatile uint32_t *)0x40028018)
#define PRESCALE (*(volatile uint32_t *)0x4002801C)
static uint64_t micros(void) { /* since the band got its battery. The counter starts again at a reset */
    uint32_t c = COUNTER;
    keep.us += (uint32_t)(c - keep.us_was);
    keep.us_was = c;
    return keep.us;
}
static int rpc(char kind, uint8_t dev, size_t first, size_t tx, void *rx, size_t rn) { /* q.d is filled, interrupts are locked */
    uint64_t t = micros();
    q.kind = kind, q.dev = dev, q.first = first, q.tx = tx, q.rx = rn, q.us[0] = (uint32_t)t, q.us[1] = t >> 32;
    if (semihost_write(keep.out, &q, offsetof(struct ask, d) + tx)) {
        semihost_exec((enum semihost_instr)0x18, (void *)0x20026);
    }
    for (size_t n = 0, all = offsetof(struct answer, d) + rn; n < all;) {
        long g = semihost_read(keep.in, (uint8_t *)&r + n, all - n);
        if (g <= 0) {
            semihost_exec((enum semihost_instr)0x18, (void *)0x20026); /* the other side has gone */
        }
        n += g;
    }
    if (rx) {
        memcpy(rx, r.d, rn);
    }
    inputs = r.flags;
    if (r.flags & F_RADIO && radio_open) {
        k_sem_give(&radio);
    }
    if (r.flags & F_TAP) {
        atomic_set(&tapped, 1);
    }
    if (r.flags & F_STAT) {
        atomic_set(&stat, 1);
    }
    if (r.flags & F_STACKS) {
        atomic_set(&stacks, 1);
    }
    return r.rc;
}
static void tell(const char *f, ...) {
    unsigned k = irq_lock();
    va_list a;
    va_start(a, f);
    int n = vsnprintf((char *)q.d, 400, f, a);
    va_end(a);
    rpc('L', 0, 0, MIN(n, 399), NULL, 0);
    irq_unlock(k);
}
static int plug(void) {
    PRESCALE = 24; /* 25 MHz: a count is a microsecond */
    bool fresh = keep.magic != ALIVE;
    if (fresh) {
        memset(&keep, 0, sizeof keep);
        rig_regs.SCRATCH0 = 0xDEADBEEF, rig_regs.SCRATCH1 = 0x12345678; /* rubbish */
        char name[] = "ask", back[] = "answer";
        keep.out = semihost_open(name, SEMIHOST_OPEN_WB);
        keep.in = semihost_open(back, SEMIHOST_OPEN_RB);
        keep.magic = ALIVE;
        q.d[0] = 0;
        rpc('B', 1, 0, 0, NULL, 0);
        /* the last 16 KB hold the pairing. host.c says what was in there when the battery came */
        for (uint32_t a = 0; a < 0x4000; a += 2048) {
            rpc('M', a / 2048, 0, 0, (void *)(0x1fc000 + a), 2048);
        }
    } else {
        keep.us_was = 0;
        keep.resets++;
        rpc('B', 0, 0, 0, NULL, 0);
        tell("RESET %u, because: %s", keep.resets, keep.why[0] ? keep.why : "asked for by the program");
    }
    keep.why[0] = 0;
    return 0;
}
SYS_INIT(plug, EARLY, 0);
/* ---- who hangs */
static void blame(const char *what, uint32_t pc, uint32_t lr, const uint32_t *sp) {
    int n = snprintf(keep.why, sizeof keep.why, "%s, thread %s, pc %x lr %x", what, _current && _current->name[0] ? _current->name : "?", pc, lr);
    for (int i = 0, k = 0; i < 160 && k < 24 && (uintptr_t)(sp + i) < 0x20060000; i++) { /* whatever looks like a place in the program */
        if (sp[i] & 1 && sp[i] > (uintptr_t)__text_region_start && sp[i] < (uintptr_t)__text_region_end) {
            n += snprintf(keep.why + n, sizeof keep.why - n, " %x", sp[i]), k++;
        }
    }
    micros();
}
static void bite(void) {
    const uint32_t *f = (const uint32_t *)__get_PSP();
    blame("the watchdog", f[6], f[5], f + 8);
    NVIC_SystemReset();
}
void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf) { /* as Zephyr's own: stops for ever, and the watchdog comes */
    char s[24];
    (void)irq_lock();
    snprintf(s, sizeof s, "fatal %u", reason);
    if (esf) {
        blame(s, esf->basic.pc, esf->basic.lr, (const uint32_t *)__get_PSP());
    } else {
        blame(s, 0, 0, (const uint32_t *)__get_PSP());
    }
    tell("FATAL %s", keep.why);
    for (;;) {
    }
}
/* ---- watchdog: ARM's own in QEMU. Its first alarm is an interrupt that nothing can hold off */
#define DOG ((volatile uint32_t *)0x40008000)
static uint32_t dog_ms;
static int64_t dog_last, dog_gap; /* the longest time without a feed so far, ms */
static int dog_setup(const struct device *d, uint8_t o) {
    z_arm_nmi_set_handler(bite);
    DOG[0xC00 / 4] = 0x1ACCE551;
    DOG[0] = dog_ms * 25000;
    DOG[2] = 1;
    dog_last = k_uptime_get();
    return 0;
}
static int dog_off(const struct device *d) { return -EPERM; }
static int dog_timeout(const struct device *d, const struct wdt_timeout_cfg *c) { return dog_ms = c->window.max, 0; }
static int dog_kick(const struct device *d, int ch) {
    int64_t t = k_uptime_get();
    dog_gap = MAX(dog_gap, t - dog_last);
    dog_last = t;
    return DOG[3] = 1, 0;
}
static DEVICE_API(wdt, dog_api) = {.setup = dog_setup, .disable = dog_off, .install_timeout = dog_timeout, .feed = dog_kick};
DEVICE_DT_DEFINE(DT_NODELABEL(wdt0), NULL, NULL, NULL, NULL, PRE_KERNEL_1, CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &dog_api);
/* ---- pins */
struct pins { struct gpio_driver_data common; uint32_t out; sys_slist_t cb; };
struct pins_cfg { struct gpio_driver_config common; uint8_t bank; };
static uint32_t level(const struct device *d) {
    uint32_t v = ((struct pins *)d->data)->out;
    if (((const struct pins_cfg *)d->config)->bank == 1) { /* the charger's "power good" is low on the pack */
        v = (v & ~BIT(19)) | (inputs & F_PACK ? 0 : BIT(19));
    }
    return v;
}
static int pins_put(const struct device *d, uint32_t mask, uint32_t v) {
    struct pins *p = d->data;
    unsigned k = irq_lock();
    uint32_t was = p->out;
    p->out = (was & ~mask) | (v & mask);
    if (p->out != was) {
        memcpy(q.d, &p->out, 4);
        rpc('G', ((const struct pins_cfg *)d->config)->bank, 0, 4, NULL, 0);
    }
    irq_unlock(k);
    return 0;
}
static int pins_configure(const struct device *d, gpio_pin_t pin, gpio_flags_t f) {
    return f & GPIO_OUTPUT_INIT_HIGH ? pins_put(d, BIT(pin), BIT(pin)) : f & GPIO_OUTPUT_INIT_LOW ? pins_put(d, BIT(pin), 0) : 0;
}
static int pins_get(const struct device *d, uint32_t *v) { return *v = level(d), 0; }
static int pins_set(const struct device *d, uint32_t m) { return pins_put(d, m, m); }
static int pins_clear(const struct device *d, uint32_t m) { return pins_put(d, m, 0); }
static int pins_toggle(const struct device *d, uint32_t m) { return pins_put(d, m, ~((struct pins *)d->data)->out); }
static int pins_irq(const struct device *d, gpio_pin_t p, enum gpio_int_mode m, enum gpio_int_trig t) { return 0; }
static int pins_cb(const struct device *d, struct gpio_callback *c, bool set) { return gpio_manage_callback(&((struct pins *)d->data)->cb, c, set); }
static DEVICE_API(gpio, pins_api) = {.pin_configure = pins_configure, .port_get_raw = pins_get, .port_set_masked_raw = pins_put, .port_set_bits_raw = pins_set,
    .port_clear_bits_raw = pins_clear, .port_toggle_bits = pins_toggle, .pin_interrupt_configure = pins_irq, .manage_callback = pins_cb};
#define PINS(n) \
    static struct pins n##_d; \
    static const struct pins_cfg n##_c = {{.port_pin_mask = 0xFFFFFFFF}, DT_PROP(DT_NODELABEL(n), bank)}; \
    DEVICE_DT_DEFINE(DT_NODELABEL(n), NULL, NULL, &n##_d, &n##_c, PRE_KERNEL_1, CONFIG_GPIO_INIT_PRIORITY, &pins_api)
PINS(gpio0_31); PINS(gpio32_63); PINS(gpio64_95);
/* ---- SPI. As Ambiq's driver without DMA: the calling thread itself waits until the last bit is out */
struct bus { struct k_sem free; };
static int bus_init(const struct device *d) { return k_sem_init(&((struct bus *)d->data)->free, 1, 1); }
/* A chip listens only while its own select pin is down, and Zephyr moves that pin only if the settings say so (spi_context.h) */
static bool selected(const struct device *d, const struct spi_config *c) {
    static const struct { const struct device *bus; struct gpio_dt_spec cs; } at[] = {
        {DEVICE_DT_GET(DT_NODELABEL(spi0)), GPIO_DT_SPEC_GET(DT_NODELABEL(spi0), cs_gpios)}, {DEVICE_DT_GET(DT_NODELABEL(spi1)), GPIO_DT_SPEC_GET(DT_NODELABEL(spi1), cs_gpios)},
        {DEVICE_DT_GET(DT_NODELABEL(spi2)), GPIO_DT_SPEC_GET(DT_NODELABEL(spi2), cs_gpios)}, {DEVICE_DT_GET(DT_NODELABEL(spi6)), GPIO_DT_SPEC_GET(DT_NODELABEL(spi6), cs_gpios)}};
    for (size_t i = 0; i < ARRAY_SIZE(at); i++) {
        if (at[i].bus == d) {
            return spi_cs_is_gpio(c) && c->cs.gpio.port == at[i].cs.port && c->cs.gpio.pin == at[i].cs.pin && c->cs.gpio.dt_flags == at[i].cs.dt_flags;
        }
    }
    return false;
}
static int spi_go(const struct device *d, const struct spi_config *c, const struct spi_buf_set *t, const struct spi_buf_set *rs) {
    struct bus *b = d->data;
    if (!selected(d, c)) {
        for (size_t i = 0; rs && i < rs->count; i++) {
            if (rs->buffers[i].buf) {
                memset(rs->buffers[i].buf, 0xFF, rs->buffers[i].len);
            }
        }
        return 0;
    }
    size_t tn = 0, rn = 0;
    k_sem_take(&b->free, K_FOREVER);
    unsigned k = irq_lock();
    for (size_t i = 0; t && i < t->count; i++) {
        __ASSERT(tn + t->buffers[i].len <= MOST, "too long for the rig");
        if (t->buffers[i].buf) {
            memcpy(q.d + tn, t->buffers[i].buf, t->buffers[i].len);
        } else {
            memset(q.d + tn, 0, t->buffers[i].len);
        }
        tn += t->buffers[i].len;
    }
    for (size_t i = 0; rs && i < rs->count; i++) {
        rn += rs->buffers[i].len;
    }
    int e = rpc('S', (uint8_t)(uintptr_t)d->config, t && t->count ? t->buffers[0].len : 0, tn, NULL, rn);
    for (size_t i = 0, at = 0; rs && i < rs->count; at += rs->buffers[i++].len) {
        if (rs->buffers[i].buf) {
            memcpy(rs->buffers[i].buf, r.d + at, rs->buffers[i].len);
        }
    }
    irq_unlock(k);
    k_busy_wait((uint32_t)(MAX(tn, rn) * 8000000ull / (c->frequency ? c->frequency : 8000000)) + 1);
    k_sem_give(&b->free);
    return e;
}
static int spi_free(const struct device *d, const struct spi_config *c) { return 0; }
static DEVICE_API(spi, spi_api) = {.transceive = spi_go, .iodev_submit = spi_rtio_iodev_default_submit, .release = spi_free};
#define DT_DRV_COMPAT rig_spi
#define SPIS(n) \
    static struct bus spi_d##n; \
    SPI_DEVICE_DT_INST_DEFINE(n, bus_init, NULL, &spi_d##n, (void *)DT_INST_PROP(n, iom), POST_KERNEL, CONFIG_SPI_INIT_PRIORITY, &spi_api);
DT_INST_FOREACH_STATUS_OKAY(SPIS)
#undef DT_DRV_COMPAT
/* ---- I2C. A part that holds the clock down: Ambiq's library waits 0.5 s for the data and 0.5 s for the end, without letting anybody
 * else run (am_hal_iom_blocking_transfer, AM_HAL_IOM_MAX_BLOCKING_WAIT) */
static int i2c_conf(const struct device *d, uint32_t c) { return 0; }
static int i2c_go(const struct device *d, struct i2c_msg *m, uint8_t n, uint16_t a) {
    struct bus *b = d->data;
    int e = 0;
    k_sem_take(&b->free, K_FOREVER);
    for (int i = 0; i < n && !e; i++) {
        unsigned k = irq_lock();
        size_t tn = 0, rn = 0;
        void *to = NULL;
        for (; i < n && !(m[i].flags & I2C_MSG_READ); i++) {
            memcpy(q.d + tn, m[i].buf, m[i].len);
            tn += m[i].len;
        }
        if (i < n) {
            to = m[i].buf, rn = m[i].len;
        }
        e = rpc('I', a, 0, tn, to, rn);
        irq_unlock(k);
        k_busy_wait(e == -ETIMEDOUT ? (rn ? 1000000 : 500000) : (tn + rn + 1) * 23);
        e = e ? -EIO : 0;
    }
    k_sem_give(&b->free);
    return e;
}
static int i2c_free(const struct device *d) {
    k_busy_wait(100); /* nine clocks at 100 kHz */
    unsigned k = irq_lock();
    int e = rpc('R', 0, 0, 0, NULL, 0);
    irq_unlock(k);
    return e;
}
static DEVICE_API(i2c, i2c_api) = {.configure = i2c_conf, .transfer = i2c_go, .recover_bus = i2c_free,
#ifdef CONFIG_I2C_RTIO
                                   .iodev_submit = i2c_iodev_submit_fallback,
#endif
};
static struct bus i2c_d;
I2C_DEVICE_DT_DEFINE(DT_NODELABEL(i2c5), bus_init, NULL, &i2c_d, NULL, POST_KERNEL, CONFIG_I2C_INIT_PRIORITY, &i2c_api);
/* ---- the processor's own memory, where the pairing is kept: MRAM, written in 16 bytes, no need to erase */
#define MRAM 0x18000
#define MRAM_SIZE 0x1e8000
static const struct flash_parameters mram_p = {.write_block_size = 16, .erase_value = 0xFF, .caps = {.no_explicit_erase = true}};
static bool mram_ok(off_t a, size_t n) { return a >= 0 && a < MRAM_SIZE && MRAM_SIZE - a >= n; }
static int mram_read(const struct device *d, off_t a, void *b, size_t n) { return mram_ok(a, n) ? memcpy(b, (void *)(MRAM + a), n), 0 : -EINVAL; }
static int mram_fails(void) {
    unsigned k = irq_lock();
    int e = rpc('F', 0, 0, 0, NULL, 0);
    irq_unlock(k);
    return e;
}
static int mram_write(const struct device *d, off_t a, const void *b, size_t n) {
    return !mram_ok(a, n) || a % 16 || n % 16 ? -EINVAL : mram_fails() ? -EIO : (memcpy((void *)(MRAM + a), b, n), 0);
}
static int mram_erase(const struct device *d, off_t a, size_t n) {
    return !mram_ok(a, n) || a % 2048 || n % 2048 ? -EINVAL : mram_fails() ? -EIO : (memset((void *)(MRAM + a), 0xFF, n), 0);
}
static const struct flash_parameters *mram_params(const struct device *d) { return &mram_p; }
static int mram_size(const struct device *d, uint64_t *s) { return *s = MRAM_SIZE, 0; }
static const struct flash_pages_layout mram_l = {MRAM_SIZE / 2048, 2048};
static void mram_layout(const struct device *d, const struct flash_pages_layout **l, size_t *n) { *l = &mram_l, *n = 1; }
static DEVICE_API(flash, mram_api) = {.read = mram_read, .write = mram_write, .erase = mram_erase, .get_parameters = mram_params, .get_size = mram_size, .page_layout = mram_layout};
DEVICE_DT_DEFINE(DT_NODELABEL(flash), NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_FLASH_INIT_PRIORITY, &mram_api);
/* ---- the radio's hardware side. Threads and waits like drivers/bluetooth/hci/hci_ambiq.c */
static K_KERNEL_STACK_DEFINE(radio_stack, CONFIG_BT_DRV_RX_STACK_SIZE);
static struct k_thread radio_thread;
static void radio_rx(void *a, void *b, void *c) {
    static uint8_t p[300];
    for (;;) {
        k_sem_take(&radio, K_FOREVER);
        for (;;) {
            unsigned k = irq_lock();
            int n = rpc('E', 0, 0, 0, p, 300);
            irq_unlock(k);
            if (n <= 0) {
                break;
            }
            struct net_buf *u = p[0] == BT_HCI_H4_EVT ? bt_buf_get_evt(p[1], false, K_NO_WAIT) : bt_buf_get_rx(BT_BUF_ACL_IN, K_NO_WAIT);
            if (!u) {
                tell("radio: no room for a packet, lost");
                continue;
            }
            net_buf_add_mem(u, p + 1, n - 1);
            bt_hci_recv(a, u);
        }
    }
}
static int radio_start(const struct device *d) {
    unsigned k = irq_lock();
    int ms = rpc('O', 0, 0, 0, NULL, 0); /* how long the chip takes to get ready. Negative: it never does */
    irq_unlock(k);
    k_msleep(ms < 0 ? -ms : ms);
    if (ms < 0) {
        return -EIO;
    }
    k_sem_init(&radio, 0, 1);
    radio_open = true;
    k_thread_create(&radio_thread, radio_stack, K_KERNEL_STACK_SIZEOF(radio_stack), radio_rx, (void *)d, NULL, NULL, K_PRIO_COOP(CONFIG_BT_DRIVER_RX_HIGH_PRIO), 0, K_NO_WAIT);
    k_thread_name_set(&radio_thread, "radio_rx");
    return 0;
}
static int radio_send(const struct device *d, struct net_buf *b) {
    unsigned k = irq_lock();
    memcpy(q.d, b->data, b->len);
    rpc('H', 0, 0, b->len, NULL, 0);
    irq_unlock(k);
    net_buf_unref(b);
    return 0;
}
static DEVICE_API(bt_hci, radio_api) = {.open = radio_start, .send = radio_send};
static struct bt_hci_driver_data radio_d;
static const struct bt_hci_driver_config radio_c;
DEVICE_DT_DEFINE(DT_NODELABEL(bt_hci_apollo), NULL, NULL, &radio_d, &radio_c, POST_KERNEL, CONFIG_BT_HCI_INIT_PRIORITY, &radio_api);
/* ---- what only the real chip has */
uint32_t am_hal_pwrctrl_sram_config(am_hal_pwrctrl_sram_memcfg_t *c) { return 0; }
void pm_state_set(enum pm_state s, uint8_t sub) { __WFI(); }
void pm_state_exit_post_ops(enum pm_state s, uint8_t sub) { irq_unlock(0); }
/* ---- how the band is */
static struct { uint32_t turns, moves, lights, longest; int64_t was; } life;
extern struct z_thread_stack_element z_interrupt_stacks[][K_KERNEL_STACK_LEN(CONFIG_ISR_STACK_SIZE)];
static void each(const struct k_thread *t, void *u) {
    size_t left = 0;
    k_thread_stack_space_get(t, &left);
    tell("stack %s size %u left %u", t->name[0] ? t->name : "?", (unsigned)t->stack_info.size, (unsigned)left);
}
static void look(struct k_timer *t) { /* a hundred times a second, in an interrupt */
    unsigned k = irq_lock();
    rpc('P', 0, 0, 0, NULL, 0);
    irq_unlock(k);
    if (atomic_cas(&tapped, 1, 0)) {
        const struct device *d = DEVICE_DT_GET(DT_NODELABEL(gpio64_95));
        gpio_fire_callbacks(&((struct pins *)d->data)->cb, d, BIT(2));
    }
    if (atomic_cas(&stat, 1, 0)) {
        tell("alive: up %lld ms, turns %u, longest gap %u ms, motion %u, light %u", k_uptime_get(), life.turns, life.longest, life.moves, life.lights);
        life.longest = 0;
    }
    if (atomic_cas(&stacks, 1, 0)) {
        const uint8_t *s = (const uint8_t *)z_interrupt_stacks[0];
        size_t n = 0;
        while (n < CONFIG_ISR_STACK_SIZE && s[n] == 0xAA) {
            n++;
        }
        tell("stack interrupts size %u left %u", CONFIG_ISR_STACK_SIZE, (unsigned)n);
        k_thread_foreach_unlocked(each, NULL);
    }
}
static K_TIMER_DEFINE(eye, look, NULL);
static int eye_opens(void) { return k_timer_start(&eye, K_MSEC(10), K_MSEC(10)), 0; }
SYS_INIT(eye_opens, POST_KERNEL, 1);
#if CONFIG_RIG_CLOCK_S
/* Weeks in a moment, while the band runs: from 10 s on, in hops of at most 20 days (no 32-bit difference of its own turns over in one) */
static void hop(void *a, void *b, void *c) {
    int64_t left = CONFIG_RIG_CLOCK_S * 1024ll;
    for (k_msleep(10000); left > 0; k_msleep(2000)) {
        int32_t n = (int32_t)MIN(left, 20 * 86400 * 1024);
        k_timer_stop(&eye);
        unsigned k = irq_lock();
        sys_clock_announce(n);
        irq_unlock(k);
        left -= n;
        k_timer_start(&eye, K_MSEC(10), K_MSEC(10));
        tell("the clock jumps, up %lld ms", k_uptime_get());
    }
}
K_THREAD_DEFINE(hopper, 1024, hop, NULL, NULL, NULL, K_PRIO_COOP(2), 0, 0);
#endif

#ifdef CONFIG_TRACING_USER
static uint64_t began;
void sys_trace_sys_init_enter_user(const struct init_entry *e, int l) { began = micros(); }
void sys_trace_sys_init_exit_user(const struct init_entry *e, int l, int result) {
    static const char *const name[] = {"EARLY", "PRE_KERNEL_1", "PRE_KERNEL_2", "POST_KERNEL", "APPLICATION"};
    uint32_t us = (uint32_t)(micros() - began);
    if (l >= 1) {
        tell("init %s %s%x %u us result %d", l < 5 ? name[l] : "?", e->dev ? e->dev->name : "code ", e->dev ? 0 : (unsigned)(uintptr_t)e->init_fn, us, result);
    }
}
#endif
/* ---- the band's own calls */
static uint64_t t0;
#define TIMED(T, f) \
    T __real_##f(void); \
    T __wrap_##f(void) { \
        uint64_t t = micros(); \
        T e = __real_##f(); \
        tell(#f " took %u ms: %d", (unsigned)((micros() - t) / 1000), (int)(intptr_t)e); \
        return e; \
    }
TIMED(bool, nor_start)
TIMED(lp0_raw_t *, raw_init)
TIMED(int, afe_init)
int __real_power_init(void);
int __wrap_power_init(void) {
    t0 = micros();
    tell("main starts, up %lld ms, longest without a feed %lld", k_uptime_get(), MAX(dog_gap, k_uptime_get() - dog_last));
    return __real_power_init();
}
int __real_ble_init(lp0_dev_t *d, struct k_mutex *l);
int __wrap_ble_init(lp0_dev_t *d, struct k_mutex *l) {
    uint64_t t = micros();
    tell("ble_init, log %d, raw log %d", d->log != NULL, d->raw != NULL);
    int e = __real_ble_init(d, l);
    tell("ble_init took %u ms: %d", (unsigned)((micros() - t) / 1000), e);
    return e;
}
void __real_ble_tick(void);
void __wrap_ble_tick(void) {
    int64_t now = k_uptime_get();
    if (!life.turns++) {
        tell("the main loop runs, up %lld ms", now);
    } else {
        life.longest = MAX(life.longest, (uint32_t)(now - life.was));
    }
    life.was = now;
    __real_ble_tick();
}
bool __real_imu_take(float g[3]);
bool __wrap_imu_take(float g[3]) {
    bool any = __real_imu_take(g);
    if (any && !life.moves++) {
        tell("first motion %d %d %d mg, up %lld ms", (int)(g[0] * 1000), (int)(g[1] * 1000), (int)(g[2] * 1000), k_uptime_get());
    }
    return any;
}
int __real_afe_ppg(float *g);
int __wrap_afe_ppg(float *g) {
    int e = __real_afe_ppg(g);
    if (!e && !life.lights++) {
        tell("first light %d, up %lld ms", (int)*g, k_uptime_get());
    }
    return e;
}
