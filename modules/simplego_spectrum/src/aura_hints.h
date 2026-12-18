// SPDX-License-Identifier: AGPL-3.0-only
#ifndef SIMPLEGO_AURA_HINTS_H
#define SIMPLEGO_AURA_HINTS_H
#include "simplego_spectrum.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { AURA_OBSERVATIONS = 8, AURA_LEVELS = 1461 };

/* All state and scratch belong to one broker-backed analysis context. */
typedef struct {
    uint16_t levels[AURA_LEVELS];
    struct { uint32_t hot, valid; } occupancy[SGSA_MAX_CHANNELS + 1][AURA_OBSERVATIONS];
    uint8_t peaks[SGSA_MAX_BINS], elevated[SGSA_MAX_BINS];
    uint8_t busy[SGSA_MAX_CHANNELS], broad, count, cursor;
    uint32_t start_hz;
    size_t bins;
    bool comparing, limited;
} aura_hints_t;

void aura_hints_reset(aura_hints_t *state);
/* Nonoverlapping objects. Reset between sessions, references or discontinuities. */
bool aura_hints_adjusted(aura_hints_t *, uint32_t, size_t, const int16_t *,
                         const int16_t *, sgsa_metrics_t *, int8_t);
bool aura_hints_update(aura_hints_t *state, uint32_t start_hz, size_t bins,
                       const int16_t *current, const int16_t *baseline, sgsa_metrics_t *out);
#endif
