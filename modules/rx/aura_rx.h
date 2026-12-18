// SPDX-License-Identifier: AGPL-3.0-only
/* SimpleGo Aura (simplego.aura). Internal C6 receive-only port. */
#ifndef SIMPLEGO_AURA_RX_H
#define SIMPLEGO_AURA_RX_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define AURA_RX_BANK_BYTES 131072u
#define AURA_RX_BANK_ADDR UINT32_C(0x40840000)
#define AURA_RX_DEADLINE_US 1500u

/* Preflight is read-only. All callbacks must be local and bounded. The owner
 * holds an independent lease watchdog and handles any recovery escalation.
 * The bank lease must exclude interrupts, allocators, code, stacks and DMA. */
typedef struct {
    void *user;
    bool (*qualified)(void *); /* RF, clocks, silicon, watchdog and memory policy */
    /* A generation-bound independent lease. True means both Wi-Fi and BLE
     * are suspended and cannot reclaim the receiver until this session ends. */
    bool (*radio_exclusive)(void *);
    bool (*supports)(void *, uint32_t center_hz, uint8_t gain, uint16_t samples);
    volatile uint32_t *(*lease)(void *); /* Entire level 2 or NULL */
    /* Independent, bounded proof of continuous memory ownership. It must
     * remain valid for safe cleanup after scan consent has been withdrawn.
     * No peripheral access, blocking, allocation or logging in this hook. */
    bool (*bank_access)(void *, volatile uint32_t *);
    bool (*release)(void *, volatile uint32_t *bank);
    bool (*begin)(void *); /* Called only after the external radio grant */
    bool (*tune)(void *, uint32_t center_hz, uint8_t gain);
    bool (*verify)(void *, uint32_t center_hz, uint8_t gain);
    /* Called even after partial begin. If safe is false, contain the fault.
     * Returning true cannot override any local recovery failure. */
    bool (*end)(void *, bool safe);
} aura_rx_owner_t;

typedef enum {
    AURA_RX_OWNER, AURA_RX_CTRL, AURA_RX_SOURCE, AURA_RX_FORMAT
} aura_rx_reg_t;

typedef struct {
    void *user;
    uint32_t (*read)(void *, aura_rx_reg_t);
    void (*write)(void *, aura_rx_reg_t, uint32_t);
    uint64_t (*time_us)(void *);
    void (*lock)(void *);
    void (*unlock)(void *);
} aura_rx_io_t;

/* Use a zero-initialized object outside the capture bank. Single worker only.
 * Never reinitialize a faulted object to bypass quarantine. */
typedef struct {
    aura_rx_owner_t owner;
    aura_rx_io_t io;
    volatile uint32_t *bank;
    uint64_t last_stamp;
    bool initialized, active, entered, busy, faulted, bank_lost, radio_lost;
} aura_rx_t;

bool aura_rx_init(aura_rx_t *, const aura_rx_owner_t *, const aura_rx_io_t *);
bool aura_rx_ready(void *);
bool aura_rx_supports(void *, uint32_t center_hz, uint8_t gain, uint16_t samples);
bool aura_rx_enter(void *);
/* Output and timestamp must be disjoint owned buffers outside the bank.
 * Capacity must be exactly samples * 4. Invalidate caller data on any error. */
bool aura_rx_capture(void *, uint32_t center_hz, uint8_t gain, uint16_t samples,
                     uint8_t *out_iq_le, size_t capacity, uint64_t *stamp_us);
/* Always check this result. A successful leave is local evidence only. */
bool aura_rx_leave(void *);

#endif
