// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_session.h"
#include "mbedtls/platform_util.h"
#include <string.h>
#if !defined(MBEDTLS_SSL_PROTO_TLS1_3) || !defined(MBEDTLS_SSL_KEYING_MATERIAL_EXPORT)
#error "No downgrade path"
#endif
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

bool aura_entropy_ok(bool p4,at_entropy e)
{
    if (!e.pinned || e.phase<AT_BEFORE || e.phase>AT_AFTER ||
        (e.sar_exclusive && e.rf_noise_active)) return false;
    // Never start either source here. A radio service state is not a noise lease.
    return e.sar_exclusive || (!p4 && e.phase!=AT_SUSPENDED && e.rf_noise_active);
}
static bool permitted(at_session *s)
{
    uint64_t now=s->ops.clock_us(s->ops.user);
    at_entropy evidence=s->ops.entropy_pinned(s->ops.user);
    if (now<s->last || now>=s->ops.deadline || s->pipe.failed ||
        !aura_entropy_ok(s->ops.p4_server,evidence) ||
        evidence.phase!=AT_BEFORE) return false;
    s->last=now;
    return true;
}
void aura_tls_close(at_session *s)
{
    if (!s || s->state==AT_EMPTY) return;
    mbedtls_ssl_free(&s->ssl);
    mbedtls_ssl_config_free(&s->config);
    mbedtls_platform_zeroize(s,sizeof *s);
}
static at_state fail(at_session *s,int why)
{ s->error=why;return s->state=AT_FAILED; }

bool aura_tls_open(at_session *s,const at_options *o)
{
    static const int suites[]={MBEDTLS_TLS1_3_AES_128_GCM_SHA256,0};
    static const uint16_t groups[]={23,0}; // IANA secp256r1
    static const uint8_t zero[32]={0};
    if (!s || s->state!=AT_EMPTY || !o || !o->generation || !o->certificate ||
        !o->initialize || !o->clock_us || !o->entropy_pinned ||
        o->p4_server!=(o->signer!=NULL) || !memcmp(o->binding,zero,32)) return false;
#ifdef ESP_PLATFORM
#if CONFIG_IDF_TARGET_ESP32C6
    if (o->p4_server) return false;
#else
    if (!o->p4_server) return false;
#endif
#endif
    s->ops=*o;
    s->state=AT_FAILED;
    mbedtls_ssl_init(&s->ssl);
    mbedtls_ssl_config_init(&s->config);
    if (!permitted(s) || !o->initialize(o->user) || !permitted(s) ||
        psa_crypto_init()!=PSA_SUCCESS || !permitted(s)) return false;
    aura_rng rng={0};
    memcpy(s->hello,o->binding,32);
    bool seeded=aura_rng_seed(&rng,o) && aura_rng_nonce(&rng,s->hello+32);
    aura_rng_free(&rng);
    if(!seeded) return false;
    mbedtls_ssl_config *c=&s->config;
    int role=o->p4_server ? MBEDTLS_SSL_IS_SERVER : MBEDTLS_SSL_IS_CLIENT;
    if (mbedtls_ssl_config_defaults(c,role,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT))
        return false;
    mbedtls_ssl_conf_min_tls_version(c,MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_max_tls_version(c,MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_tls13_key_exchange_modes(c,MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL);
    mbedtls_ssl_conf_ciphersuites(c,suites);
    mbedtls_ssl_conf_groups(c,groups);
#ifdef MBEDTLS_SSL_SESSION_TICKETS
    if (o->p4_server) mbedtls_ssl_conf_new_session_tickets(c,0);
    else mbedtls_ssl_conf_session_tickets(c,MBEDTLS_SSL_SESSION_TICKETS_DISABLED);
#endif
    if (o->p4_server) {
        // Explicit one-way experiment. No client certificate or client identity.
        mbedtls_ssl_conf_authmode(c,MBEDTLS_SSL_VERIFY_NONE);
        if (mbedtls_ssl_conf_own_cert(c,o->certificate,o->signer)) return false;
    } else {
        mbedtls_ssl_conf_authmode(c,MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(c,o->certificate,NULL);
    }
    if (mbedtls_ssl_setup(&s->ssl,c) ||
        (!o->p4_server && mbedtls_ssl_set_hostname(&s->ssl,"aura-p4.invalid"))) return false;
    s->pipe.generation=o->generation;
    mbedtls_ssl_set_bio(&s->ssl,&s->pipe,aura_pipe_send,aura_pipe_recv,NULL);
    s->state=AT_HANDSHAKE;
    return true;
}

at_state aura_tls_step(at_session *s)
{
    if (!s || s->state==AT_EMPTY) return AT_FAILED;
    if (!permitted(s)) return fail(s,-1);
    int rc;
    if (s->state==AT_HANDSHAKE) {
        rc=mbedtls_ssl_handshake(&s->ssl);
        if (!rc) {
            if (mbedtls_ssl_get_version_number(&s->ssl)!=MBEDTLS_SSL_VERSION_TLS1_3 ||
                (!s->ops.p4_server && mbedtls_ssl_get_verify_result(&s->ssl))) return fail(s,-2);
            return s->state=AT_WRITE;
        }
    } else if (s->state==AT_WRITE || s->state==AT_READ) {
        bool sending=s->state==AT_WRITE;
        rc=sending ? mbedtls_ssl_write(&s->ssl,s->hello+s->cursor,64-s->cursor) :
                     mbedtls_ssl_read(&s->ssl,s->received+s->cursor,64-s->cursor);
        if (rc>0) {
            s->cursor+=(size_t)rc;
            if (s->cursor==64) {
                s->cursor=0;
                if (sending) return s->state=AT_READ;
                if (memcmp(s->received,s->ops.binding,32) || !memcmp(s->received+32,s->hello+32,32)) return fail(s,-3);
                return s->state=AT_READY;
            }
            return s->state;
        }
    } else return s->state;
    if (rc==MBEDTLS_ERR_SSL_WANT_WRITE || rc==MBEDTLS_ERR_SSL_WANT_READ) return s->state;
    return fail(s,rc);
}
bool aura_tls_export(at_session *s,mbedtls_svc_key_id_t *id)
{
    if (!s || !id || s->state!=AT_READY) return false;
    s->state=AT_FAILED;
    if (!permitted(s)) return false;
    static const char label[]="EXPORTER-SimpleGo-Aura-AUS1-v1";
    uint8_t raw[32];
    psa_key_attributes_t a=PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a,PSA_KEY_TYPE_HMAC);
    psa_set_key_lifetime(&a,PSA_KEY_LIFETIME_VOLATILE);
    psa_set_key_algorithm(&a,PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_set_key_usage_flags(&a,PSA_KEY_USAGE_SIGN_MESSAGE|PSA_KEY_USAGE_VERIFY_MESSAGE);
    bool ok=!mbedtls_ssl_export_keying_material(&s->ssl,raw,sizeof raw,label,sizeof label-1,
                                                s->ops.binding,32,1) && permitted(s) &&
            psa_import_key(&a,raw,sizeof raw,id)==PSA_SUCCESS;
    mbedtls_platform_zeroize(raw,sizeof raw);
    psa_reset_key_attributes(&a);
    if (ok) s->state=AT_USED;
    return ok;
}
