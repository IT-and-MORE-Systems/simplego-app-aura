// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_sealed.h"
#include <string.h>

#ifdef ESP_PLATFORM
static int crypt_record(aura_key_id_t key,bool save,const uint8_t *aad,size_t size,
                        uint8_t *record,void *plain)
{
    size_t written=0;
    psa_status_t status;
    if (save) {
        if (psa_generate_random(record,12)!=PSA_SUCCESS) return -1;
        status=psa_aead_encrypt(key,PSA_ALG_GCM,record,12,aad,size,
                                plain,AURA_REFERENCE_BYTES,record+12,AURA_RECORD_BYTES-12,&written);
    } else {
        status=psa_aead_decrypt(key,PSA_ALG_GCM,record,12,aad,size,
                                record+12,AURA_RECORD_BYTES-12,plain,AURA_REFERENCE_BYTES,&written);
    }
    return status==PSA_SUCCESS && written==(save ? AURA_RECORD_BYTES-12 : AURA_REFERENCE_BYTES) ? 0 : -1;
}
#else
// The native test executable supplies its platform AES-GCM implementation.
extern int aura_native_gcm(aura_key_id_t,bool,const uint8_t *,size_t,uint8_t *,void *);
#define crypt_record aura_native_gcm
#endif
static void wipe(void *ptr,size_t bytes)
{
    volatile uint8_t *p=ptr;
    while (bytes--) *p++=0;
}

int aura_sealed_transfer(const aura_vault_t *v,uint8_t *record,const char *name,
                         void *plain,size_t bytes,bool save)
{
    if (!v || !record || !plain || !name || bytes!=AURA_REFERENCE_BYTES ||
        strlen(name)!=10 || !v->read || !v->replace) return -1;
    uint8_t aad[sizeof("simplego.aura/v1/")-1+10]="simplego.aura/v1/";
    memcpy(aad+sizeof aad-10,name,10);
    int rc=-1;
    size_t n=AURA_RECORD_BYTES;
    if (save) {
        if (!crypt_record(v->key,true,aad,sizeof aad,record,plain))
            rc=v->replace(v->user,name,record,n);
    } else {
        if (!v->read(v->user,name,record,&n) && n==AURA_RECORD_BYTES)
            rc=crypt_record(v->key,false,aad,sizeof aad,record,plain);
        if (rc) wipe(plain,bytes);
    }
    wipe(record,AURA_RECORD_BYTES);
    return rc;
}
