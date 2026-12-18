// SPDX-License-Identifier: AGPL-3.0-only
// Scheduling points are explicit. Real vendor dispatch and both endpoint
// implementations run unchanged except the native scheduler hooks.
#include "freertos/task.h"
static unsigned created,deleted,tasks_running,create_denial;
static size_t task_live;
static bool claimed,shifted,deny_tasks,deny_bank;
bool cp_test_registry_denial;
static bool lost_lease;
static unsigned leases,returns,pin_test,unlock_test,guard_failures;
static TaskHandle_t last_park;
static uint8_t *delayed;
static _Alignas(16) uint8_t backing[AURA_RX_BANK_BYTES+16];
static _Alignas(16) uint8_t elsewhere[AURA_RX_BANK_BYTES];
static bool wrong_address,fragmented,alloc_failure;

TaskHandle_t xTaskCreateStatic(void (*fn)(void *),const char *name,size_t n,void *arg,
                              int priority,StackType_t *stack,StaticTask_t *tcb)
{
    assert(task_live && tcb && fn && name && !arg && priority>0 && stack);
    if (create_denial && --create_denial==0) return NULL;
    assert(n==4096 || n==6144);
    tcb->state=eRunning;
    memset(stack,0xa5,n);
    ++created;++tasks_running;
    return tcb;
}
void vTaskDelete(TaskHandle_t h)
{
    assert(h && h->state!=eDeleted && tasks_running);
    assert(aura_cp_state()==ACP_IDLE || h->state==eSuspended);
    h->state=eDeleted;
    ++deleted;--tasks_running;
}
void cp_test_park(TaskHandle_t h)
{
    assert(h && h->state!=eDeleted);
    h->state=eSuspended;
    last_park=h;
}
static void *task_loan(void *u,size_t n)
{
    if (n==AURA_C6_DSP_BYTES) return loan(u,n);
    assert(n==aura_cp_task_bytes() && !task_live);
    if (deny_tasks) return NULL;
    void *p=_aligned_malloc(n,16);
    assert(p);task_live=n;
    return p;
}
static bool task_return(void *u,void *p,size_t n)
{
    if (n==AURA_C6_DSP_BYTES) return give(u,p,n);
    assert(task_live==n && !tasks_running);
    for (size_t j=0;j<n;++j) assert(!((uint8_t*)p)[j]);
    _aligned_free(p);task_live=0;
    return true;
}
static bool bank_claim(void *u)
{
    (void)u;
    if (deny_bank || claimed) return false;
    claimed=true;
    return true;
}
static void *bank_alloc(void *u,size_t n)
{
    (void)u;assert(claimed && n==sizeof backing-16 && !c6_live);
    if (fragmented || alloc_failure) {
        size_t spans[2]={fragmented ? n/2 : 0,fragmented ? n/2 : 0};
        assert(spans[0]<n && spans[1]<n);
        return NULL;
    }
    memset(backing,0x33,sizeof backing);
    c6_live=n;++leases;
    if (wrong_address) { memset(elsewhere,0x55,n); return elsewhere; }
    return backing+(shifted ? 4 : 0);
}
static bool independent(void *u,void *p,size_t n)
{
    return claimed && !lost_lease && p==backing && proof(u,p,n);
}
static bool bank_return(void *u,void *p,size_t n)
{
    (void)u;assert(claimed && c6_live==n && n==131072);
    assert(p==(wrong_address ? elsewhere : backing+(shifted ? 4 : 0)));
    if (wrong_address) for (size_t j=0;j<n;++j) assert(elsewhere[j]==0x55);
    for (size_t i=0;i<sizeof backing;++i)
        assert(backing[i]==((shifted || wrong_address || i>=n) ? 0x33 : 0));
    c6_live=0;++returns;
    return true;
}
static bool bank_drop(void *u)
{ (void)u;assert(claimed && !c6_live);claimed=false;return true; }
static void bank_inhibit(void *u) { (void)u;++guard_failures; }
static aura_cp_config_t configuration(void)
{
    return (aura_cp_config_t){
        .ticket=stream.ticket,.keys=stream.keys,.idle_us=500000,
        .memory={NULL,task_loan,task_return},
        .bank={NULL,bank_claim,bank_alloc,independent,bank_return,bank_drop,
               bank_inhibit,(uintptr_t)backing}
    };
}
static void join_tasks(void)
{
    aura_cp_metrics_t m;
    aura_cp_metrics(&m);
    assert(m.generation==gen && !m.sending && m.task_bytes==task_live);
    assert(!aura_cp_reap(gen+1));
    aura_cp_sender_once();
    // Model preemption just after a completion flag but before suspension.
    last_park->state=eRunning;
    assert(!aura_cp_reap(gen) && task_live && tasks_running==2);
    last_park->state=eSuspended;
    bool ok=aura_cp_reap(gen);
    assert(ok==(aura_cp_state()==ACP_IDLE));
    aura_cp_metrics(&m);assert(!m.task_bytes && !m.registered && !m.readers);
    assert(!tasks_running && created==deleted);
}
void cp_test_pinned(void)
{
    if (!pin_test) return;
    pin_test=0;
    assert(aura_cp_cancel(gen));
    aura_cp_worker_once();aura_cp_sender_once();
    assert(!aura_cp_reap(gen));
    aura_cp_metrics_t m;
    aura_cp_metrics(&m);
    assert(m.source_closed && m.readers==1 && !m.registered && !c6_live && task_live);
}
static void (*after_registry_copy)(void);
void cp_test_after_unlock(void)
{
    if (after_registry_copy) after_registry_copy();
    if (!unlock_test) return;
    // The real registry has already copied its callback and cookie. Close and
    // restart before that callback executes. Match the NEW ticket bytes too.
    unlock_test=0;
    assert(!aura_live_stop(&live));drained();
    assert(!start_secure());
    memcpy(delayed+4,stream.ticket.id,16);
}
static void cycles(void)
{
    now=1;
    deny_tasks=true;assert(start_secure()==SGSA_NOT_READY);drained();deny_tasks=false;
    for (unsigned j=1;j<=2;++j) {
        create_denial=j;
        assert(start_secure()==SGSA_NOT_READY);drained();
    }
    assert(eh_cp_feat_peer_data_register_callback(0,unrelated,&other_calls)==ESP_OK);
    assert(start_secure()==SGSA_NOT_READY);drained();
    assert(eh_cp_feat_peer_data_register_callback(0,NULL,NULL)==ESP_OK);
    shifted=true;assert(start_secure()==SGSA_NOT_READY);drained();shifted=false;
    deny_bank=true;assert(start_secure()==SGSA_NOT_READY);drained();deny_bank=false;
    check_unrelated();
    uint8_t q[64]={0};
    assert(!start_secure());
    aura_cp_metrics_t before,after;
    aura_cp_metrics(&before);
    delayed=q;unlock_test=1;
    eh_cp_feat_peer_data_dispatch(AURA_CP_ROUTE,q,64);
    aura_cp_metrics(&after);
    assert(!unlock_test && after.queued==before.queued && after.stale==before.stale+1);
    good(6);
    pin_test=1;
    memcpy(q+4,stream.ticket.id,16);
    eh_cp_feat_peer_data_dispatch(AURA_CP_ROUTE,q,64);
    assert(!pin_test && aura_cp_state()==ACP_DRAINING);
    assert(!aura_live_stop(&live));drained();
    printf("PASS early failures, exact bank, shifted grant untouched, duplicate owner denial, dispatched and pinned callbacks\n");
    unsigned first=created,first_posts=posted,first_leases=leases,w=checks_wifi,b=checks_ble;
    size_t active=0,recovery=0;
    for (unsigned j=0;j<1000;++j) {
        limited=j%2;scene=j%4;
        assert(!start_secure());
        assert(claimed && !bank_claim(NULL));
        assert(c6_live==141828 && task_live==aura_cp_task_bytes() && tasks_running==2);
        active=c6_live+task_live;
        good(6);
        const aura_live_frame_t *v;
        aura_live_token_t t;
        assert(aura_live_frame_acquire_latest(live,&v,&t));
        assert(t.generation==gen && t.frame_id==1 && v->bins==535 && v->channel_count==17);
        assert(aura_cp_cancel(gen));
        aura_cp_worker_once();
        assert(!c6_live && !claimed && task_live && !aura_cp_reap(gen));
        recovery=task_live;
        assert(aura_live_stop(&live)==SGSA_BUSY && !task_live && !tasks_running);
        assert(wifi_seen && ble_seen && closed && !blocked);
        assert(aura_live_frame_release(live,t));
        assert(!aura_live_stop(&live));drained();
        assert(!aura_cp_cancel(gen) && aura_cp_reap(gen));
        aura_cp_metrics(&after);
        assert(!after.readers && !after.registered && !after.task_bytes);
        eh_cp_feat_peer_data_dispatch(AURA_CP_ROUTE,q,64);
        aura_cp_metrics(&before);
        assert(before.stale==after.stale && before.queued==after.queued);
        check_unrelated();
    }
    assert(leases-first_leases==1000 && leases==returns && created-first==2000 &&
           created==deleted && posted-first_posts==1000 && !guard_failures);
    assert(checks_wifi-w==1000 && checks_ble-b==1000);
    printf("PASS cycles=1000 sweeps=1000 frames=6000 tasks_created=2000 tasks_deleted=2000 bank_returns=1000 wifi=1000 ble=1000\n");
    printf("C6 grants idle=0 active=%zu recovery=%zu retired=0 unreleased=0\n",active,recovery);
}

