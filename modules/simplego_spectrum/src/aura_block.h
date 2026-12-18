// SPDX-License-Identifier: AGPL-3.0-only
#ifndef SIMPLEGO_AURA_BLOCK_H
#define SIMPLEGO_AURA_BLOCK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AURA_BLOCK_HEADER 40u
#define AURA_BLOCK_MAX (AURA_BLOCK_HEADER + 4096u * 4u)

/* An internal borrowed view of one synthetic burst. See docs/BLOCK.md. */
typedef struct {
    uint32_t sequence;
    uint32_t generation;
    uint32_t center_hz;
    uint64_t timestamp_us;
    uint16_t samples;
    uint8_t gain;
    const uint8_t *iq;
} aura_block_t;

/* The input must remain stable and disjoint from out. The view borrows the
 * input payload on success. A rejected input clears the entire output view. */
bool aura_block_parse(const uint8_t *data, size_t length, aura_block_t *out);

#endif
