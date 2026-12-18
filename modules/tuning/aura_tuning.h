// SPDX-License-Identifier: AGPL-3.0-only
/* SimpleGo Aura (simplego.aura). Internal, serialized C6 receive owner. */
#ifndef SIMPLEGO_AURA_TUNING_H
#define SIMPLEGO_AURA_TUNING_H
#include "aura_rx.h"

enum {
    AURA_TUNING_SETTLE_US = 3000,
    AURA_TUNING_LIMIT_US = 25000, /* local cutoff including both burst checks */
    AURA_TUNING_ALT_LO = 8
};

/* The current center grid needs only the normal LO and integer MHz.
 * The reference is a calibration parameter, never a request to join a network. */
typedef struct {
    uint16_t reference_mhz, pll_mhz;
    uint8_t manual_index;
} aura_tuning_plan_t;
bool aura_tuning_plan(uint32_t center_hz, uint8_t gain, aura_tuning_plan_t *out);

/* Actual settings from independent observations, never a command echo.
 * gain_index is the configured index, not a fluctuating AGC sample.
 * ctrl7 contains the low-table ceiling in bits 8..14.
 * lo_select is the C6 selector byte. Report every field even on restoration. */
typedef struct {
    uint32_t center_hz, ctrl7;
    uint8_t lo_select, gain_index;
    bool manual, passive, pll_locked, clock_40m, table_current;
} aura_tuning_readback_t;

/* The caller must enforce hard deadlines independently. Hooks are synchronous,
 * bounded and non-reentrant. Never enable a radio, start calibration emitting
 * energy or allocate a buffer here. All guards are read-only. */
typedef struct {
    void *user;
    /* A generation-bound lease proof from the permanent C6 radio owner.
     * It must remain true until finish and include both Wi-Fi and BLE. */
    void *radio_user;
    bool (*radio_exclusive)(void *);
    bool (*qualified)(void *); /* safe both before entry and during a burst */
    bool (*allowed)(void *, uint32_t center_hz, uint8_t gain);
    volatile uint32_t *(*lease)(void *);
    /* Independent, bounded proof of continuous memory ownership. It must
     * remain valid for safe cleanup after scan consent has been withdrawn.
     * No peripheral access, blocking, allocation or logging in this hook. */
    bool (*bank_access)(void *, volatile uint32_t *);
    bool (*release)(void *, volatile uint32_t *);
    uint64_t (*time_us)(void *); /* positive monotonic clock */
    /* Read-only snapshot of ALL affected state into owner-owned storage.
     * Failure must leave no changes. The owner retains it through finish. */
    bool (*save)(void *);
    bool (*read)(void *, aura_tuning_readback_t *);
    /* Program the normal receive LO at the exact requested PLL frequency,
     * offset 0 kHz, reference mode 0. Require valid passive DC/table state. */
    bool (*select)(void *, const aura_tuning_plan_t *);
    bool (*set_manual)(void *, uint8_t index);
    bool (*wait_us)(void *, uint32_t minimum);
    /* Restore all affected fields, including implicit side effects. Then
     * independently verify the complete owner snapshot. Called once each
     * on safe cleanup after save, even when select failed part way. */
    bool (*restore)(void *);
    bool (*restored)(void *);
    /* Called after each attempted begin. On false, quarantine and escalate.
     * Must never resume network services here. */
    bool (*finish)(void *, bool safe);
} aura_tuning_ops_t;

typedef struct {
    aura_tuning_ops_t ops;
    aura_tuning_readback_t saved;
    volatile uint32_t *bank;
    uint64_t start_us, last_us;
    uint32_t center_hz;
    uint8_t gain, ceiling, checks;
    bool initialized, entered, saved_ok, failed, inhibit, faulted;
} aura_tuning_t;

/* Supply a zero-initialized object outside the leased bank. Pass the
 * completed owner to aura_rx_init only on success. Never reset a fault. */
bool aura_tuning_init(aura_tuning_t *, const aura_tuning_ops_t *, aura_rx_owner_t *);
#endif
