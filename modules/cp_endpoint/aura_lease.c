// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_lease.h"
#include "aura_boot.h"
#include <stdatomic.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

// Only job, permit and cancellation cross tasks. Job completion publishes
// service results. No callback into Hosted on the independent watchdog path.
enum { QUIET, OPEN, OPENING, LIVE, DENIED, JOIN, JOINING, JOINED, UNSAFE };
static atomic_uint job, permit, cancellable;
static struct {
    al_owner_t ops;
    aura_cp_config_t cfg;
    al_status_t status;
    al_profile_t target;
    uint64_t last, expiry, progress, contact, recovery;
    uint32_t heartbeat, authenticated;
    bool restoring, fenced;
} lease;
#define OWNER lease.ops
#define USER OWNER.user
#define STATUS lease.status
#define GEN STATUS.generation

bool aura_lease_budget(const al_snapshot_t *s,size_t *required)
{
    size_t base=AURA_RX_BANK_BYTES+AURA_C6_DSP_BYTES+aura_cp_task_bytes();
    if (!s || !required || (s->profile.ble!=AL_IDLE && !s->retained_ble) ||
        s->retained_ble>SIZE_MAX-base || s->reserve>SIZE_MAX-base-s->retained_ble)
        return false;
    *required=base+s->retained_ble+s->reserve;
    return s->pool>=*required; // necessary only, never substitutes for the bank lease
}

bool aura_lease_permits(uint32_t generation)
{
#ifdef AURA_CP_NATIVE
    // Legacy unit fixtures run without a supervisor in their own test process.
    if (!OWNER.take) return true;
#endif
    return generation && atomic_load(&permit)==generation;
}

void aura_lease_service(void)
{
    unsigned expected=OPEN;
    if (atomic_compare_exchange_strong(&job,&expected,OPENING)) {
        bool ok=aura_cp_begin(&lease.cfg);
        atomic_store(&job,ok ? LIVE : aura_cp_state()==ACP_IDLE ? DENIED : UNSAFE);
        // A blocked registration can return after watchdog inhibition. A
        // revoked open must still be joined by this independent executor.
        if (ok && !atomic_load(&permit)) {
            unsigned live=LIVE;
            atomic_compare_exchange_strong(&job,&live,JOIN);
        }
        return;
    }
    expected=JOIN;
    if (!atomic_compare_exchange_strong(&job,&expected,JOINING)) return;
    (void)aura_cp_cancel(lease.cfg.ticket.generation);
    bool joined=aura_cp_reap(lease.cfg.ticket.generation);
    atomic_store(&job,joined ? JOINED : aura_cp_state()==ACP_QUARANTINED ? UNSAFE : JOIN);
}

static void revoke(al_result_t cause,uint64_t now)
{
    atomic_store(&permit,0);
    atomic_store(&cancellable,0);
    aura_cp_trip(GEN);
    STATUS.phase=AL_RECOVERING;
    STATUS.result=cause;
    lease.recovery=now;
    // The independent barrier also prevents late starts when open is blocked.
    lease.fenced=OWNER.fence(USER,GEN);
}

static bool policy_ok(al_policy_t p)
{ return p==AL_NORMAL || p==AL_TOR_STRICT || p==AL_DEACTIVATED; }

static void tighten(al_policy_t p)
{
    if (!policy_ok(p)) p=AL_DEACTIVATED;
    if (p>lease.target.policy) {
        lease.target.policy=p;
        lease.restoring=false;
        STATUS.wifi_verified=STATUS.ble_verified=false;
    }
    if (lease.target.policy==AL_DEACTIVATED) {
        lease.target.wifi=false;
        if (lease.target.ble==AL_ENABLED) lease.target.ble=AL_INITED;
    }
}

