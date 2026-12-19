// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_session.h"
#include "mbedtls/platform_util.h"
#include <string.h>

static bool ready(aura_rng *r)
{
    uint64_t now=r->ops.clock_us(r->ops.user);
    at_entropy e=r->ops.entropy_pinned(r->ops.user);
    if(now<r->last || now>=r->ops.deadline || e.phase!=AT_BEFORE ||
       !aura_entropy_ok(r->ops.p4_server,e)) return false;
    r->last=now;
    return true;
}
static int fill(void *u,unsigned char *out,size_t len)
{
    aura_rng *r=u;
    return ready(r) && psa_generate_random(out,len)==PSA_SUCCESS && ready(r) ? 0 : -1;
}
void aura_rng_free(aura_rng *r)
{
    if(!r) return;
    if(r->initialized) mbedtls_ctr_drbg_free(&r->ctx);
    mbedtls_platform_zeroize(r,sizeof *r);
}
bool aura_rng_seed(aura_rng *r,const at_options *o)
{
    if(!r || r->initialized || !o || !o->entropy_pinned || !o->clock_us) return false;
    r->ops=*o;
    if(!ready(r)) { aura_rng_free(r); return false; }
    mbedtls_ctr_drbg_init(&r->ctx);
    r->initialized=true;
    if(mbedtls_ctr_drbg_seed(&r->ctx,fill,r,o->binding,32) || !ready(r)) {
        aura_rng_free(r); return false;
    }
    return true;
}
bool aura_rng_reseed(aura_rng *r)
{
    if(!r || !r->initialized) return false;
    if(!ready(r) || mbedtls_ctr_drbg_reseed(&r->ctx,NULL,0) || !ready(r)) {
        aura_rng_free(r); return false;
    }
    r->requests=0;
    return true;
}
bool aura_rng_nonce(aura_rng *r,uint8_t out[32])
{
    if(!out) return false;
    memset(out,0,32);
    if(!r || !r->initialized) return false;
    if(!ready(r) || (r->requests>=16 && !aura_rng_reseed(r)) ||
       mbedtls_ctr_drbg_random(&r->ctx,out,32) || !ready(r)) {
        aura_rng_free(r); mbedtls_platform_zeroize(out,32); return false;
    }
    ++r->requests;
    return true;
}
static bool valid(void *u,const aus_ticket_t *t,bool cp)
{
    aura_grant *g=u;
    if(!g || !g->held || g->blocked || !t || g->producer!=cp ||
       t->generation!=g->ticket.generation || t->restricted!=g->ticket.restricted ||
       memcmp(g->ticket.id,t->id,16)) return false;
    uint64_t now=g->trust.clock_us(g->trust.user);
    if(now<g->last || now>=g->expires || !g->trust.valid(g->trust.user,t,cp)) {
        g->blocked=true;return false;
    }
    g->last=now;return true;
}
static bool acquire(void *u,const aus_ticket_t *t,bool cp,aus_key_t *out)
{
    aura_grant *g=u;
    if(!out || !valid(u,t,cp) || g->used) return false;
    g->used=true;*out=g->key;return true;
}
static bool release(void *u,aus_key_t key)
{
    aura_grant *g=u;
    if(!g || !g->held || g->key!=key) return false;
    if(psa_destroy_key(g->key)!=PSA_SUCCESS) { g->blocked=true;return false; }
    mbedtls_platform_zeroize(g,sizeof *g);return true;
}
bool aura_session_retire(aura_grant *g)
{ return g && (!g->held || (!g->used && release(g,g->key))); }
bool aura_session_bound(const aus_keys_t *k)
{ return k && k->acquire==acquire && k->authorized==valid && k->release==release; }

bool aura_session_commit(at_session *s,const aus_ticket_t *t,const aura_trust *v,
                         uint64_t expires,aura_grant *g,aus_keys_t *out)
{
    static const char label[]="EXPORTER-SimpleGo-Aura-C6-evidence-v1";
    uint8_t channel[32]={0};
    bool ok=false;
    if(!s) return false;
    if(s->state==AT_READY && t && v && v->verify_c6 && v->valid && v->clock_us &&
       g && !g->held && !g->blocked && out && t->generation==s->ops.generation &&
       v->clock_us(v->user)<expires && aura_tls_step(s)==AT_READY &&
       !mbedtls_ssl_export_keying_material(&s->ssl,channel,32,label,sizeof label-1,
                                          s->ops.binding,32,1) &&
       v->verify_c6(v->user,t,channel,!s->ops.p4_server) &&
       aura_tls_export(s,&g->key)) {
        g->held=true;g->ticket=*t;g->producer=!s->ops.p4_server;
        g->trust=*v;g->expires=expires;
        ok=valid(g,t,g->producer);
        if(!ok) (void)aura_session_retire(g);
    }
    mbedtls_platform_zeroize(channel,sizeof channel);
    aura_tls_close(s);
    if(ok) *out=(aus_keys_t){g,acquire,valid,release};
    return ok;
}
