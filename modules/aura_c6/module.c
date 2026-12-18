// SPDX-License-Identifier: AGPL-3.0-only
#include "local.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(aura_c6_frame_t)==sizeof(aura_frame_t),"AUR1 ABI");
_Static_assert((unsigned)AURA_C6_TILES==(unsigned)AURA_BAND_TILES,"band plan");
static aura_c6_memory_t broker;
static aura_c6_access_t proof;
static void *arena,*dsp;
static struct {
    uint64_t last, first;
    uint32_t seq;
    bool running, limited, failed;
} c6_session;
static atomic_bool c6_cancel;

void aura_c6_request_stop(void) { atomic_store(&c6_cancel,true); }
bool cancelled(void) { return atomic_load(&c6_cancel); }

bool aura_c6_bank_proven(void)
{
    if (arena && proof && proof(broker.user,arena,AURA_C6_MODEL_BYTES)) return true;
    proof=NULL;
    c6_session.failed=true;
    return false;
}

static bool give(void **grant,size_t bytes)
{
    if (!*grant) return true;
    volatile uint8_t *p=*grant;
    unsigned residue=0;
    for (size_t j=0;j<bytes;++j) p[j]=0;
    for (size_t j=0;j<bytes;++j) residue|=p[j];
    if (residue || !broker.release(broker.user,*grant,bytes)) return false;
    *grant=NULL;
    return true;
}

aura_c6_status_t aura_c6_stop(void)
{
    if (!c6_session.running) return c6_session.failed ? AURA_C6_CLEANUP : AURA_C6_OK;
    bool clean=model_stop();
    if (dsp && !spectrum_shutdown()) clean=false;
    aura_c6_bind_dsp(NULL);
    if (!give(&dsp,AURA_C6_DSP_BYTES)) clean=false;
    if (!model_releasable() || (arena && (!aura_c6_bank_proven() ||
        !give(&arena,AURA_C6_MODEL_BYTES)))) clean=false;
    proof=NULL;
    bool failed=c6_session.failed || !clean;
    if (!arena && !dsp) broker=(aura_c6_memory_t){0};
    memset(&c6_session,0,sizeof c6_session);
    c6_session.failed=failed;
    atomic_store(&c6_cancel,false);
    return failed ? AURA_C6_CLEANUP : AURA_C6_OK;
}

static void *claim(void *p,size_t n) { (void)p;return malloc(n); }
static bool release(void *p,void *v,size_t n) { (void)p;(void)n;free(v);return true; }

aura_c6_status_t aura_c6_start(aura_c6_plan_t plan)
{
    const aura_c6_memory_t memory={NULL,claim,release};
    return aura_c6_start_owned(plan,&memory);
}

static aura_c6_status_t fail_session(aura_c6_status_t cause);
static bool fits(const void *p,size_t n)
{ return p && (uintptr_t)p<=UINTPTR_MAX-n; }
static bool overlaps(uintptr_t a,size_t an,uintptr_t b,size_t bn)
{ return a<=b ? b-a<an : a-b<bn; }
// Legacy diagnostic owners supply non-revocable private synthetic memory.
static bool private_storage(void *u,void *p,size_t n)
{ (void)u;return p==arena && n==AURA_C6_MODEL_BYTES; }
aura_c6_status_t aura_c6_start_owned(aura_c6_plan_t plan,const aura_c6_memory_t *owner)
{ return aura_c6_start_checked(plan,owner,private_storage); }

