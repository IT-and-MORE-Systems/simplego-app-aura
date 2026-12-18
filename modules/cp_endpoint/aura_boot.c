// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_boot.h"
#include "aura_rx.h"
#include <stdatomic.h>
#ifdef ESP_PLATFORM
#include "heap_memory_layout.h"
#include "esp_heap_caps_init.h"
#if !CONFIG_IDF_TARGET_ESP32C6
#error "Only the C6 common firmware may reserve level 2"
#endif
SOC_RESERVE_MEMORY_REGION(AURA_RX_BANK_ADDR,AURA_RX_BANK_ADDR+AURA_RX_BANK_BYTES,aura_level2);
#endif
static atomic_uint state;

bool aura_boot_held(void) { return atomic_load(&state)==AB_HELD; }

aura_boot_state_t aura_boot_decide(const aura_boot_ops_t *ops,bool authenticated,bool enabled)
{
    unsigned expected=AB_PENDING;
    if (!atomic_compare_exchange_strong(&state,&expected,AB_BLOCKED)) return AB_BLOCKED;
    const uintptr_t lo=AURA_RX_BANK_ADDR, hi=lo+AURA_RX_BANK_BYTES;
    if (!authenticated || !ops || !ops->exclusive ||
        !ops->exclusive(ops->user,lo,hi-lo)) return AB_BLOCKED;
#ifdef ESP_PLATFORM
    if (reserved_region_aura_level2.start!=(intptr_t)lo ||
        reserved_region_aura_level2.end!=(intptr_t)hi) return AB_BLOCKED;
    if (!enabled && heap_caps_add_region(lo,hi)!=ESP_OK) return AB_BLOCKED;
#else
    if (!enabled && (!ops->return_region || !ops->return_region(ops->user,lo,hi)))
        return AB_BLOCKED;
#endif
    atomic_store(&state,enabled ? AB_HELD : AB_RETURNED);
    return enabled ? AB_HELD : AB_RETURNED;
}

bool aura_dump_window(size_t offset,size_t words,uintptr_t *begin,uintptr_t *end)
{
    if (!begin || !end || (offset!=0 && offset!=65536) || !words ||
        words>(AURA_RX_BANK_BYTES-offset)/4) return false;
    *begin=AURA_RX_BANK_ADDR+offset;
    *end=*begin+4*words;
    return true;
}
