// SPDX-License-Identifier: AGPL-3.0-only
// Link-only example. Neither Hosted nor the application may autostart.
#include "sdkconfig.h"
#if CONFIG_ESP_HOSTED_AUTO_CALL_INIT_BEFORE_APP_MAIN || !CONFIG_ESP_HOSTED_CP_FEAT_PEER_DATA || !CONFIG_ESP_HOSTED_CP_RPC_V2
#error "Manual Hosted startup and RPC V2 peer data required"
#endif
#ifdef AURA_CP_ENDPOINT
#include "aura_cp_endpoint.h"
#include "aura_lease.h"
#include "aura_boot.h"
static const uintptr_t entries[]={
    (uintptr_t)&aura_boot_decide,(uintptr_t)&aura_dump_window,
    (uintptr_t)&aura_lease_start,(uintptr_t)&aura_lease_tick,(uintptr_t)&aura_lease_service,
    (uintptr_t)&aura_lease_run,(uintptr_t)&aura_lease_cancel,(uintptr_t)&aura_lease_budget,
    (uintptr_t)&aura_cp_install,(uintptr_t)&aura_cp_begin,(uintptr_t)&aura_cp_cancel,
    (uintptr_t)&aura_cp_state,(uintptr_t)&aura_cp_metrics,
    (uintptr_t)&aura_cp_reap,(uintptr_t)&aura_cp_task_bytes
};
#endif
void app_main(void)
{
#ifdef AURA_CP_ENDPOINT
    __asm__ volatile("" : : "r"(entries));
#endif
}
