// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "aura_source.h"
#include "aura_bank.h"
#ifdef __cplusplus
extern "C" {
#endif

// The P4 and CP registries are independent. Reserve the same ID in both.
#define AURA_CP_ROUTE UINT32_C(0x41555331)
enum { AURA_CP_WORKER_STACK=6144, AURA_CP_SEND_STACK=4096 };
typedef enum {
    ACP_OFF, ACP_IDLE, ACP_STARTING, ACP_ACTIVE, ACP_DRAINING, ACP_QUARANTINED
} aura_cp_state_t;
typedef enum {
    ACP_NONE, ACP_CANCEL, ACP_OPEN_FAILED, ACP_WATCHDOG, ACP_REJECTED,
    ACP_OVERFLOW, ACP_MALFORMED, ACP_SEND_FAILED, ACP_CLEANUP_FAILED,
    ACP_BLOCKED_MEMORY
} aura_cp_reason_t;

typedef struct {
    void *user;
    // Permanent owner. Atomically claim this ID in the Phone registry first.
    bool (*reserve)(void *,uint32_t);
    void (*undo_reservation)(void *,uint32_t); // only on failed registration
    uint64_t (*clock_us)(void *);
} aura_cp_platform_t;
typedef struct {
    aus_ticket_t ticket;
    aus_keys_t keys;
    aura_c6_memory_t memory; // task block and DSP scratch only, internal and disjoint
    aura_bank_ops_t bank;     // independent exact bank reservation, zero padding
    uint32_t idle_us;
} aura_cp_config_t;
typedef struct {
    uint32_t generation, queued, sent, stale, overflow, rejected, stopped;
    aura_cp_reason_t reason;
    bool source_closed, sending, registered;
    uint32_t readers, heartbeat, authenticated;
    size_t task_bytes;
} aura_cp_metrics_t;

// One external supervisor serializes install/begin/cancel/reap. Install once after Hosted
// setup. The callbacks and platform context are permanent. No global deinit.
// Begin is asynchronous. Keep session users valid until IDLE or quarantine.
bool aura_cp_install(const aura_cp_platform_t *);
bool aura_cp_begin(const aura_cp_config_t *);
bool aura_cp_cancel(uint32_t generation);
// Watchdog-only stop latch. Does not dereference borrowed handles.
void aura_cp_trip(uint32_t generation);
// Poll from the supervisor after stop, including autonomous failures. Only
// returns true for a fully joined and released generation. Never call in RX.
bool aura_cp_reap(uint32_t generation);
size_t aura_cp_task_bytes(void);
aura_cp_state_t aura_cp_state(void);
void aura_cp_metrics(aura_cp_metrics_t *);

#if !defined(ESP_PLATFORM) && defined(AURA_CP_NATIVE)
void aura_cp_worker_once(void);
void aura_cp_sender_once(void);
#endif
#ifdef __cplusplus
}
#endif
