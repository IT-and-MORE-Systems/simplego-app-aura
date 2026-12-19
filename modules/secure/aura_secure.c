// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_secure.h"
#ifdef AURA_TLS_PROBE
#include "aura_session.h"
#endif
#include <string.h>
#if !defined(ESP_PLATFORM) || defined(CONFIG_IDF_TARGET_ESP32C6)
#include "aura_c6.h"
_Static_assert(sizeof(aura_c6_frame_t)==AUS_PAYLOAD,"AUR1 payload required");
#endif

static void wipe(void *p,size_t n)
{
    volatile uint8_t *d=p;
    while (n--) *d++=0;
}

#ifdef ESP_PLATFORM
static bool mac(aus_key_t key,bool verify,const uint8_t *data,size_t n,uint8_t tag[32])
{
    const psa_algorithm_t alg=PSA_ALG_HMAC(PSA_ALG_SHA_256);
    if (verify) return psa_mac_verify(key,alg,data,n,tag,32)==PSA_SUCCESS;
    size_t written=0;
    return psa_mac_compute(key,alg,data,n,tag,32,&written)==PSA_SUCCESS && written==32;
}
#else
extern bool aus_native_mac(aus_key_t,bool,const uint8_t *,size_t,uint8_t *);
#define mac aus_native_mac
#endif

static bool allowed(aus_session_t *s)
{
    return s->open && s->keys.authorized(s->keys.user,&s->ticket,s->producer);
}
bool aus_close(aus_session_t *s)
{
    if (!s) return false;
    bool ok=!s->open || s->keys.release(s->keys.user,s->key);
    wipe(s,sizeof *s);
    return ok;
}
bool aus_open(aus_session_t *s,const aus_ticket_t *ticket,const aus_keys_t *keys,bool producer)
{
#ifdef AURA_TLS_PROBE
    if(!aura_session_bound(keys)) return false;
#endif
    static const uint8_t zero[16]={0};
    if (!s || s->open || !ticket || !ticket->generation || !memcmp(ticket->id,zero,16) ||
        !keys || !keys->acquire || !keys->authorized || !keys->release ||
        !keys->authorized(keys->user,ticket,producer)) return false;
    s->ticket=*ticket;
    s->keys=*keys;
    s->producer=producer;
    if (!keys->acquire(keys->user,ticket,producer,&s->key)) {
        wipe(s,sizeof *s);
        return false;
    }
    s->open=true;
    s->failed=false;
    s->next=0;
    return true;
}
static void put32(uint8_t *p,uint32_t x)
{
    for (unsigned j=0;j<4;++j) p[j]=(uint8_t)(x>>(8*j));
}
static void header(const aus_session_t *s,uint8_t *p,bool reply)
{
    memcpy(p,reply ? "AUS1" : "AUQ1",4);
    memcpy(p+4,s->ticket.id,16);
    put32(p+20,s->ticket.generation);
    put32(p+24,s->next);
    p[28]=s->ticket.restricted;
    p[29]=p[30]=p[31]=0;
}
static bool begin(aus_session_t *s,bool producer)
{
    if (!s || !s->open || s->failed) return false;
    // Latch before invoking callbacks. Never retry a possibly consumed counter.
    s->failed=true;
    return s->producer==producer && s->next<UINT32_MAX && allowed(s);
}
static bool payload(const uint8_t *p,const uint8_t *expected)
{
    return !memcmp(p,"AUR1",4) && !memcmp(p+4,expected+24,4);
}

#if !defined(ESP_PLATFORM) || defined(CONFIG_IDF_TARGET_ESP32P4)
bool aus_receive(void *user,uint32_t *generation,uint8_t *dst,size_t cap,size_t *written,uint32_t ms)
{
    aus_client_t *c=user;
    if (written) *written=0;
    if (generation) *generation=0;
    if (!c || !begin(&c->session,false)) return false;
    aus_session_t *s=&c->session;
    if (!dst || cap<AUS_PAYLOAD || !written || !generation || !ms || ms>750 || !c->exchange)
        return false;
    uint8_t *q=c->query,*p=c->response;
    size_t n=AUS_RESPONSE;
    header(s,q,false);
    bool ok=mac(s->key,false,q,32,q+32) && allowed(s) &&
            c->exchange(c->route,q,AUS_QUERY,p,&n,ms) && n==AUS_RESPONSE;
    header(s,q,true);
    ok=ok && mac(s->key,true,p,324,p+324) && !memcmp(q,p,32) &&
       payload(p+32,q) && allowed(s);
    if (ok) {
        memcpy(dst,p+32,AUS_PAYLOAD);
        *written=AUS_PAYLOAD;
        *generation=s->ticket.generation;
        ++s->next;
        s->failed=false;
    }
    wipe(q,AUS_QUERY);
    wipe(p,AUS_RESPONSE);
    return ok;
}
#endif

#if !defined(ESP_PLATFORM) || defined(CONFIG_IDF_TARGET_ESP32C6)
bool aus_respond(aus_session_t *s,const uint8_t *q,size_t bytes,uint64_t now,uint8_t *p,size_t *n)
{
    size_t cap=n ? *n : 0;
    if (n) *n=0;
    if (!begin(s,true) || !q || bytes!=AUS_QUERY || !now || !p || cap<AUS_RESPONSE) return false;
    uint8_t expected[32],tag[32];
    header(s,expected,false);
    memcpy(tag,q+32,32);
    if (!mac(s->key,true,q,32,tag) || memcmp(expected,q,32) || !allowed(s)) return false;
    aura_c6_frame_t frame;
    if (aura_c6_result(now,&frame)!=AURA_C6_OK || !payload(frame.bytes,expected) || !allowed(s))
        return false;
    header(s,p,true);
    memcpy(p+32,frame.bytes,AUS_PAYLOAD);
    if (!mac(s->key,false,p,324,p+324) || !allowed(s)) {
        wipe(p,AUS_RESPONSE);
        return false;
    }
    *n=AUS_RESPONSE;
    ++s->next;
    s->failed=false;
    return true;
}
#endif