al_result_t aura_lease_start(const al_owner_t *o,const aura_cp_config_t *cfg,uint64_t expires)
{
#ifdef ESP_PLATFORM
    if (!aura_boot_held()) return AL_DENIED;
#endif
    if (!o || !cfg || !o->clock_us || !o->take || !o->observe || !o->pause ||
        !o->fence || !o->restore || !o->wifi_matches || !o->ble_matches ||
        !o->release || !o->inhibit || !cfg->ticket.generation ||
        cfg->ticket.generation<=GEN || cfg->idle_us<AL_PERIOD_MS*2000u || cfg->idle_us>1500000 ||
        aura_cp_state()!=ACP_IDLE || (STATUS.phase!=AL_OFF && STATUS.phase!=AL_CLOSED))
        return AL_DENIED;
    uint64_t now=o->clock_us(o->user);
    al_snapshot_t s={0};
    if (expires<=now || !o->take(o->user,&cfg->ticket,&s)) return AL_DENIED;
    memset(&lease,0,sizeof lease);
    OWNER=*o;
    lease.cfg=*cfg;
    GEN=cfg->ticket.generation;
    STATUS.phase=AL_PAUSING;
    lease.last=lease.progress=lease.contact=now;
    lease.expiry=expires;
    lease.target=s.profile;
    atomic_store(&job,QUIET);
    atomic_store(&cancellable,GEN);
    size_t required;
    if (!policy_ok(s.profile.policy) || (unsigned)s.profile.ble>AL_ENABLED ||
        (s.profile.policy==AL_DEACTIVATED && (s.profile.wifi || s.profile.ble==AL_ENABLED))) {
        lease.target=(al_profile_t){AL_DEACTIVATED,s.profile.ble==AL_IDLE ? AL_IDLE : AL_INITED,false};
        revoke(AL_DENIED,now);
    } else if (!aura_lease_budget(&s,&required)) revoke(AL_BLOCKED_MEMORY,now);
    else if (!OWNER.pause(USER,GEN)) revoke(AL_INTERRUPTED,now);
    return STATUS.result;
}

bool aura_lease_cancel(uint32_t generation)
{
    return generation && atomic_compare_exchange_strong(&cancellable,&generation,0);
}

static void recover(uint64_t now,bool observed,bool route_safe)
{
    unsigned expected=OPEN;
    atomic_compare_exchange_strong(&job,&expected,QUIET);
    unsigned work=atomic_load(&job);
    if (work==LIVE) {
        aura_cp_trip(GEN);
        atomic_store(&job,JOIN);
    }
    if (!lease.fenced) lease.fenced=OWNER.fence(USER,GEN);
    if (!route_safe) {
        // Never request an unrestricted reconnect while containment is unknown.
        lease.restoring=false;
        STATUS.wifi_verified=STATUS.ble_verified=false;
        if (lease.fenced) {
            al_profile_t off={AL_DEACTIVATED,lease.target.ble==AL_IDLE ? AL_IDLE : AL_INITED,false};
            (void)OWNER.restore(USER,GEN,off);
        }
    } else if (lease.fenced) {
        if (!lease.restoring) lease.restoring=OWNER.restore(USER,GEN,lease.target);
        if (lease.restoring) {
            STATUS.wifi_verified=OWNER.wifi_matches(USER,GEN,lease.target);
            STATUS.ble_verified=OWNER.ble_matches(USER,GEN,lease.target);
        }
    }
    bool done=work==QUIET || work==DENIED || work==JOINED;
    if (work==UNSAFE || now<lease.recovery || now-lease.recovery>=AL_RECOVERY_US) {
        OWNER.inhibit(USER,GEN);
        STATUS.phase=AL_INHIBITED;
        STATUS.result=AL_RECOVERY_FAILED;
    } else if (done && observed && lease.fenced && STATUS.wifi_verified &&
               STATUS.ble_verified && OWNER.release(USER,GEN)) {
        STATUS.phase=AL_CLOSED;
        memset(&lease.cfg,0,sizeof lease.cfg);
    }
}

