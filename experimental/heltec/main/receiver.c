// SPDX-License-Identifier: AGPL-3.0-only
/* Standalone bench owner derived from SimpleGo Aura Step 0. */
#include "internal.h"
#include <stdatomic.h>
#include <string.h>
#include "esp_bt.h"
#include "esp_chip_info.h"
#include "esp_private/esp_clk.h"
#include "esp_private/phy.h"
#include "soc/soc.h"
#include "sdkconfig.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_ESP_WIFI_NVS_ENABLED || CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE || \
    CONFIG_ESP_PHY_ENABLE_CERT_TEST || CONFIG_ESP_PHY_DEBUG || !CONFIG_BT_CONTROLLER_ONLY || !CONFIG_BTDM_CTRL_MODE_BLE_ONLY || \
    CONFIG_ESP_WIFI_CSI_ENABLED || CONFIG_HEAP_ABORT_WHEN_ALLOCATION_FAILS || CONFIG_ESP_WIFI_SOFTAP_SUPPORT || \
    CONFIG_LOG_MAXIMUM_LEVEL || !CONFIG_ESP_COREDUMP_ENABLE_TO_NONE || \
    !CONFIG_ESP_SYSTEM_PANIC_SILENT_REBOOT || !CONFIG_BOOTLOADER_LOG_LEVEL_NONE || \
    !CONFIG_ESP_INT_WDT || !CONFIG_ESP_TASK_WDT_EN
#error "Use the isolated diagnostic settings"
#endif

typedef struct {
    bool initialized, started, rx_requested, loop;
} driver_t;

static bool boot_null(driver_t *d)
{
    /* A low-memory refusal before the SDK has to calibrate. This cannot
     * guarantee that opaque vendor code never runs out of memory. */
    unsigned caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    if (heap_caps_get_free_size(caps) < 98304u ||
        heap_caps_get_largest_free_block(caps) < 32768u) return false;
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0;
    if (esp_wifi_init(&cfg) != ESP_OK) return false;
    d->initialized = true;
    if (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
        esp_wifi_set_mode(WIFI_MODE_NULL) != ESP_OK ||
        esp_wifi_start() != ESP_OK) return false;
    d->started = true;
    wifi_mode_t mode = WIFI_MODE_MAX;
    bool enabled = true;
    return esp_wifi_get_mode(&mode) == ESP_OK && mode == WIFI_MODE_NULL &&
           esp_wifi_get_promiscuous(&enabled) == ESP_OK && !enabled;
}

static bool passive(driver_t *d)
{
    /* NULL mode powers the receiver on demand. No packet callback exists.
     * Abort setup if the driver will not keep the zero class filter. */
    wifi_promiscuous_filter_t filter = { .filter_mask = 0 };
    if (esp_wifi_set_ps(WIFI_PS_NONE) != ESP_OK ||
        esp_wifi_set_promiscuous_filter(&filter) != ESP_OK) return false;
    d->rx_requested = true;
    filter.filter_mask = UINT32_MAX;
    bool enabled = false;
    return esp_wifi_set_promiscuous(true) == ESP_OK &&
           esp_wifi_get_promiscuous(&enabled) == ESP_OK && enabled &&
           esp_wifi_get_promiscuous_filter(&filter) == ESP_OK && !filter.filter_mask;
}

