// SPDX-License-Identifier: AGPL-3.0-only
#ifndef SIMPLEGO_AURA_ROUTE_H
#define SIMPLEGO_AURA_ROUTE_H
/* SimpleGo Aura (simplego.aura). C11, one owner per chip, task context only. */
#ifdef AURA_SECURE
#include "aura_secure.h"
enum { AL_HEADER=AUS_QUERY, AL_MAX=AUS_RESPONSE, AL_REPLY_MS=750 };
#else
#include "aura_link.h"
#endif
#include <stdatomic.h>
typedef struct {
    uint8_t in[AL_MAX], out[AL_MAX];
    size_t in_len, out_len;
} aura_buffers_t;
typedef struct {
    void *user;
    uint64_t (*ms)(void *);
    bool (*yield)(void *,uint32_t remaining_ms);
    bool (*send)(const uint8_t *,size_t);
    aura_buffers_t *buffers;
    atomic_uint gate, rx, tx, failed;
} aura_route_t;

/* A single attach/detach owner. Construct once before SDK registration.
 * The broker holds buffers until detach returns true. Never clear a busy
 * grant. An outstanding blocked sender can force indefinite quarantine. */
bool aura_route_init(aura_route_t *,void *,uint64_t (*)(void *),
                     bool (*)(void *,uint32_t),bool (*)(const uint8_t *,size_t));
bool aura_route_attach(aura_route_t *,aura_buffers_t *);
bool aura_route_detach(aura_route_t *);
bool aura_route_copy(aura_route_t *,const uint8_t *,size_t);
void aura_route_fault(aura_route_t *);
bool aura_route_send_step(aura_route_t *); /* dedicated sender, may block in SDK */
#if !defined(ESP_PLATFORM) || (defined(CONFIG_IDF_TARGET_ESP32P4) && CONFIG_IDF_TARGET_ESP32P4)
/* May use a route as first field of the permanent owner for this callback. */
bool aura_route_exchange(void *,const uint8_t *,size_t,uint8_t *,size_t *,uint32_t);
#endif
#if !defined(AURA_SECURE) && (!defined(ESP_PLATFORM) || (defined(CONFIG_IDF_TARGET_ESP32C6) && CONFIG_IDF_TARGET_ESP32C6))
/* Serialized C6 control worker. Call even when idle, independently of sender. */
bool aura_route_cp_step(aura_route_t *,al_cp_t *);
#endif
#endif