static void barriers(void)
{
    now=1;
    assert(!start_secure());
    good(6);
    assert(aura_cp_cancel(gen));
    aura_cp_worker_once();aura_cp_sender_once();
    cp_test_registry_denial=true;
    assert(!aura_cp_reap(gen) && task_live && tasks_running==2);
    aura_cp_metrics_t m;
    aura_cp_metrics(&m);
    assert(m.registered && m.source_closed && m.readers==0);
    assert(aura_cp_reap(gen) && !task_live);
    assert(!aura_live_stop(&live));drained();
    check_unrelated();
    printf("PASS failed callback removal retained the grant through successful retry\n");
    // Isolated destructive fault in a simulated bank. No access is allowed
    // after ownership loss, even to erase data. No recovery is asserted.
    ++gen;
    started=true;
    stream.ticket.generation=gen;
    assert(!BCryptGenRandom(NULL,stream.ticket.id,16,BCRYPT_USE_SYSTEM_PREFERRED_RNG));
    aura_cp_config_t cfg=configuration();
    assert(aura_cp_begin(&cfg));
    aura_cp_worker_once();
    assert(aura_cp_state()==ACP_ACTIVE && claimed);
    backing[0]=0x57;
    lost_lease=true;
    assert(aura_cp_cancel(gen));
    aura_cp_worker_once();aura_cp_sender_once();
    assert(!aura_cp_reap(gen) && aura_cp_state()==ACP_QUARANTINED);
    assert(!aura_cp_begin(&cfg) && !tasks_running && !task_live && !loans);
    assert(backing[0]==0x57 && claimed && c6_live==131072 && guard_failures==1);
    assert(leases==returns+1);
    printf("PASS lost exclusive proof: simulated bank retained untouched, tasks retired, reopen inhibited\n");
}