static aura_report_t report;
static bool tune(uint8_t wanted)
{
    uint8_t actual = 0;
    wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
#ifdef AURA_TRIAL
    wifi_country_t country = {0};
    if (wanted != 13 || esp_wifi_get_country(&country) != ESP_OK ||
        !country.schan || wanted < country.schan || wanted >= country.schan + country.nchan)
        return false;
    if (!report.frames)
#endif
    {
        if (esp_wifi_set_channel(wanted, WIFI_SECOND_CHAN_NONE) != ESP_OK) return false;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return esp_wifi_get_channel(&actual, &second) == ESP_OK &&
           actual == wanted && second == WIFI_SECOND_CHAN_NONE;
}

static bool release(driver_t *d)
{
    bool ok = true;
    if (d->rx_requested) {
        bool enabled = true;
        if (esp_wifi_set_promiscuous(false) != ESP_OK ||
            esp_wifi_get_promiscuous(&enabled) != ESP_OK || enabled) ok = false;
    }
    if (d->started && esp_wifi_stop() != ESP_OK) ok = false;
    if (d->initialized && esp_wifi_deinit() != ESP_OK) return false;

    return ok;
}


static driver_t driver;
static TaskHandle_t owner;
static atomic_bool cancel;

void aura_request_stop(void)
{
    atomic_store(&cancel, true);
}

bool cancelled(void)
{
    return atomic_load(&cancel);
}

aura_report_t aura_report(void)
{
    return report;
}

static aura_memory_t memory(void)
{
    unsigned caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    return (aura_memory_t){
        heap_caps_get_free_size(caps), heap_caps_get_largest_free_block(caps),
        heap_caps_get_minimum_free_size(caps), uxTaskGetStackHighWaterMark(NULL)
    };
}

static bool ble_idle(void)
{
    return esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_IDLE;
}

static bool wifi_off(void)
{
    wifi_mode_t m = WIFI_MODE_MAX;
    return esp_wifi_get_mode(&m) == ESP_ERR_WIFI_NOT_INIT;
}

static bool exclusive(void)
{
    wifi_mode_t mode = WIFI_MODE_MAX;
    bool enabled = false;
    wifi_promiscuous_filter_t filter = { .filter_mask = UINT32_MAX };
    return ble_idle() && phy_get_modem_flag() == PHY_MODEM_WIFI &&
           esp_wifi_get_mode(&mode) == ESP_OK && mode == WIFI_MODE_NULL &&
           esp_wifi_get_promiscuous(&enabled) == ESP_OK && enabled &&
           esp_wifi_get_promiscuous_filter(&filter) == ESP_OK && filter.filter_mask == 0;
}

static aura_status_t finish(aura_status_t cause)
{
    int64_t t = esp_timer_get_time();
    report.cause = cause;
    bool clean = release(&driver);
    if (!spectrum_shutdown()) clean = false;
    if (driver.loop && esp_event_loop_delete_default() != ESP_OK) clean = false;
    report.wifi_off = wifi_off();
    report.ble_idle = ble_idle();
    report.phy_free = phy_get_modem_flag() == 0;
    report.release_us = (uint32_t)(esp_timer_get_time() - t);
    report.after = memory();
    report.cleanup_ok = clean && report.wifi_off && report.ble_idle && report.phy_free &&
                        cause != AURA_RESTORE && cause != AURA_BUSY;
    report.fault_latched = !report.cleanup_ok;
    owner = NULL;
    return report.fault_latched ? AURA_RELEASE : cause;
}

aura_status_t aura_stop(void)
{
    if (!owner) return report.fault_latched ? AURA_RELEASE : AURA_OK;
    if (owner != xTaskGetCurrentTaskHandle()) return AURA_BUSY;
    return finish(AURA_OK);
}

aura_status_t aura_start(void)
{
    if (!board_authorized()) {
        report = (aura_report_t){ .cause = AURA_LOCKED };
        return AURA_LOCKED;
    }
    if (report.fault_latched) return AURA_RELEASE;
    if (owner) return AURA_BUSY;
    esp_chip_info_t chip = {0};
    esp_chip_info(&chip);
    if (chip.model != CHIP_ESP32 || chip.revision != 100 || esp_clk_xtal_freq() != 40000000)
        return AURA_LOCKED;
    report = (aura_report_t){ .cause = AURA_BUSY };
    if (!wifi_off() || !ble_idle() || phy_get_modem_flag()) return AURA_BUSY;
    if (!bank_safe()) { report.cause = AURA_MEMORY; return AURA_MEMORY; }
    int64_t t = esp_timer_get_time();
    atomic_store(&cancel, false);
    owner = xTaskGetCurrentTaskHandle();
    driver = (driver_t){0};
    report = (aura_report_t){ .before = memory() };
    if (report.before.free_internal < 98304u || report.before.largest_internal < 32768u)
        return finish(AURA_MEMORY);
    spectrum_init();
    if (esp_event_loop_create_default() != ESP_OK) return finish(AURA_SETUP);
    driver.loop = true;
    if (cancelled()) return finish(AURA_CANCELLED);
    if (!boot_null(&driver)) return finish(AURA_SETUP);
    if (cancelled()) return finish(AURA_CANCELLED);
    if (!ble_idle() || !passive(&driver) || !exclusive()) return finish(AURA_SETUP);
    report.running = memory();
    report.setup_us = (uint32_t)(esp_timer_get_time() - t);
    return cancelled() ? finish(AURA_CANCELLED) : AURA_OK;
}

// Classic ESP32 ROM names verified in IDF 6.1.1 esp32.rom.ld.
// No private retuning, TX enable, loopback or RF test library calls.
extern void rom_pbus_workmode(void);
extern void rom_pbus_xpd_tx_off(void);
extern void rom_pbus_xpd_rx_on(int);
#define RX_GAIN 0x3ff5c02cu
#define MANUAL_GAIN (1u << 23)

static aura_status_t acquire(aura_tile_t tile, aura_frame_t *frame)
{
    if (REG_READ(RX_GAIN) & MANUAL_GAIN) return AURA_SETUP;
    rom_pbus_workmode();
    rom_pbus_xpd_tx_off();
    rom_pbus_xpd_rx_on(1);
    REG_CLR_BIT(RX_GAIN, MANUAL_GAIN);
    if ((REG_READ(RX_GAIN) & MANUAL_GAIN) || !exclusive()) return AURA_BUSY;
    if (cancelled()) return AURA_CANCELLED;
    return burst(tile, frame, &report);
}

static aura_status_t next_tile(aura_tile_t tile, aura_frame_t *frame)
{
    if (frame) memset(frame, 0, sizeof *frame);
    if (!owner || owner != xTaskGetCurrentTaskHandle()) return AURA_BUSY;
    if (!frame || !tile.channel) return finish(AURA_INVALID);
    if (cancelled()) return finish(AURA_CANCELLED);
    if (!exclusive()) return finish(AURA_BUSY);
    int64_t t = esp_timer_get_time();
    report.capture_us = report.analysis_us = report.tile_us = 0;
    bool tuned = tune(tile.channel);
    report.tune_us = (uint32_t)(esp_timer_get_time() - t);
    if (!tuned) return finish(AURA_TUNE);
    if (cancelled()) return finish(AURA_CANCELLED);
    if (!exclusive()) return finish(AURA_BUSY);
    aura_status_t rc = acquire(tile, frame);
    report.tile_us = (uint32_t)(esp_timer_get_time() - t);
    report.running = memory();
    if (rc == AURA_OK && !exclusive()) rc = AURA_BUSY;
    if (rc == AURA_OK && cancelled()) rc = AURA_CANCELLED;
    if (rc != AURA_OK) {
        memset(frame, 0, sizeof *frame);
        return finish(rc);
    }
    ++report.frames;
    return AURA_OK;
}

aura_status_t aura_next(uint8_t channel, aura_frame_t *frame)
{
    static const uint8_t channels[] = AURA_TILE_CHANNELS;
    bool supported=false;
#ifdef AURA_TRIAL
    supported = channel == 13;
#endif
    for (size_t j=0; j<sizeof channels; ++j) supported |= channels[j]==channel;
    return next_tile((aura_tile_t){supported ? channel : 0,0},frame);
}

aura_status_t aura_next_band(unsigned index, bool restricted, aura_frame_t *frame)
{
    return next_tile(band_tile(index,restricted),frame);
}
