// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_route.h"
#include <string.h>
#ifdef AURA_SECURE
static void al_clear(void *p,size_t n)
{
    volatile uint8_t *d=p;
    while (n--) *d++=0;
}
#endif
_Static_assert(ATOMIC_INT_LOCK_FREE==2,"A nonblocking owner callback is required");
enum { EMPTY, WRITING, READY, READING };

/* The low bit allows new users. Upper bits count references, including
 * blocked sends. At most one SDK callback and two owner workers per route. */
static bool pin(aura_route_t *r)
{
    if (!r) return false;
    if (atomic_fetch_add(&r->gate,2u)&1u) return true;
    atomic_fetch_sub(&r->gate,2u);
    return false;
}
static void unpin(aura_route_t *r) { atomic_fetch_sub(&r->gate,2u); }
static bool live(aura_route_t *r)
{
    return (atomic_load(&r->gate)&1u) && !atomic_load(&r->failed);
}
static bool claim(atomic_uint *s,unsigned old,unsigned state)
{
    return atomic_compare_exchange_strong(s,&old,state);
}
bool aura_route_init(aura_route_t *r,void *user,uint64_t (*ms)(void *),
                     bool (*yield)(void *,uint32_t),bool (*send)(const uint8_t *,size_t))
{
    if (!r || !ms || !yield || !send) return false;
    r->user=user; r->ms=ms; r->yield=yield; r->send=send; r->buffers=NULL;
    atomic_init(&r->gate,0); atomic_init(&r->rx,0);
    atomic_init(&r->tx,0); atomic_init(&r->failed,0);
    return true;
}
bool aura_route_attach(aura_route_t *r,aura_buffers_t *b)
{
    if (!r || !b || r->buffers || atomic_load(&r->gate)) return false;
    al_clear(b,sizeof *b);
    r->buffers=b;
    atomic_store(&r->failed,0);
    atomic_store(&r->rx,EMPTY);
    atomic_store(&r->tx,EMPTY);
    /* Detached late arrivals can pin briefly. Do not lose their count. */
    atomic_fetch_or(&r->gate,1u);
    return true;
}
bool aura_route_detach(aura_route_t *r)
{
    if (!r) return false;
    if (atomic_fetch_and(&r->gate,~1u)>1u) return false;
    if (r->buffers) al_clear(r->buffers,sizeof *r->buffers);
    r->buffers=NULL;
    return true;
}
void aura_route_fault(aura_route_t *r)
{
    if (!pin(r)) return;
    atomic_store(&r->failed,1);
    unpin(r);
}
bool aura_route_copy(aura_route_t *r,const uint8_t *p,size_t n)
{
    if (!pin(r)) return true;
    bool ok=live(r) && p && n>=AL_HEADER && n<=AL_MAX && claim(&r->rx,EMPTY,WRITING);
    if (ok) {
        memcpy(r->buffers->in,p,n);
        r->buffers->in_len=n;
        atomic_store(&r->rx,READY);
    } else atomic_store(&r->failed,1);
    unpin(r);
    return ok;
}
bool aura_route_send_step(aura_route_t *r)
{
    if (!pin(r)) return false;
    if (live(r) && claim(&r->tx,READY,READING)) {
        aura_buffers_t *b=r->buffers;
        if (!r->send(b->out,b->out_len)) atomic_store(&r->failed,1);
        al_clear(b->out,sizeof b->out);
        b->out_len=0;
        atomic_store(&r->tx,EMPTY);
    }
    bool ok=live(r);
    unpin(r);
    return ok;
}
static void release_input(aura_route_t *r)
{
    al_clear(r->buffers->in,AL_MAX);
    r->buffers->in_len=0;
    atomic_store(&r->rx,EMPTY);
}

#if !defined(ESP_PLATFORM) || (defined(CONFIG_IDF_TARGET_ESP32P4) && CONFIG_IDF_TARGET_ESP32P4)
bool aura_route_exchange(void *ctx,const uint8_t *q,size_t n,uint8_t *p,size_t *len,
                         uint32_t budget)
{
    aura_route_t *r=ctx;
    if (!q || n!=AL_HEADER || !p || !len || *len<AL_MAX || !budget ||
        budget>AL_REPLY_MS || !pin(r)) return false;
    *len=0;
    bool ok=false;
    aura_buffers_t *b=r->buffers;
    uint64_t start=r->ms(r->user), prev=start;
    if (live(r) && atomic_load(&r->rx)==EMPTY && claim(&r->tx,EMPTY,WRITING)) {
        memcpy(b->out,q,n);
        b->out_len=n;
        atomic_store(&r->tx,READY);
        for (unsigned steps=0;steps<4096u && live(r);++steps) {
            uint64_t now=r->ms(r->user);
            if (now<prev || now-start>=budget) break;
            prev=now;
            if (atomic_load(&r->tx)==EMPTY && claim(&r->rx,READY,READING)) {
                memcpy(p,b->in,b->in_len);
                *len=b->in_len;
                release_input(r);
                ok=live(r);
                break;
            }
            if (!r->yield(r->user,budget-(uint32_t)(now-start))) break;
        }
    }
    if (!ok) atomic_store(&r->failed,1);
    unpin(r);
    return ok;
}
#endif
#if !defined(AURA_SECURE) && (!defined(ESP_PLATFORM) || (defined(CONFIG_IDF_TARGET_ESP32C6) && CONFIG_IDF_TARGET_ESP32C6))
bool aura_route_cp_step(aura_route_t *r,al_cp_t *cp)
{
    if (!cp) return false;
    if (!pin(r)) { (void)al_cp_fault(cp); return false; }
    bool ok=live(r) && al_cp_tick(cp)==AL_OK;
    /* The remote event can arrive before the send worker returns. Leave
     * the next request queued until its reply slot is available. */
    if (ok && atomic_load(&r->tx)==EMPTY && claim(&r->rx,READY,READING)) {
        aura_buffers_t *b=r->buffers;
        b->out_len=al_cp_request(cp,b->in,b->in_len,b->out,AL_MAX);
        release_input(r);
        ok=b->out_len && live(r);
        if (ok) atomic_store(&r->tx,READY);
    }
    if (!ok) {
        atomic_store(&r->failed,1);
        (void)al_cp_fault(cp);
    }
    unpin(r);
    return ok;
}
#endif
