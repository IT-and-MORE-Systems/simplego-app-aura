// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_source.h"
_Static_assert(AURA_C6_SINGLE_BANK==1,"Secure source requires single-bank ownership");

bool aus_source_stop(aus_source_t *x)
{
    if (!x || x->quarantined) return false;
    bool stopped=!x->running || aura_c6_stop()==AURA_C6_OK;
    x->running=false;
    bool retired=aus_close(&x->session);
    x->quarantined=!stopped || !retired;
    return !x->quarantined;
}
bool aus_source_start(aus_source_t *x,const aus_ticket_t *ticket,const aus_keys_t *keys,
                      const aura_c6_memory_t *memory,aura_c6_access_t proof,uint64_t now,uint32_t idle)
{
    if (!x || x->running || x->quarantined || !idle || idle>1500000 || !memory || !proof ||
        !aus_open(&x->session,ticket,keys,true)) return false;
    aura_c6_status_t rc=aura_c6_start_checked(ticket->restricted ? AURA_C6_RESTRICTED :
                                             AURA_C6_FULL,memory,proof);
    if (rc!=AURA_C6_OK) {
        bool retired=aus_close(&x->session);
        x->quarantined=!retired || rc==AURA_C6_CLEANUP || rc==AURA_C6_BUSY;
        return false;
    }
    x->running=true;
    x->activity_us=x->check_us=now;
    x->idle_us=idle;
    return true;
}
bool aus_source_poll(aus_source_t *x,uint64_t now)
{
    if (!x || !x->running) return false;
    aus_session_t *s=&x->session;
    if (now<x->check_us || now-x->activity_us>=x->idle_us || !s->open || s->failed ||
        !s->keys.authorized(s->keys.user,&s->ticket,true)) {
        (void)aus_source_stop(x);
        return false;
    }
    x->check_us=now;
    return true;
}
bool aus_source_request(aus_source_t *x,const uint8_t *q,size_t bytes,uint64_t now,uint8_t *p,size_t *n)
{
    if (!aus_source_poll(x,now) || !aus_respond(&x->session,q,bytes,now,p,n)) {
        if (n) *n=0;
        (void)aus_source_stop(x);
        return false;
    }
    x->activity_us=now;
    return true;
}
