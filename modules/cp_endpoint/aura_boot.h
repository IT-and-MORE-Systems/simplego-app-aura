// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum { AB_PENDING, AB_HELD, AB_RETURNED, AB_BLOCKED } aura_boot_state_t;
typedef struct {
    void *user;
    // Independently verify startup exclusion, build identity and zero other owners.
    bool (*exclusive)(void *,uintptr_t,size_t);
#ifndef ESP_PLATFORM
    bool (*return_region)(void *,uintptr_t,uintptr_t);
#endif
} aura_boot_ops_t;
// Exactly one accepted decision per C6 boot. Serialized startup owner only.
aura_boot_state_t aura_boot_decide(const aura_boot_ops_t *,bool authenticated,bool enabled);
bool aura_boot_held(void);
// Geometry investigation only. No register programming or pointer dereference.
bool aura_dump_window(size_t displacement,size_t words,uintptr_t *begin,uintptr_t *end);