aura_c6_status_t aura_c6_start_checked(aura_c6_plan_t plan,const aura_c6_memory_t *owner,
                                       aura_c6_access_t access)
{
    if (c6_session.failed) return AURA_C6_CLEANUP;
    if (c6_session.running) return AURA_C6_BUSY;
    if (plan!=AURA_C6_FULL && plan!=AURA_C6_RESTRICTED) return AURA_C6_INVALID;
    if (!owner || !owner->claim || !owner->release || !access) return AURA_C6_INVALID;
    proof=access;
    broker=*owner;
    atomic_store(&c6_cancel,false);
    c6_session.running=true;
    c6_session.limited=plan==AURA_C6_RESTRICTED;
    arena=broker.claim(broker.user,AURA_C6_MODEL_BYTES);
    if (arena && !fits(arena,AURA_C6_MODEL_BYTES)) {
        c6_session.failed=true;
        c6_session.running=false;
        return AURA_C6_CLEANUP;
    }
    if (!arena || (uintptr_t)arena%_Alignof(uint32_t)) return fail_session(AURA_C6_MEMORY);
    if (!aura_c6_bank_proven()) return fail_session(AURA_C6_CLEANUP);
    dsp=broker.claim(broker.user,AURA_C6_DSP_BYTES);
    if (!dsp) return fail_session(AURA_C6_MEMORY);
    uintptr_t a=(uintptr_t)arena,b=(uintptr_t)dsp;
    if (!fits(dsp,AURA_C6_DSP_BYTES) || overlaps(a,AURA_C6_MODEL_BYTES,b,AURA_C6_DSP_BYTES)) {
        // A broken broker cannot be trusted to free aliased grants twice.
        c6_session.failed=true;
        c6_session.running=false;
        return AURA_C6_CLEANUP;
    }
    if (b%_Alignof(float)) {
        if (!give(&dsp,AURA_C6_DSP_BYTES)) {
            c6_session.failed=true;
            c6_session.running=false;
            (void)give(&arena,AURA_C6_MODEL_BYTES);
            return AURA_C6_CLEANUP;
        }
        return fail_session(AURA_C6_MEMORY);
    }
    memset(dsp,0,AURA_C6_DSP_BYTES);
    aura_c6_bind_dsp(dsp);
    spectrum_init();
    if (cancelled()) return fail_session(AURA_C6_CANCELLED);
    if (!aura_c6_bank_proven()) return fail_session(AURA_C6_CLEANUP);
    if (!model_start(arena,c6_session.limited))
        return fail_session(cancelled()?AURA_C6_CANCELLED:AURA_C6_INPUT);
    return AURA_C6_OK;
}

static aura_c6_status_t fail_session(aura_c6_status_t cause)
{
    if (cause==AURA_C6_CLEANUP) c6_session.failed=true;
    return aura_c6_stop()==AURA_C6_OK ? cause : AURA_C6_CLEANUP;
}

aura_c6_status_t aura_c6_result(uint64_t timestamp_us, aura_c6_frame_t *out)
{
    // Never zero or publish through an alias of a pinned or quarantined grant.
    if (out && (!fits(out,sizeof *out) ||
        (arena && overlaps((uintptr_t)out,sizeof *out,(uintptr_t)arena,AURA_C6_MODEL_BYTES)) ||
        (dsp && overlaps((uintptr_t)out,sizeof *out,(uintptr_t)dsp,AURA_C6_DSP_BYTES)))) {
        if (c6_session.failed) return AURA_C6_CLEANUP;
        return c6_session.running ? fail_session(AURA_C6_INVALID) : AURA_C6_INVALID;
    }
    if (out) memset(out,0,sizeof *out);
    if (c6_session.failed) return AURA_C6_CLEANUP;
    if (!c6_session.running) return AURA_C6_IDLE;
    if (cancelled()) return fail_session(AURA_C6_CANCELLED);
    const uint32_t seq=c6_session.seq;
    const unsigned index=seq%AURA_C6_TILES;
    // Match the P4 worker's maximum gap and maximum sweep span. Never begin
    // a sweep that would wrap its sequence counter before publication.
    if (!out || timestamp_us<=c6_session.last ||
        (seq && timestamp_us-(index ? c6_session.first : c6_session.last)>2000000u) ||
        (!index && seq>UINT32_MAX-AURA_C6_TILES)) return fail_session(AURA_C6_INVALID);
    if (!index) c6_session.first=timestamp_us;
    aura_tile_t tile=band_tile(index,c6_session.limited);
    aura_frame_t encoded;
    bool valid=model_tile(tile,seq,timestamp_us,&encoded);
    if (!spectrum_scratch_clean()) return fail_session(AURA_C6_CLEANUP);
    if (cancelled()) return fail_session(AURA_C6_CANCELLED);
    if (!valid) return fail_session(AURA_C6_INPUT);
    memcpy(out->bytes,encoded.bytes,sizeof encoded);
    c6_session.last=timestamp_us;
    ++c6_session.seq;
    return AURA_C6_OK;
}
