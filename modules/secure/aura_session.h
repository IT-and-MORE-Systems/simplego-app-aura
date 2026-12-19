// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "aura_tls.h"
#include "aura_secure.h"
#include "mbedtls/private/ctr_drbg.h"

typedef struct {
    mbedtls_ctr_drbg_context ctx;
    at_options ops;
    uint64_t last;
    unsigned requests;
    bool initialized;
} aura_rng;
bool aura_rng_seed(aura_rng *,const at_options *);
bool aura_rng_reseed(aura_rng *);
bool aura_rng_nonce(aura_rng *,uint8_t out[32]);
void aura_rng_free(aura_rng *);

typedef struct {
    void *user;
    // Independently verify or consume an authenticated, single-use Phone
    // decision for the ticket AND this exact TLS exporter channel binding.
    bool (*verify_c6)(void *,const aus_ticket_t *,const uint8_t channel[32],bool producer);
    bool (*valid)(void *,const aus_ticket_t *,bool producer);
    uint64_t (*clock_us)(void *);
} aura_trust;
typedef struct {
    aura_trust trust;
    aus_ticket_t ticket;
    mbedtls_svc_key_id_t key;
    uint64_t expires,last;
    bool producer,held,used,blocked;
} aura_grant;
// Zero-initialized, serialized. Caller must quiesce the stream first.
bool aura_session_commit(at_session *,const aus_ticket_t *,const aura_trust *,
                         uint64_t expires,aura_grant *,aus_keys_t *);
bool aura_session_retire(aura_grant *);
bool aura_session_bound(const aus_keys_t *);
