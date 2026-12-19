// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#if defined(ESP_PLATFORM) || defined(AURA_NATIVE_PSA)
#include "psa/crypto.h"
typedef mbedtls_svc_key_id_t aus_key_t;
#else
typedef void *aus_key_t;
#endif
#ifdef __cplusplus
extern "C" {
#endif

enum { AUS_QUERY=64, AUS_RESPONSE=356, AUS_PAYLOAD=292 };
typedef struct {
    uint8_t id[16];
    uint32_t generation;
    bool restricted;
} aus_ticket_t;

// acquire atomically consumes a unique ticket for this peer/role. An already
// used ticket must never be accepted, even after reboot. No key bytes cross
// this API. release consumes the handle or quarantines it on failure.
typedef struct {
    void *user;
    bool (*acquire)(void *,const aus_ticket_t *,bool producer,aus_key_t *);
    bool (*authorized)(void *,const aus_ticket_t *,bool producer);
    bool (*release)(void *,aus_key_t);
} aus_keys_t;
typedef struct {
    aus_ticket_t ticket;
    aus_keys_t keys;
    aus_key_t key;
    uint32_t next;
    bool open,producer,failed;
} aus_session_t;
typedef bool (*aus_exchange_t)(void *,const uint8_t *,size_t,uint8_t *,size_t *,uint32_t);
typedef struct {
    aus_session_t session;
    void *route;
    aus_exchange_t exchange;
    uint8_t query[AUS_QUERY],response[AUS_RESPONSE];
} aus_client_t;

// Zero initialize. Serialized workers only. A failed operation requires close.
bool aus_open(aus_session_t *,const aus_ticket_t *,const aus_keys_t *,bool producer);
bool aus_close(aus_session_t *);
bool aus_receive(void *,uint32_t *,uint8_t *,size_t,size_t *,uint32_t);
// C6 worker only. Supply a local timestamp. No data on failure. Abort the
// session and stop the C6 on any error or idle timeout, including link loss.
bool aus_respond(aus_session_t *,const uint8_t *,size_t,uint64_t,uint8_t *,size_t *);
#ifdef __cplusplus
}
#endif
