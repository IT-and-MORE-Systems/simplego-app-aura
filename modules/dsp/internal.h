// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "aura.h"

bool board_authorized(void);
bool bank_safe(void);
bool cancelled(void);
typedef struct { uint8_t channel; int8_t shift; } aura_tile_t;
static inline aura_tile_t band_tile(unsigned index, bool restricted)
{
    // Signed displacement in four-FFT-bin groups from the physical LO.
    static const aura_tile_t tiles[AURA_BAND_TILES] = {
        {1,-16}, {3,0}, {6,0}, {9,0}, {11,0}, {13,16}
    };
    if (index>=AURA_BAND_TILES) return (aura_tile_t){0,0};
    if (restricted && index==5) return (aura_tile_t){11,60};
    return tiles[index];
}
static inline uint32_t tile_center(aura_tile_t t)
{
    return (2407u+5u*t.channel)*1000000u + t.shift*156250;
}
aura_status_t burst(aura_tile_t tile, aura_frame_t *frame, aura_report_t *stats);
bool spectrum_tile(volatile const uint32_t *bank, aura_tile_t tile, uint32_t seq,
                   uint64_t trigger_us, uint32_t elapsed, aura_frame_t *frame);
void spectrum_init(void);
bool spectrum_scratch_clean(void);
bool spectrum_shutdown(void);
uint32_t aura_crc32(const uint8_t *p, unsigned n);
bool spectrum_process(volatile const uint32_t *bank, uint8_t channel, uint32_t seq,
                      uint64_t trigger_us, uint32_t elapsed, aura_frame_t *frame);
