// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "simplego_spectrum.h"
#ifdef ESP_PLATFORM
#include "psa/crypto.h"
typedef mbedtls_svc_key_id_t aura_key_id_t;
#else
typedef void *aura_key_id_t;
#endif
enum { AURA_REFERENCE_BYTES=8+2*SGSA_BAND_BINS,
       AURA_RECORD_BYTES=12+AURA_REFERENCE_BYTES+16 };
// Key is owned by the Phone keystore. Read reports actual size, never truncate.
// Replace commits atomically. Failure must preserve the previous record.
typedef struct {
    void *user;
    aura_key_id_t key;
    int (*read)(void *,const char *,void *,size_t *);
    int (*replace)(void *,const char *,const void *,size_t);
    int (*erase)(void *,const char *);
} aura_vault_t;
