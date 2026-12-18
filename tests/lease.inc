// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_lease.h"
#include "local.h"

static bool managed_lease, short_budget, barrier_denied, ble_late, held_owner;
static bool late_pause, protected_path=true, local_inhibition, quiet_fence;
static unsigned restore_calls, owner_releases, wifi_reads, ble_reads;
static al_profile_t saved={AL_NORMAL,AL_ENABLED,true}, wanted;
static al_observation_t current;
static al_status_t status;
static uint64_t expiry_interval=5000000;

static bool take_owner(void *u,const aus_ticket_t *t,al_snapshot_t *s)
{
    (void)u;
    assert(!held_owner && t->generation==gen && !consent);
    *s=(al_snapshot_t){saved,152692+32768+8192-short_budget,32768,8192};
    held_owner=true;
    quiet_fence=false;
    current=(al_observation_t){saved.policy,saved.ble,saved.wifi,true,false,false,protected_path};
    return true;
}
static bool observe_owner(void *u,uint32_t g,al_observation_t *out)
{
    (void)u;assert(held_owner && g==gen); *out=current;return true;
}
static bool pause_owner(void *u,uint32_t g)
{
    (void)u;assert(held_owner && g==gen);
    if (!late_pause) {
        if (current.ble==AL_ENABLED) current.ble=AL_INITED;
        current.wifi=false;
        current.exclusive=current.queues_empty=true;
    }
    return true;
}
static bool fence_owner(void *u,uint32_t g)
{
    (void)u;assert(g==gen && held_owner && !aura_lease_permits(g));
    current.authorized=false;
    return quiet_fence=!barrier_denied;
}
static bool request_profile(void *u,uint32_t g,al_profile_t t)
{
    (void)u;assert(g==gen && quiet_fence);
    if (current.policy==AL_DEACTIVATED) assert(!t.wifi && t.ble!=AL_ENABLED);
    if (saved.policy==AL_TOR_STRICT) assert(t.policy>=AL_TOR_STRICT);
    if (!current.protected_route && saved.policy==AL_TOR_STRICT) assert(!t.wifi);
    wanted=t;++restore_calls;
    current.wifi=t.wifi;
    current.ble=t.ble;
    return true;
}
static bool observe_wifi(void *u,uint32_t g,al_profile_t t)
{
    (void)u;assert(g==gen && held_owner);++wifi_reads;
    return t.wifi==current.wifi && (t.policy!=AL_TOR_STRICT || current.protected_route);
}
static bool observe_ble(void *u,uint32_t g,al_profile_t t)
{
    (void)u;assert(g==gen && held_owner);++ble_reads;
    return !ble_late && t.ble==current.ble;
}
static bool release_owner(void *u,uint32_t g)
{
    (void)u;assert(g==gen && quiet_fence && held_owner && !c6_live && !task_live);
    assert(!ble_late && aura_cp_state()==ACP_IDLE);
    ++owner_releases;held_owner=false;return true;
}
static void quarantine_owner(void *u,uint32_t g)
{ (void)u;assert(g==gen && held_owner);local_inhibition=true; }

static const al_owner_t supervisor={NULL,timestamp,take_owner,observe_owner,pause_owner,
    fence_owner,request_profile,observe_wifi,observe_ble,release_owner,quarantine_owner};
