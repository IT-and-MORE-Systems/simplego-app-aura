// SPDX-License-Identifier: AGPL-3.0-only
// In-process host fixture. No driver, device handles or external inputs.
#pragma once
#include "internal.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#define CONFIG_FREERTOS_UNICORE 1
#define CONFIG_XTAL_FREQ 40
#define CONFIG_ESP_REV_MIN_FULL 100
#define CHIP_ESP32 1
typedef struct { int model, revision; } esp_chip_info_t;
static esp_chip_info_t identity={CHIP_ESP32,100};
static int xtal=40000000;
static void esp_chip_info(esp_chip_info_t *out) { *out=identity; }
static int esp_clk_xtal_freq(void) { return xtal; }
#define CONFIG_IDF_TARGET_ESP32 1
#define CONFIG_BT_CONTROLLER_ONLY 1
#define CONFIG_BTDM_CTRL_MODE_BLE_ONLY 1
#define CONFIG_ESP_COREDUMP_ENABLE_TO_NONE 1
#define CONFIG_ESP_SYSTEM_PANIC_SILENT_REBOOT 1
#define CONFIG_BOOTLOADER_LOG_LEVEL_NONE 1
#define CONFIG_ESP_INT_WDT 1
#define CONFIG_ESP_TASK_WDT_EN 1
#define ESP_IDF_VERSION_VAL(a,b,c) 611
#define ESP_IDF_VERSION 611
#define SOC_RESERVE_MEMORY_REGION(a,b,c)
#define DPORT_IRAM_DRAM_AHB_SEL_REG 0x3ff000a8u
#define DPORT_MAC_DUMP_MODE_M 0x60u
#define DPORT_MAC_DUMP_MODE_S 5
#define ESP_OK 0
#define ESP_ERR_WIFI_NOT_INIT 2
#define WIFI_INIT_CONFIG_DEFAULT() {1}
#define WIFI_MODE_NULL 0
#define WIFI_MODE_MAX 4
#define WIFI_PS_NONE 0
#define WIFI_STORAGE_RAM 1
#define WIFI_SECOND_CHAN_NONE 0
#define ESP_BT_CONTROLLER_STATUS_IDLE 0
#define PHY_MODEM_WIFI 1
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
#define portMUX_INITIALIZER_UNLOCKED 0
typedef void *TaskHandle_t;
typedef int wifi_mode_t, wifi_second_chan_t, portMUX_TYPE, walker_block_info_t;
typedef struct { uint32_t filter_mask; } wifi_promiscuous_filter_t;
typedef struct { int nvs_enable; } wifi_init_config_t;
typedef struct { uintptr_t start, end; } walker_heap_into_t;

static bool wifi, started, enabled, loop_up, ble, bad_heap, low, lock_held;
static int phy, reads_wifi, reads_ble, calls, channel_set, prepare_order;
static uint32_t mock_bank[16384], regs[6], filter_mask;
static int64_t now = 0x100000000ll;
enum fault { GOOD, TIMEOUT, SHORT_COUNT, TAIL, CLIP, CANCEL, STUCK, TUNE_ERROR,
             WIFI_STALE, BLE_STALE, PHY_STALE, RELEASE_ERROR, GAIN, PASSIVE_ERROR,
             NO_CHANGE, MISSED, CLOCK_STUCK, NO_TICK, LOST_PHY, INIT_ERROR };
