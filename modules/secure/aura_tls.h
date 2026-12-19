// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "aura_pipe.h"
#include "mbedtls/ssl.h"
#include "psa/crypto.h"

typedef enum { AT_EMPTY, AT_HANDSHAKE, AT_WRITE, AT_READ, AT_READY, AT_USED, AT_FAILED } at_state;
typedef enum { AT_BEFORE=1, AT_SUSPENDED, AT_AFTER } at_phase;
typedef struct {
    at_phase phase;
    bool pinned, sar_exclusive, rf_noise_active;
} at_entropy;
bool aura_entropy_ok(bool p4,at_entropy);
typedef struct {
    void *user;
    // The owner must pin qualified entropy throughout every TLS operation.
    at_entropy (*entropy_pinned)(void *);
    bool (*initialize)(void *); // platform prerequisite, followed by psa_crypto_init
    uint64_t (*clock_us)(void *);
    uint64_t deadline;
    uint32_t generation;
    bool p4_server;
    mbedtls_x509_crt *certificate; // server chain or pinned private CA
    mbedtls_pk_context *signer; // P4 only
    uint8_t binding[32]; // SHA-256 of agreed canonical session context
} at_options;
typedef struct {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    at_options ops;
    aura_pipe_t pipe;
    uint8_t received[64],hello[64];
    size_t cursor;
    uint64_t last;
    at_state state;
    int error;
} at_session;
// Feasibility only. Never constitutes authorization of C6 identity.
// Zero-initialize, serialize calls, and close on all outcomes.
bool aura_tls_open(at_session *,const at_options *);
at_state aura_tls_step(at_session *);
bool aura_tls_export(at_session *,mbedtls_svc_key_id_t *);
void aura_tls_close(at_session *);
