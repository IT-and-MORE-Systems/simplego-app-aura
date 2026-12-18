// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "aura_cp_endpoint.h"

#ifdef __cplusplus
extern "C" {
#endif
typedef enum { AL_NORMAL=1, AL_TOR_STRICT, AL_DEACTIVATED } al_policy_t;
typedef enum { AL_IDLE, AL_INITED, AL_ENABLED } al_ble_t;
typedef enum {
    AL_OFF, AL_PAUSING, AL_OPENING, AL_SCANNING, AL_RECOVERING, AL_CLOSED, AL_INHIBITED
} al_phase_t;
typedef enum {
    AL_OK, AL_DENIED, AL_BLOCKED_MEMORY, AL_CANCELLED, AL_EXPIRED, AL_INTERRUPTED,
    AL_LINK_LOST, AL_STALLED, AL_CLOCK, AL_RECOVERY_FAILED
} al_result_t;
typedef struct {
    al_policy_t policy;
    al_ble_t ble;
    bool wifi;
} al_profile_t;
typedef struct {
    al_profile_t profile;
    // Gross pool after OTHER reservations. Includes retained BLE and safety reserve.
    size_t pool, retained_ble, reserve;
} al_snapshot_t;
typedef struct {
    al_policy_t policy;
    al_ble_t ble;
    bool wifi, authorized, exclusive, queues_empty, protected_route;
} al_observation_t;
typedef struct {
    void *user;
    uint64_t (*clock_us)(void *);
    // Atomically consume consent and reserve owner. False leaves no changes.
    bool (*take)(void *,const aus_ticket_t *,al_snapshot_t *);
    bool (*observe)(void *,uint32_t,al_observation_t *);
    bool (*pause)(void *,uint32_t);
    // Revoke future radio access AND independently stop and fence any writer.
    bool (*fence)(void *,uint32_t);
    // Idempotent asynchronous requests and two independent observers.
    bool (*restore)(void *,uint32_t,al_profile_t);
    bool (*wifi_matches)(void *,uint32_t,al_profile_t);
    bool (*ble_matches)(void *,uint32_t,al_profile_t);
    bool (*release)(void *,uint32_t);
    void (*inhibit)(void *,uint32_t);
} al_owner_t;
typedef struct {
    al_phase_t phase;
    al_result_t result;
    uint32_t generation;
    bool wifi_verified, ble_verified;
} al_status_t;
enum { AL_PERIOD_MS=5, AL_STALL_US=100000, AL_RECOVERY_US=2000000 };
bool aura_lease_budget(const al_snapshot_t *,size_t *required);
// Serialized independent C6 supervisor. Poll even if RPC, worker or P4 stalls.
al_result_t aura_lease_start(const al_owner_t *,const aura_cp_config_t *,uint64_t expires_us);
al_status_t aura_lease_tick(void);
bool aura_lease_cancel(uint32_t generation);
#ifdef ESP_PLATFORM
// Run on an existing independent Phone supervisor task, never the RPC task.
al_status_t aura_lease_run(void);
#endif
// One separate lifecycle executor, periodically scheduled. May wait inside Hosted.
void aura_lease_service(void);
// Internal admission gate shared with the endpoint.
bool aura_lease_permits(uint32_t generation);
#ifdef __cplusplus
}
#endif