static enum fault fault;
static unsigned tone = 42;
static bool dc_only;
#define xTaskGetCurrentTaskHandle() ((TaskHandle_t)&now)
#define uxTaskGetStackHighWaterMark(t) 6000
#define pdMS_TO_TICKS(t) (t)
#define vTaskDelay(t) (now += (t)*1000)
#define esp_rom_delay_us(t) (now += (t))
#define portENTER_CRITICAL(p) do { assert(!lock_held); lock_held = true; ++*(p); } while (0)
#define portEXIT_CRITICAL(p) do { assert(lock_held); lock_held = false; --*(p); } while (0)
static int64_t esp_timer_get_time(void) { return fault == NO_TICK ? now : ++now; }
static unsigned heap_caps_get_free_size(unsigned c) { assert(c==3); return low ? 96000 : 150000; }
static unsigned heap_caps_get_largest_free_block(unsigned c) { return 60000 + c; }
static unsigned heap_caps_get_minimum_free_size(unsigned c) { return 100000 + c; }
static void heap_caps_walk_all(bool (*fn)(walker_heap_into_t,int,void*), void *data)
{
    fn((walker_heap_into_t){0x3ffb0000u,0x3ffb8000u},0,data);
    if (bad_heap) fn((walker_heap_into_t){0x400a8000u,0x400a9000u},0,data);
}
static int esp_wifi_get_mode(int *m) { ++reads_wifi; *m = 0; return wifi ? 0 : ESP_ERR_WIFI_NOT_INIT; }
static int esp_bt_controller_get_status(void) { ++reads_ble; return ble; }
static int phy_get_modem_flag(void) { return phy; }
static int esp_event_loop_create_default(void) { assert(!loop_up); loop_up=true; return 0; }
static int esp_event_loop_delete_default(void) { assert(loop_up); loop_up=false; return 0; }
static int esp_wifi_init(wifi_init_config_t *c)
{
    ++calls;
    assert(!c->nvs_enable && !wifi && !ble && loop_up);
    if (fault == INIT_ERROR) return 1;
    wifi=true;
    return 0;
}
static int esp_wifi_set_storage(int s) { return s!=1; }
static int esp_wifi_set_mode(int m) { return m!=0; }
static int esp_wifi_start(void) { started=true; return 0; }
static int esp_wifi_set_ps(int p) { return p!=0; }
static int esp_wifi_set_promiscuous_filter(wifi_promiscuous_filter_t *f)
{ filter_mask=f->filter_mask; return filter_mask!=0; }
static int esp_wifi_get_promiscuous_filter(wifi_promiscuous_filter_t *f)
{ f->filter_mask=filter_mask; return 0; }
static int esp_wifi_get_promiscuous(bool *b) { *b=enabled; return 0; }
static int esp_wifi_set_promiscuous(bool b)
{
    assert(started);
    enabled=b;
    phy=b;
    return b && fault == PASSIVE_ERROR;
}
static int esp_wifi_set_channel(int c, int second)
{
    assert(!second && enabled);
    channel_set=c;
    return fault == TUNE_ERROR;
}
static int esp_wifi_get_channel(uint8_t *c,int *s) { *c=channel_set; *s=0; return 0; }
static int esp_wifi_stop(void) { assert(!enabled); started=false; return fault == RELEASE_ERROR; }
static int esp_wifi_deinit(void)
{
    assert(!started);
    wifi=fault==WIFI_STALE;
    ble=fault==BLE_STALE;
    phy=fault==PHY_STALE;
    return 0;
}
void rom_pbus_workmode(void) { assert(phy==1 && !ble && enabled); prepare_order=1; }
void rom_pbus_xpd_tx_off(void) { assert(prepare_order++==1); }
void rom_pbus_xpd_rx_on(int a) { assert(a==1 && prepare_order++==2); if (fault==LOST_PHY) phy=3; }
void rom_set_rxclk_en(int a) { assert(a==1 && prepare_order++==3); regs[4]|=0xc000u; }

static unsigned index_for(uint32_t address)
{
    switch (address) {
    case 0x3ff000a8u: return 0;
    case 0x60033d90u: return 1;
    case 0x60033d94u: return 2;
    case 0x60033dc4u: return 3;
    case 0x3ff460a0u: return 4;
    case 0x600060a0u: return 4;
    case 0x3ff5c02cu: return 5;
    default: assert(false); return 0;
    }
}
#define REG_READ(a) regs[index_for(a)]
#define REG_CLR_BIT(a,m) (REG_READ(a) &= ~(m))
#define DPORT_REG_READ(a) REG_READ(a)
#define DPORT_REG_WRITE(a,v) (REG_READ(a)=(v))
#define REG_WRITE(a,v) mock_write(index_for(a),v)

static uint32_t sample(unsigned j)
{
    double phase = 6.283185307179586 * (j%1024) * tone / 1024;
    int a = dc_only ? 0 : 40*(1+(int)(j/1024));
    int i = 13 + (int)lround(a*cos(phase)), q = -33 + (int)lround(a*sin(phase));
    return ((unsigned)i & 1023u) | (((unsigned)q & 1023u)<<10) | 0x34000000u;
}

static void mock_write(unsigned r, uint32_t v)
{
    assert(lock_held);
    if (r==4 && fault==CLOCK_STUCK) return;
    if (r==1 && !v && fault==STUCK && (regs[1] >> 31)) return;
    bool falling = r==1 && (regs[1] & (1u<<19)) && !(v & (1u<<19));
    regs[r]=v;
    if (!falling) return;
    assert(prepare_order==4 && v==0x80009000u && (regs[0]&0x60)==0x60);
    assert(regs[3]==0x03020100u && (regs[4]&0xc300u)==0xc300u);
    if (fault==TIMEOUT || fault==NO_TICK) return;
    if (fault==CANCEL) aura_request_stop();
    for (unsigned j=0;j<4096;++j) {
        if (fault==MISSED && j==23) continue;
        mock_bank[j]=sample(fault==NO_CHANGE ? 0 : j);
    }
    if (fault==TAIL) mock_bank[4096]=0;
    if (fault==CLIP) mock_bank[3300]=512;
    regs[2]=fault==SHORT_COUNT ? 4095 : 4096;
    regs[1]|=1u<<18;
    now+=102;
}
