// SPDX-License-Identifier: AGPL-3.0-only
/* Adapted from SimpleGo Aura Step 0. Only aggregate values leave this unit. */
#include "internal.h"
#include <stddef.h>
#include "sdkconfig.h"
#include "esp_idf_version.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "heap_memory_layout.h"
#include "soc/soc.h"

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(6,1,1)
#error "Recheck the memory map against ESP-IDF 6.1.1"
#endif
#if !CONFIG_FREERTOS_UNICORE || CONFIG_PM_ENABLE || CONFIG_SPIRAM
#error "This diagnostic needs a fixed-clock single CPU and internal RAM"
#endif

#if CONFIG_XTAL_FREQ != 40 || CONFIG_ESP_REV_MIN_FULL != 100 || CONFIG_ESP32_TRAX || CONFIG_ESP32_IRAM_AS_8BIT_ACCESSIBLE_MEMORY
#error "Require Heltec V1 revision 1.0 minimum with 40 MHz crystal and no trace or flexible IRAM"
#endif
#if !CONFIG_IDF_TARGET_ESP32 || CONFIG_ESP32_MEMMAP_TRACEMEM || \
    CONFIG_ESP_SYSTEM_ESP32_SRAM1_REGION_AS_IRAM
#error "Use the isolated Heltec V1 memory layout"
#endif
#include "esp_rom_sys.h"
#include "esp_private/phy.h"
#include "soc/dport_reg.h"
#include "soc/dport_access.h"

/* Classic ESP32 only. IDF lists pools 8 and 7 in reverse IRAM order.
 * The capture engine uses the two pools together. See README.md. */
#define BANK_START 0x3ffe8000u
#define BANK_END   0x3fff8000u
#define CODE_ALIAS 0x400a8000u
#define OWNER_REG  DPORT_IRAM_DRAM_AHB_SEL_REG
#define OWNER_MASK DPORT_MAC_DUMP_MODE_M
#define OWNER_RX   (3u << DPORT_MAC_DUMP_MODE_S)
#define CONTROL    0x60033d90u
#define COMPLETED  0x60033d94u
#define PACKING    0x60033dc4u
#define ADC_GATE   0x3ff460a0u
#define ADC_MASK   (3u << 8)
// Exact read/modify/write field in ESP32 ROM 0x40003594, both local ROM ELFs.
#define RX_CLOCK   0x600060a0u
#define CLOCK_MASK 0xc000u
extern void rom_set_rxclk_en(int);
_Static_assert(OWNER_REG == 0x3ff000a8u && OWNER_MASK == 0x60u, "ESP32 memory selection");

SOC_RESERVE_MEMORY_REGION(BANK_START, BANK_END, sgsa_dump);
enum { BANK_WORDS = (BANK_END - BANK_START) / sizeof(uint32_t),
       LIMIT_US = 1500, DONE = 1u << 18, TRIGGER = 1u << 19,
       /* ESPARGOS 3ab3b65, ESP32 rate code 1 -> clock 2, source 0.
        * The dump selector is independent of the crystal setting. */
       DUMP_CLOCK = 2, RATE_40 = ((DUMP_CLOCK == 2) << 15) | ((DUMP_CLOCK == 0) << 16),
       LANES = 0x03020100u };
_Static_assert(AURA_RATE_HZ == 40000000 && RATE_40 == 0x8000 && AURA_PAIRS == 4096,
               "AUR1 source 0, nominal 40 MS/s, 102.4 us of samples");
_Static_assert(AURA_PAIRS + 4u <= 16384u && BANK_WORDS >= 16384u, "snapshot bounds");

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static bool overlaps(uintptr_t start, uintptr_t end, uintptr_t base)
{
    return start < base + (BANK_END - BANK_START) && end > base;
}

typedef struct { bool seen, unsafe; } layout_t;

static bool inspect(walker_heap_into_t h, walker_block_info_t block, void *arg)
{
    (void)block;
    layout_t *l = arg;
    l->seen = true;
    if (h.start >= h.end || overlaps(h.start, h.end, BANK_START) ||
        overlaps(h.start, h.end, CODE_ALIAS)) l->unsafe = true;
    return false; /* one range per heap suffices */
}

bool bank_safe(void)
{
    layout_t l = {0};
    heap_caps_walk_all(inspect, &l);
    uintptr_t here = (uintptr_t)&l;
    return l.seen && !l.unsafe && !overlaps(here, here + sizeof l, BANK_START) &&
           !overlaps(here, here + sizeof l, CODE_ALIAS);
}

/* No variable address, count, source, rate or clock-control input. */
static bool owner_matches(uint32_t expected)
{
    return (DPORT_REG_READ(OWNER_REG) & OWNER_MASK) == (expected & OWNER_MASK);
}

static uint32_t guard_word(unsigned i)
{
    /* Treat exact sentinel collisions as invalid captures. */
    return 0xe9b60000u | i;
}

static bool check_burst(volatile const uint32_t *bank)
{
    uint32_t previous = bank[0] & 0x000fffffu;
    unsigned changes = 0;
    for (unsigned i = 0; i < AURA_PAIRS; ++i) {
        uint32_t word = bank[i];
        if (word == guard_word(i)) return false;
        uint32_t pair = word & 0x000fffffu;
        changes += pair != previous;
        previous = pair;
    }
    return changes >= AURA_PAIRS / 16u;
}

static bool clear_bank(volatile uint32_t *bank)
{
    for (unsigned i = 0; i < BANK_WORDS; ++i) bank[i] = 0;
    uint32_t residue = 0;
    for (unsigned i = 0; i < BANK_WORDS; ++i) residue |= bank[i];
    return residue == 0;
}