al_status_t aura_lease_tick(void)
{
    if (STATUS.phase==AL_OFF || STATUS.phase==AL_CLOSED) return STATUS;
    uint64_t now=OWNER.clock_us(USER);
    al_observation_t v={0};
    bool observed=OWNER.observe(USER,GEN,&v) && policy_ok(v.policy) && (unsigned)v.ble<=AL_ENABLED;
    bool policy_changed=!observed || v.policy!=lease.target.policy;
    tighten(observed ? v.policy : AL_DEACTIVATED);
    bool route_safe=observed && (lease.target.policy!=AL_TOR_STRICT || v.protected_route);
    if (STATUS.phase==AL_INHIBITED) {
        // Never reopen, but permit late joins and a safe restoration retry.
        if (atomic_load(&job)==LIVE) { aura_cp_trip(GEN); atomic_store(&job,JOIN); }
        if (!lease.fenced) lease.fenced=OWNER.fence(USER,GEN);
        if (lease.fenced && (!lease.restoring || !route_safe)) {
            al_profile_t off={AL_DEACTIVATED,lease.target.ble==AL_IDLE ? AL_IDLE : AL_INITED,false};
            lease.restoring=OWNER.restore(USER,GEN,off);
        }
        return STATUS;
    }
    if (STATUS.phase!=AL_RECOVERING) {
        unsigned work=atomic_load(&job);
        aura_cp_metrics_t m;
        aura_cp_metrics(&m);
        al_ble_t suspended=lease.target.ble==AL_ENABLED ? AL_INITED : lease.target.ble;
        bool quiet=!v.wifi && v.ble==suspended && v.exclusive && v.queues_empty;
        if (now<lease.last) revoke(AL_CLOCK,now);
        else if (now>=lease.expiry || !v.authorized) revoke(AL_EXPIRED,now);
        else if (policy_changed || (v.policy==AL_TOR_STRICT && !v.protected_route))
            revoke(AL_INTERRUPTED,now);
        else if (!atomic_load(&cancellable)) revoke(AL_CANCELLED,now);
        else if (work==DENIED || work==UNSAFE ||
                 (work==LIVE && (m.generation!=GEN || m.reason!=ACP_NONE ||
                                 aura_cp_state()==ACP_DRAINING))) {
            revoke(m.reason==ACP_BLOCKED_MEMORY ? AL_BLOCKED_MEMORY :
                   m.reason==ACP_WATCHDOG ? AL_LINK_LOST : AL_INTERRUPTED,now);
        } else if (STATUS.phase==AL_PAUSING) {
            if (now-lease.progress>=AL_RECOVERY_US) revoke(AL_STALLED,now);
            else if (quiet) {
                lease.progress=lease.contact=now;
                lease.heartbeat=m.heartbeat;
                lease.authenticated=m.authenticated;
                STATUS.phase=AL_OPENING;
                atomic_store(&permit,GEN);
                atomic_store(&job,OPEN);
            }
        } else if (!quiet) revoke(AL_INTERRUPTED,now);
        else if (now-lease.progress>=AL_STALL_US) revoke(AL_STALLED,now);
        else if (now-lease.contact>=lease.cfg.idle_us) revoke(AL_LINK_LOST,now);
        else if (work==LIVE) {
            if (m.heartbeat!=lease.heartbeat) {
                lease.heartbeat=m.heartbeat;
                lease.progress=now;
            }
            if (m.authenticated!=lease.authenticated) {
                lease.authenticated=m.authenticated;
                lease.contact=now;
            }
            if (aura_cp_state()==ACP_ACTIVE) STATUS.phase=AL_SCANNING;
        }
    }
    if (STATUS.phase==AL_RECOVERING) recover(now,observed,route_safe);
    lease.last=now;
    return STATUS;
}

#ifdef ESP_PLATFORM
al_status_t aura_lease_run(void)
{
    for (;;) {
        al_status_t s=aura_lease_tick();
        if (s.phase==AL_OFF || s.phase==AL_CLOSED || s.phase==AL_INHIBITED) return s;
        vTaskDelay(pdMS_TO_TICKS(AL_PERIOD_MS));
    }
}
#endif
