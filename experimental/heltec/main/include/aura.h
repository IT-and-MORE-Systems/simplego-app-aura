// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { AURA_PAIRS = 4096, AURA_BINS = 128, AURA_BYTES = 292 };
enum { AURA_RATE_HZ = 40000000, AURA_TILE_COUNT = 5 };
enum { AURA_BAND_TILES = 6 };
#define AURA_TILE_CHANNELS {1, 3, 6, 9, 11}
typedef struct { uint8_t bytes[AURA_BYTES]; } aura_frame_t;
typedef enum {
    AURA_OK, AURA_LOCKED, AURA_BUSY, AURA_MEMORY, AURA_SETUP, AURA_TUNE,
    AURA_TIMEOUT, AURA_INVALID, AURA_RESTORE, AURA_RELEASE, AURA_CANCELLED
} aura_status_t;
typedef struct {
    uint32_t free_internal, largest_internal, minimum_internal, stack_free_min;
} aura_memory_t;
typedef struct {
    aura_memory_t before, running, after;
    uint32_t setup_us, tune_us, capture_us, analysis_us, tile_us, release_us;
    uint32_t frames;
    aura_status_t cause;
    bool wifi_off, ble_idle, phy_free, cleanup_ok, fault_latched;
} aura_report_t;

// Single owner task, synchronous. Only request_stop is cross-task safe.
aura_status_t aura_start(void);
aura_status_t aura_next(uint8_t channel, aura_frame_t *frame);
// Explicit six-tile plan. Choose restricted=true before a session limited to
// channels 1..11. A failed tune always terminates that session.
aura_status_t aura_next_band(unsigned index, bool restricted, aura_frame_t *frame);
void aura_request_stop(void);
aura_status_t aura_stop(void);
aura_report_t aura_report(void);
