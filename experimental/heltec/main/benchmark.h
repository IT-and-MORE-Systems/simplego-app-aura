// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "internal.h"

#ifdef AURA_BAND_RAM
enum { CYCLES=1000, TILES=AURA_BAND_TILES };
#define BENCH_MAGIC "AUB2"
#define BENCH_REQUEST "DSP2"
#else
enum { CYCLES=40, TILES=3 };
#define BENCH_MAGIC "AUB1"
#define BENCH_REQUEST "DSP1"
#endif
enum { SCRUBBED=1u<<TILES, INTEGRITY=2u<<TILES, RECOVERED=4u<<TILES,
       ALL_CHECKS=(8u<<TILES)-1u };
typedef struct {
    uint8_t magic[4], challenge[8];
    uint32_t cycle, start_us, dsp_us[TILES], stop_us;
    uint32_t before, largest_before, active, largest_active, minimum, after, largest_after;
    uint32_t stack_free, checks, cycle_us, generate_us, status;
    aura_frame_t frames[TILES];
    uint32_t crc;
} bench_record_t;
_Static_assert(sizeof(bench_record_t)==(TILES==6 ? 1852 : 964), "benchmark wire layout");
bool bench_cycle(bench_record_t *r, const uint8_t challenge[8], uint32_t cycle);
