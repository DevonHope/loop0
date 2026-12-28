/* What must happen before main: the watchdog, a free I2C bus, and the minute log's flash, which may be dead. */
#include "app.h"
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(start, LOG_LEVEL_INF);
static const struct device *const wdt = DEVICE_DT_GET(DT_ALIAS(watchdog0)), *const nor = DEVICE_DT_GET(DT_ALIAS(log_flash)),
                                  *const parts = DEVICE_DT_GET(DT_NODELABEL(i2c5));
static int dog = -1;
/* A hang longer than 4 s resets the chip; the GreenPAK watches from outside as well. Before the drivers of the other parts
 * start: one of them can hang too, on a part that does not answer */
static int dog_start(void) {
    struct wdt_timeout_cfg w = {.window = {0, 4000}, .flags = WDT_FLAG_RESET_SOC};
    dog = device_is_ready(wdt) ? wdt_install_timeout(wdt, &w) : -1;
    if (dog >= 0) {
        wdt_setup(wdt, 0);
    }
    return 0;
}
SYS_INIT(dog_start, POST_KERNEL, 0);
void dog_feed(void) {
    if (dog >= 0) {
        wdt_feed(wdt, dog);
    }
}
/* A reset in the middle of a reading can leave a part holding the data line down, and then every part on this bus is gone. Nine
 * clocks free it. After the bus driver, before the parts */
static int bus_free(void) {
    int e = device_is_ready(parts) ? i2c_recover_bus(parts) : -ENODEV;
    if (e) {
        LOG_ERR("I2C bus: %d", e);
    }
    return 0;
}
SYS_INIT(bus_free, POST_KERNEL, 60);
/* Zephyr's driver waits for "not busy" without end, and a dead chip or an open joint reads as busy for ever. So ask first, for
 * half a second (a sector takes 0.4 s at most, W25Q64JW), and start the driver only then. False = the band runs without its log */
bool nor_start(void) {
    static const struct spi_dt_spec bus = SPI_DT_SPEC_GET(DT_ALIAS(log_flash), SPI_OP_MODE_MASTER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB);
    if (device_is_ready(nor)) {
        return true;
    }
    for (int i = 0; i < 50; i++) {
        uint8_t ask = 0x05, busy = 1; /* status register 1, bit 0 */
        struct spi_buf t = {&ask, 1}, r[2] = {{NULL, 1}, {&busy, 1}};
        struct spi_buf_set ts = {&t, 1}, rs = {r, 2};
        if (spi_is_ready_dt(&bus) && !spi_transceive_dt(&bus, &ts, &rs) && !(busy & 1)) {
            return device_init(nor) == 0 && device_is_ready(nor);
        }
        k_msleep(10);
    }
    return false;
}
