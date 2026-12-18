// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "aura_c6.h"
#include "aura_secure.h"

// One serialized C6 owner. Persistent zero-initialized object. Poll on the
// worker even if the transport sender stops delivering requests.
typedef struct {
    aus_session_t session;
    uint64_t activity_us, check_us;
    uint32_t idle_us;
    bool running, quarantined;
} aus_source_t;
bool aus_source_start(aus_source_t *,const aus_ticket_t *,const aus_keys_t *,
                      const aura_c6_memory_t *,aura_c6_access_t,uint64_t now_us,uint32_t idle_us);
bool aus_source_poll(aus_source_t *,uint64_t now_us);
bool aus_source_request(aus_source_t *,const uint8_t *,size_t,uint64_t now_us,uint8_t *,size_t *);
bool aus_source_stop(aus_source_t *);