static bool blocked_reason(void *u,uint32_t g)
{ (void)u;return g==status.generation && status.result==AL_BLOCKED_MEMORY; }
static bool supervised_start(aura_cp_config_t *cfg)
{
    al_result_t r=aura_lease_start(&supervisor,cfg,now+expiry_interval);
    assert(r==AL_OK || r==AL_BLOCKED_MEMORY);
    status=aura_lease_tick();
    assert(!aura_lease_cancel(gen+1));
    if (status.phase==AL_PAUSING) {
        assert(late_pause && !task_live && !claimed);
        now+=AL_RECOVERY_US;status=aura_lease_tick();
    }
    if (status.phase==AL_OPENING) {
        aura_lease_service();
        if (aura_cp_state()==ACP_STARTING) aura_cp_worker_once();
        status=aura_lease_tick();
    }
    return status.phase==AL_SCANNING;
}
static bool supervised_stop(void)
{
    (void)aura_lease_cancel(gen);
    for (unsigned j=0;j<10;++j) {
        status=aura_lease_tick();
        if (status.phase==AL_CLOSED || status.phase==AL_INHIBITED) break;
        if (aura_cp_state()==ACP_ACTIVE || aura_cp_state()==ACP_STARTING) aura_cp_worker_once();
        if (aura_cp_state()==ACP_DRAINING) aura_cp_sender_once();
        aura_lease_service();
        now+=5000;
    }
    return status.phase==AL_CLOSED && status.wifi_verified && status.ble_verified;
}
static void end_scan(al_result_t result)
{
    assert(aura_live_stop(&live)==SGSA_OK);
    drained();
    assert(status.phase==AL_CLOSED && status.result==result && !held_owner);
    assert(!aura_lease_cancel(gen));
    check_unrelated();
}
static void starve_registration(void)
{
    after_registry_copy=NULL;
    assert(aura_cp_state()==ACP_IDLE && task_live && !c6_live);
    now+=AL_STALL_US;
    status=aura_lease_tick();
    assert(status.phase==AL_RECOVERING && status.result==AL_STALLED && quiet_fence);
    assert(!aura_lease_permits(gen) && task_live && held_owner);
}
static void lease_tests(void)
{
    now=100;managed_lease=true;stream.blocked_memory=blocked_reason;
    al_snapshot_t s={saved,SIZE_MAX,SIZE_MAX,1};
    size_t bytes;
    assert(!aura_lease_budget(&s,&bytes));
    s.retained_ble=0;assert(!aura_lease_budget(&s,&bytes));
    s.retained_ble=32768;s.reserve=8192;
    assert(aura_lease_budget(&s,&bytes) && bytes==193652);
    aura_bank_t b={0};aura_cp_config_t cfg=configuration();
    assert(!aura_bank_init(&b,&cfg.bank,4));
    bool *faults[]={&short_budget,&deny_tasks,&deny_bank,&wrong_address,&shifted,&fragmented,&alloc_failure};
    for (unsigned i=0;i<sizeof faults/sizeof faults[0];++i) {
        *faults[i]=true;
        assert(start_secure()==SGSA_NO_MEMORY);
        assert(status.result==AL_BLOCKED_MEMORY && !held_owner && !guard_failures);
        drained();*faults[i]=false;
    }
    denies=4;assert(start_secure()==SGSA_NO_MEMORY);drained();denies=0;
    assert(leases==returns);
    puts("PASS BLOCKED_MEMORY retained BLE, overflow, task, owner, wrong region, partial overlap, fragments, NULL, DSP");
    late_pause=true;assert(start_secure()==SGSA_NOT_READY);drained();late_pause=false;
    assert(status.result==AL_STALLED);
    after_registry_copy=starve_registration;
    assert(start_secure()==SGSA_NOT_READY);drained();
    assert(!after_registry_copy && status.result==AL_STALLED && !held_owner);
    puts("PASS watchdog revoked registration while Hosted lifecycle executor was suspended");
    assert(!start_secure());
    for (unsigned i=0;i<6;++i) {
        good(1);
        assert(aura_lease_tick().phase==AL_SCANNING);
    }
    assert(posted==1);
    end_scan(AL_CANCELLED);
    assert(aura_lease_start(&supervisor,&(aura_cp_config_t){.ticket=stream.ticket,.idle_us=500000},now+1)==AL_DENIED);
    assert(!start_secure());
    for (unsigned j=1;j<=10;++j) {
        now+=50000;
        if (j<10) aura_cp_worker_once();
        status=aura_lease_tick();
    }
    assert(status.result==AL_LINK_LOST && quiet_fence && c6_live);
    end_scan(AL_LINK_LOST);
    assert(!start_secure());
    unsigned requests=restore_calls;
    barrier_denied=true;
    now+=AL_STALL_US;
    status=aura_lease_tick();
    assert(status.result==AL_STALLED && restore_calls==requests && c6_live);
    barrier_denied=false;
    status=aura_lease_tick();
    assert(restore_calls==requests+1 && held_owner && task_live && c6_live);
    end_scan(AL_STALLED);
    expiry_interval=20000;assert(!start_secure());now+=20000;
    status=aura_lease_tick();end_scan(AL_EXPIRED);expiry_interval=5000000;
    assert(!start_secure());current.authorized=false;status=aura_lease_tick();end_scan(AL_EXPIRED);
    assert(!start_secure());--now;status=aura_lease_tick();end_scan(AL_CLOCK);
    assert(!start_secure());current.queues_empty=false;status=aura_lease_tick();end_scan(AL_INTERRUPTED);
    assert(!start_secure());model_test_fault(CANCEL_TRIGGER);now+=10000;
    assert(aura_live_tick(&live,now)==SGSA_SOURCE);
    model_test_fault(0);drained();assert(!held_owner);
    puts("PASS authenticated six-tile sweep, stale/expired generation, lost P4, stalled worker, late fence, rollback, queue loss, interrupted trigger");
    saved=(al_profile_t){AL_DEACTIVATED,AL_IDLE,false};
    assert(!start_secure());end_scan(AL_CANCELLED);
    assert(wanted.ble==AL_IDLE && !wanted.wifi);
    saved=(al_profile_t){AL_TOR_STRICT,AL_ENABLED,true};
    assert(!start_secure());end_scan(AL_CANCELLED);
    assert(wanted.policy==AL_TOR_STRICT && wanted.ble==AL_ENABLED && wanted.wifi);
    assert(!start_secure());current.policy=AL_DEACTIVATED;
    status=aura_lease_tick();end_scan(AL_INTERRUPTED);
    assert(wanted.policy==AL_DEACTIVATED && wanted.ble==AL_INITED && !wanted.wifi);
    assert(!start_secure());current.protected_route=false;
    status=aura_lease_tick();assert(!status.wifi_verified && held_owner);
    current.protected_route=true;
    end_scan(AL_INTERRUPTED);
    puts("PASS reversible ENABLED/INITED, preserve IDLE, Deactivated, TOR_STRICT, stricter mid-session policy");
    assert(!start_secure());ble_late=true;
    assert(aura_lease_cancel(gen));status=aura_lease_tick();
    assert(status.wifi_verified && !status.ble_verified && held_owner);
    aura_cp_worker_once();aura_cp_sender_once();aura_lease_service();
    now+=AL_RECOVERY_US;
    status=aura_lease_tick();
    assert(status.phase==AL_INHIBITED && local_inhibition && held_owner);
    assert(aura_live_stop(&live)==SGSA_RESTORE);drained();
    assert(wifi_reads==ble_reads && !task_live && !c6_live && !claimed && blocked);
    printf("PASS independent restoration denial, inhibited after deadline, releases=%u wifi=%u ble=%u\n",
           owner_releases,wifi_reads,ble_reads);
}
