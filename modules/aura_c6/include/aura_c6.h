// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { AURA_C6_FRAME_BYTES=292, AURA_C6_TILES=6 };
typedef struct { uint8_t bytes[AURA_C6_FRAME_BYTES]; } aura_c6_frame_t;
typedef enum { AURA_C6_FULL, AURA_C6_RESTRICTED } aura_c6_plan_t;
typedef enum {
    AURA_C6_OK, AURA_C6_BUSY, AURA_C6_IDLE, AURA_C6_INVALID,
    AURA_C6_CANCELLED, AURA_C6_INPUT, AURA_C6_DSP, AURA_C6_CLEANUP, AURA_C6_MEMORY
} aura_c6_status_t;

// One serialized owner. This build provides synthetic input only.
aura_c6_status_t aura_c6_start(aura_c6_plan_t plan);
#ifndef AURA_C6_SINGLE_BANK
#define AURA_C6_SINGLE_BANK 0
#endif
#if AURA_C6_SINGLE_BANK != 0 && AURA_C6_SINGLE_BANK != 1
#error "Invalid offline bank count"
#endif
enum { AURA_C6_DSP_BYTES=10756, AURA_C6_MODEL_BYTES=AURA_C6_SINGLE_BANK ? 131072 : 262144 };
// Fresh, disjoint, aligned writable storage or NULL. Pin until release.
// release consumes the exact original grant only on true. Never reenter.
typedef struct {
    void *user;
    void *(*claim)(void *user, size_t bytes);
    bool (*release)(void *user, void *grant, size_t bytes);
} aura_c6_memory_t;
aura_c6_status_t aura_c6_start_owned(aura_c6_plan_t plan,const aura_c6_memory_t *owner);
// For a brokered session the grant must remain pinned throughout each phase.
// Verify the exact grant without touching it. Any lost proof is permanent.
typedef bool (*aura_c6_access_t)(void *user,void *grant,size_t bytes);
aura_c6_status_t aura_c6_start_checked(aura_c6_plan_t plan,const aura_c6_memory_t *owner,
                                       aura_c6_access_t access);
// Pull one magnitude frame. Supply strictly increasing local timestamps in us.
// On error discard the whole partial sweep. No frame is retained by the module.
aura_c6_status_t aura_c6_result(uint64_t timestamp_us, aura_c6_frame_t *out);
// Idempotent. Cleanup failure permanently inhibits further processing.
aura_c6_status_t aura_c6_stop(void);
// The only operation allowed concurrently with a running owner.
void aura_c6_request_stop(void);

#ifdef __cplusplus
}
#endif