aura_status_t burst(aura_tile_t tile, aura_frame_t *frame, aura_report_t *stats)
{
    if (!board_authorized()) return AURA_LOCKED;
    if (!bank_safe()) return AURA_MEMORY;
    volatile uint32_t *bank = (volatile uint32_t *)(uintptr_t)BANK_START;
    if (!owner_matches(0) || (REG_READ(CONTROL) & ~(uint32_t)DONE)) return AURA_BUSY;
    for (unsigned i = 0; i < BANK_WORDS; ++i) bank[i] = guard_word(i);

    /* A sole lab owner, all heaps excluded. Do not access bank contents
     * during this transaction. Give a stalled timer an independent bound. */
    portENTER_CRITICAL(&lock);
    uint32_t owner = DPORT_REG_READ(OWNER_REG);
    uint32_t lanes = REG_READ(PACKING);
    uint32_t adc = DPORT_REG_READ(ADC_GATE) & ADC_MASK;
    uint32_t clock = REG_READ(RX_CLOCK) & CLOCK_MASK;
    bool ready = !(owner & OWNER_MASK) && !(REG_READ(CONTROL) & ~(uint32_t)DONE) &&
                 !cancelled() && phy_get_modem_flag() == PHY_MODEM_WIFI;
    bool done = false, restored = true;
    unsigned completed = 0;
    int64_t duration = 0, trigger = 0;
    if (ready) {
        REG_WRITE(CONTROL, 0);
        rom_set_rxclk_en(1);
        esp_rom_delay_us(10);
        /* Limit the converter clock override to the two ADC gate bits.
         * All non-owned fields survive both entry and cleanup. */
        DPORT_REG_WRITE(ADC_GATE, DPORT_REG_READ(ADC_GATE) | ADC_MASK);
        esp_rom_delay_us(2);
        DPORT_REG_WRITE(OWNER_REG, owner | OWNER_RX);
        REG_WRITE(PACKING, LANES);
        ready = owner_matches(OWNER_RX) && !(REG_READ(CONTROL) & DONE) &&
                REG_READ(PACKING) == LANES && (REG_READ(RX_CLOCK) & CLOCK_MASK) == CLOCK_MASK &&
                (DPORT_REG_READ(ADC_GATE) & ADC_MASK) == ADC_MASK;
        if (ready) {
            uint32_t arm = 0x80000000u | RATE_40 | AURA_PAIRS;
            REG_WRITE(CONTROL, arm);
            trigger = esp_timer_get_time();
            REG_WRITE(CONTROL, arm | TRIGGER);
            REG_WRITE(CONTROL, arm);
            for (unsigned spin = 0; spin < 32768u; ++spin) {
                done = (REG_READ(CONTROL) & DONE) != 0;
                duration = esp_timer_get_time() - trigger;
                if (cancelled() || done || duration < 0 || duration >= LIMIT_US) break;
            }
            if (done) completed = REG_READ(COMPLETED) & 0x7fffu;
        }
        REG_WRITE(CONTROL, 0);
        esp_rom_delay_us(10);
        if (REG_READ(CONTROL) & ~(uint32_t)DONE) {
            // A live writer must never be remapped to the CPU.
            portEXIT_CRITICAL(&lock);
            return AURA_RESTORE;
        }
        DPORT_REG_WRITE(OWNER_REG, owner);
        REG_WRITE(PACKING, lanes);
        uint32_t gate = DPORT_REG_READ(ADC_GATE);
        DPORT_REG_WRITE(ADC_GATE, (gate & ~ADC_MASK) | adc);
        REG_WRITE(RX_CLOCK, (REG_READ(RX_CLOCK) & ~CLOCK_MASK) | clock);
        restored = DPORT_REG_READ(OWNER_REG) == owner && REG_READ(PACKING) == lanes &&
                   (REG_READ(RX_CLOCK) & CLOCK_MASK) == clock &&
                   !(REG_READ(CONTROL) & ~(uint32_t)DONE) &&
                   (DPORT_REG_READ(ADC_GATE) & ADC_MASK) == adc;
    }
    portEXIT_CRITICAL(&lock);

    /* Never try to erase a bank if the CPU cannot safely own it. This
     * exceptional hardware fault latches the image until a cold restart. */
    if (!owner_matches(0) || (REG_READ(CONTROL) & ~(uint32_t)DONE)) return AURA_RESTORE;
    // Any overwrite outside the requested slice invalidates ownership,
    // even on timeout, partial completion or concurrent cancellation.
    for (unsigned i = AURA_PAIRS; i < BANK_WORDS; ++i)
        if (bank[i] != guard_word(i)) { restored = false; break; }
    bool timely = done && duration > 0 && duration < LIMIT_US;
    bool valid = timely && completed == AURA_PAIRS && check_burst(bank);
    stats->capture_us = duration > 0 ? (uint32_t)duration : 0;
    if (valid && restored && !cancelled()) {
        int64_t t = esp_timer_get_time();
        valid = spectrum_tile(bank, tile, stats->frames, trigger, duration, frame);
        stats->analysis_us = (uint32_t)(esp_timer_get_time() - t);
    }
    if (!clear_bank(bank) || !restored) return AURA_RESTORE;
    if (cancelled()) return AURA_CANCELLED;
    if (!ready) return AURA_BUSY;
    if (!timely) return AURA_TIMEOUT;
    return valid ? AURA_OK : AURA_INVALID;
}
