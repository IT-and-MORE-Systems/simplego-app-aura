// SPDX-License-Identifier: AGPL-3.0-only
/* SimpleGo Aura (simplego.aura). Exclusive ownership of an ordinary grant. */
#ifndef SIMPLEGO_AURA_BANK_H
#define SIMPLEGO_AURA_BANK_H
#include "aura_rx.h"
#include <stdatomic.h>

#define AURA_BANK_MAX_PADDING 0u /* exact single bank, no covering allocations */

typedef struct {
    void *user;
    /* Hold the exclusive owner ticket through the last memory operation.
     * Refusal leaves no ticket. A grant must exclude all competing users. */
    bool (*claim)(void *);
    /* Return NULL without side effects or a private, byte-accessible
     * contiguous internal payload of at least the requested length. */
    void *(*alloc)(void *, size_t);
    /* Independently validate the ticket, exact allocation and writer idle.
     * A successful check guarantees stable CPU access until handoff. */
    bool (*exclusive)(void *, void *base, size_t bytes);
    /* False means no transfer. Ownership remains with this broker. */
    bool (*give_back)(void *, void *base, size_t bytes);
    bool (*drop_claim)(void *);
    void (*inhibit)(void *); /* latch in the permanent radio owner */
#ifndef ESP_PLATFORM
    /* Host fixture only. Must point into real writable test memory. */
    uintptr_t simulation_bank;
#endif
} aura_bank_ops_t;

typedef struct {
    aura_bank_ops_t ops;
    size_t bytes;
    void *base;
    volatile uint32_t *bank;
    atomic_uint busy;
    bool initialized, blocked;
} aura_bank_t;

/* Zero-initialize once in permanent owner storage. Use a single control
 * worker. Re-entry fails immediately. Never reset a blocked instance. */
bool aura_bank_init(aura_bank_t *, const aura_bank_ops_t *, size_t padding);
volatile uint32_t *aura_bank_lease(void *);
/* Non-touching validation of the current bank and independent owner ticket.
 * The owner must pin the allocation continuously through every operation.
 * A failed check on a current grant latches quarantine. */
bool aura_bank_access(void *, volatile uint32_t *);
bool aura_bank_release(void *, volatile uint32_t *);
#endif
