// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_cp_endpoint.h"
#include "aura_lease.h"
#include "eh_cp_feat_peer_data.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_memory_utils.h"
#if !CONFIG_IDF_TARGET_ESP32C6 || !CONFIG_FREERTOS_UNICORE || !CONFIG_ESP_HOSTED_CP_FEAT_PEER_DATA_READY || !CONFIG_ESP_HOSTED_CP_RPC_V2 || CONFIG_ESP_HOSTED_AUTO_CALL_INIT_BEFORE_APP_MAIN
#error "Require single-core C6 with manual Hosted startup and RPC V2 peer data"
#endif
#define STEP static
#elif defined(AURA_CP_NATIVE)
#define STEP
#else
#error "C6 or native endpoint fixture required"
#endif
_Static_assert(ATOMIC_INT_LOCK_FREE==2 && AURA_C6_SINGLE_BANK==1,"lock-free single bank");
_Static_assert(AUS_QUERY==64 && AUS_RESPONSE==356 && AUS_PAYLOAD==292,"wire mismatch");
_Static_assert(AURA_RX_BANK_ADDR==0x40840000u && AURA_RX_BANK_BYTES==131072,"bank mismatch");

enum { EMPTY, WRITING, READY, READING };
typedef struct {
    _Alignas(16) StackType_t control[AURA_CP_WORKER_STACK/sizeof(StackType_t)];
    _Alignas(16) StackType_t sender[AURA_CP_SEND_STACK/sizeof(StackType_t)];
    StaticTask_t control_tcb,sender_tcb;
    uint8_t input[AUS_QUERY],output[AUS_RESPONSE];
} task_block_t;

// Only this anchor may be accessed before callback admission. The SDK may
// invoke a saved callback after it has removed the entry from its registry.
static struct {
    aura_cp_platform_t platform;
    aura_cp_config_t cfg;
    aus_source_t source;
    aura_bank_t bank;
    task_block_t *tasks;
    TaskHandle_t control,sender;
    atomic_uint state,reason,generation,readers,rx,tx,epoch;
    atomic_uint queued,sent,stale,overflow,rejected,stopped,source_closed;
    atomic_uint registered,task_bytes,worker_done,sender_done,heartbeat,authenticated;
    bool broken;
} cp;

static void wipe(void *ptr,size_t n)
{
    volatile uint8_t *p=ptr;
    while (n--) *p++=0;
}
static void fault(aura_cp_reason_t reason)
{
    unsigned clean=ACP_NONE;
    atomic_compare_exchange_strong(&cp.reason,&clean,reason);
}
aura_cp_state_t aura_cp_state(void) { return (aura_cp_state_t)atomic_load(&cp.state); }
size_t aura_cp_task_bytes(void) { return sizeof(task_block_t); }
void aura_cp_metrics(aura_cp_metrics_t *m)
{
    if (!m) return;
    *m=(aura_cp_metrics_t){
        .generation=atomic_load(&cp.generation), .queued=atomic_load(&cp.queued),
        .sent=atomic_load(&cp.sent), .stale=atomic_load(&cp.stale),
        .overflow=atomic_load(&cp.overflow), .rejected=atomic_load(&cp.rejected),
        .stopped=atomic_load(&cp.stopped), .reason=(aura_cp_reason_t)atomic_load(&cp.reason),
        .source_closed=atomic_load(&cp.source_closed)!=0, .sending=atomic_load(&cp.tx)==READING,
        .registered=atomic_load(&cp.registered)!=0, .readers=atomic_load(&cp.readers),
        .task_bytes=atomic_load(&cp.task_bytes),.heartbeat=atomic_load(&cp.heartbeat),
        .authenticated=atomic_load(&cp.authenticated)
    };
}
static void ingress(uint32_t id,const uint8_t *data,size_t len,void *cookie)
{
    // Use the cookie as an integer, never dereference it. Pins span the last
    // notification. The sequentially consistent close precedes the pin test.
    atomic_fetch_add(&cp.readers,1);
    unsigned empty=EMPTY;
    if (id!=AURA_CP_ROUTE || aura_cp_state()!=ACP_ACTIVE ||
        !aura_lease_permits(atomic_load(&cp.generation)) ||
        (uintptr_t)cookie!=atomic_load(&cp.epoch) || atomic_load(&cp.reason)) {
        atomic_fetch_add(&cp.stale,1);
    } else {
#ifdef AURA_CP_NATIVE
        cp_test_pinned();
#endif
        if (!data || len!=AUS_QUERY) {
            atomic_fetch_add(&cp.rejected,1);
            fault(ACP_MALFORMED);
        } else if (memcmp(data+4,cp.cfg.ticket.id,16)) {
            atomic_fetch_add(&cp.stale,1);
        } else if (!atomic_compare_exchange_strong(&cp.rx,&empty,WRITING)) {
            atomic_fetch_add(&cp.overflow,1);
            fault(ACP_OVERFLOW);
        } else {
            memcpy(cp.tasks->input,data,AUS_QUERY);
            atomic_fetch_add(&cp.queued,1);
            atomic_store(&cp.rx,READY);
        }
        if (aura_cp_state()==ACP_ACTIVE) xTaskNotifyGive(cp.control);
    }
    atomic_fetch_sub(&cp.readers,1);
}

static bool separate(const void *p,size_t n,uintptr_t q,size_t len)
{
    uintptr_t a=(uintptr_t)p;
    return a && n<=UINTPTR_MAX-a && len<=UINTPTR_MAX-q && (a+n<=q || q+len<=a);
}
static bool private_span(void *p,size_t n)
{
#ifdef ESP_PLATFORM
    uintptr_t bank=AURA_RX_BANK_ADDR;
#else
    uintptr_t bank=cp.cfg.bank.simulation_bank;
#endif
    if (!separate(p,n,bank,AURA_RX_BANK_BYTES) || !separate(p,n,(uintptr_t)&cp,sizeof cp)) return false;
#ifdef ESP_PLATFORM
    void *last=(uint8_t *)p+n-1;
    return esp_ptr_internal(p) && esp_ptr_internal(last) &&
           esp_ptr_byte_accessible(p) && esp_ptr_byte_accessible(last);
#else
    return true;
#endif
}
static void *loan(void *u,size_t n)
{
    (void)u;
    if (n==AURA_RX_BANK_BYTES) {
        void *bank=(void *)aura_bank_lease(&cp.bank);
        if (!bank) fault(ACP_BLOCKED_MEMORY);
        return bank;
    }
    if (n!=AURA_C6_DSP_BYTES) return NULL;
    void *p=cp.cfg.memory.claim(cp.cfg.memory.user,n);
    if (!p) fault(ACP_BLOCKED_MEMORY);
    if (p && (!private_span(p,n) || !separate(p,n,(uintptr_t)cp.tasks,sizeof *cp.tasks))) {
        cp.broken=true; // ambiguous grant, never scrub or free an alias
        return NULL;
    }
    return p;
}
static bool give(void *u,void *p,size_t n)
{
    (void)u;
    if (n==AURA_RX_BANK_BYTES) return aura_bank_release(&cp.bank,p);
    return n==AURA_C6_DSP_BYTES && cp.cfg.memory.release(cp.cfg.memory.user,p,n);
}
static bool proof(void *u,void *p,size_t n)
{
    (void)u;
    return n==AURA_RX_BANK_BYTES && aura_bank_access(&cp.bank,p);
}

STEP void aura_cp_sender_once(void)
{
    unsigned ready=READY;
    if (atomic_compare_exchange_strong(&cp.tx,&ready,READING)) {
        if (aura_cp_state()==ACP_ACTIVE && !atomic_load(&cp.reason) &&
            aura_lease_permits(atomic_load(&cp.generation))) {
            if (eh_cp_feat_peer_data_send(AURA_CP_ROUTE,cp.tasks->output,AUS_RESPONSE)==ESP_OK)
                atomic_fetch_add(&cp.sent,1);
            else fault(ACP_SEND_FAILED);
        }
        wipe(cp.tasks->output,AUS_RESPONSE);
        atomic_store(&cp.tx,EMPTY);
        if (aura_cp_state()==ACP_ACTIVE) xTaskNotifyGive(cp.control);
    }
    if (aura_cp_state()==ACP_DRAINING) {
        atomic_store(&cp.sender_done,1);
#ifdef AURA_CP_NATIVE
        cp_test_park(cp.sender);
#endif
    }
}
static void drain(void)
{
    atomic_store(&cp.state,ACP_DRAINING);
    bool stopped=aus_source_stop(&cp.source);
    bool ok=stopped && !cp.bank.blocked && !cp.bank.base && !cp.broken;
    if (!ok) {
        cp.broken=true;
        atomic_store(&cp.reason,ACP_CLEANUP_FAILED);
    }
    atomic_store(&cp.source_closed,ok);
    xTaskNotifyGive(cp.sender);
    atomic_store(&cp.worker_done,1);
#ifdef AURA_CP_NATIVE
    cp_test_park(cp.control);
#endif
}
STEP void aura_cp_worker_once(void)
{
    aura_cp_state_t state=aura_cp_state();
    if (state!=ACP_STARTING && state!=ACP_ACTIVE) return;
    if (!aura_lease_permits(atomic_load(&cp.generation))) fault(ACP_WATCHDOG);
    if (atomic_load(&cp.reason)) { drain(); return; }
    uint64_t now=cp.platform.clock_us(cp.platform.user);
    if (state==ACP_STARTING) {
        const aura_c6_memory_t broker={NULL,loan,give};
        if (!aus_source_start(&cp.source,&cp.cfg.ticket,&cp.cfg.keys,&broker,proof,now,cp.cfg.idle_us))
            fault(ACP_OPEN_FAILED);
        else if (!atomic_load(&cp.reason)) atomic_store(&cp.state,ACP_ACTIVE);
    } else if (!aus_source_poll(&cp.source,now)) {
        fault(ACP_WATCHDOG);
    } else if (atomic_load(&cp.tx)==EMPTY && atomic_load(&cp.rx)==READY) {
        size_t n=AUS_RESPONSE;
        bool ok=aus_source_request(&cp.source,cp.tasks->input,AUS_QUERY,now,cp.tasks->output,&n);
        wipe(cp.tasks->input,AUS_QUERY);
        atomic_store(&cp.rx,EMPTY);
        if (!ok || n!=AUS_RESPONSE) {
            atomic_fetch_add(&cp.rejected,1);
            fault(ACP_REJECTED);
        } else if (!atomic_load(&cp.reason)) {
            atomic_fetch_add(&cp.authenticated,1);
            atomic_store(&cp.tx,READY);
            xTaskNotifyGive(cp.sender);
        }
    }
    atomic_fetch_add(&cp.heartbeat,1);
    if (atomic_load(&cp.reason)) drain();
}

static void control_loop(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE,aura_cp_state()==ACP_ACTIVE ? 1 : portMAX_DELAY);
        aura_cp_worker_once();
        if (atomic_load(&cp.worker_done)) for (;;) vTaskSuspend(NULL);
    }
}
static void sender_loop(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
        aura_cp_sender_once();
        if (atomic_load(&cp.sender_done)) for (;;) vTaskSuspend(NULL);
    }
}

static bool quarantine(void)
{
    atomic_store(&cp.reason,ACP_CLEANUP_FAILED);
    atomic_store(&cp.state,ACP_QUARANTINED);
    return false;
}
bool aura_cp_install(const aura_cp_platform_t *ops)
{
    if (!ops || !ops->reserve || !ops->undo_reservation || !ops->clock_us ||
        aura_cp_state()!=ACP_OFF || !ops->reserve(ops->user,AURA_CP_ROUTE)) return false;
    cp.platform=*ops;
    // Probe registration and capacity without keeping an idle callback.
    // Probe cookie 0 is never a session cookie.
    if (eh_cp_feat_peer_data_register_callback(AURA_CP_ROUTE,ingress,NULL)!=ESP_OK) {
        ops->undo_reservation(ops->user,AURA_CP_ROUTE);
        return false;
    }
    if (eh_cp_feat_peer_data_register_callback(AURA_CP_ROUTE,NULL,NULL)!=ESP_OK)
        return quarantine();
    atomic_store(&cp.source_closed,1);
    atomic_store(&cp.state,ACP_IDLE);
    return true;
}

// C6 unicore only. The supervisor deletes OTHER, parked tasks, never itself.
// Unpublished tasks on startup rollback are still waiting for their first signal.
static bool release_tasks(void)
{
    if (cp.control) { vTaskDelete(cp.control); cp.control=NULL; }
    if (cp.sender) { vTaskDelete(cp.sender); cp.sender=NULL; }
    if (cp.tasks) {
        wipe(cp.tasks,sizeof *cp.tasks);
        if (!cp.cfg.memory.release(cp.cfg.memory.user,cp.tasks,sizeof *cp.tasks))
            return quarantine();
        cp.tasks=NULL;
        atomic_store(&cp.task_bytes,0);
    }
    return true;
}
bool aura_cp_begin(const aura_cp_config_t *cfg)
{
    if (!cfg || aura_cp_state()!=ACP_IDLE || !cfg->ticket.generation ||
        cfg->ticket.generation==atomic_load(&cp.generation) ||
        atomic_load(&cp.epoch)==UINT32_MAX || !cfg->idle_us || cfg->idle_us>1500000 ||
        !cfg->memory.claim || !cfg->memory.release ||
        !cfg->keys.authorized || !cfg->keys.acquire || !cfg->keys.release) return false;
    if (!aura_lease_permits(cfg->ticket.generation) ||
        !aura_bank_init(&cp.bank,&cfg->bank,0)) return false;
    atomic_store(&cp.reason,ACP_NONE);
    cp.cfg=*cfg;
    atomic_store(&cp.worker_done,0);
    atomic_store(&cp.sender_done,0);
    atomic_store(&cp.rx,EMPTY);
    atomic_store(&cp.tx,EMPTY);
    cp.tasks=cfg->memory.claim(cfg->memory.user,sizeof *cp.tasks);
    if (!cp.tasks) { fault(ACP_BLOCKED_MEMORY); goto rollback; }
    atomic_store(&cp.task_bytes,sizeof *cp.tasks);
    if (!private_span(cp.tasks,sizeof *cp.tasks) || (uintptr_t)cp.tasks%_Alignof(task_block_t))
        return quarantine();
    wipe(cp.tasks,sizeof *cp.tasks);
    cp.sender=xTaskCreateStatic(sender_loop,"aura_tx",sizeof cp.tasks->sender,NULL,
                                tskIDLE_PRIORITY+3,cp.tasks->sender,&cp.tasks->sender_tcb);
    if (!cp.sender) goto rollback;
    cp.control=xTaskCreateStatic(control_loop,"aura_cp",sizeof cp.tasks->control,NULL,
                                 tskIDLE_PRIORITY+4,cp.tasks->control,&cp.tasks->control_tcb);
    if (!cp.control) goto rollback;
    uintptr_t cookie=atomic_fetch_add(&cp.epoch,1)+1u;
    if (eh_cp_feat_peer_data_register_callback(AURA_CP_ROUTE,ingress,(void *)cookie)!=ESP_OK)
        goto rollback;
    atomic_store(&cp.registered,1);
    atomic_store(&cp.generation,cfg->ticket.generation);
    atomic_store(&cp.reason,ACP_NONE);
    atomic_store(&cp.source_closed,0);
    atomic_store(&cp.state,ACP_STARTING);
    xTaskNotifyGive(cp.control);
    return true;
rollback:
    fault(ACP_OPEN_FAILED);
    if (!release_tasks()) return false;
    wipe(&cp.bank,sizeof cp.bank);
    wipe(&cp.cfg,sizeof cp.cfg);
    return false;
}

void aura_cp_trip(uint32_t generation)
{
    if (generation && generation==atomic_load(&cp.generation) &&
        (aura_cp_state()==ACP_ACTIVE || aura_cp_state()==ACP_STARTING)) {
        fault(ACP_WATCHDOG);
        aura_c6_request_stop();
    }
}
bool aura_cp_cancel(uint32_t generation)
{
    aura_cp_state_t state=aura_cp_state();
    if ((state!=ACP_ACTIVE && state!=ACP_STARTING) || !generation ||
        generation!=atomic_load(&cp.generation)) return false;
    fault(ACP_CANCEL);
    aura_c6_request_stop();
    xTaskNotifyGive(cp.control);
    return true;
}
bool aura_cp_reap(uint32_t generation)
{
    if (!generation || generation!=atomic_load(&cp.generation)) return false;
    if (aura_cp_state()==ACP_IDLE) return true;
    if (aura_cp_state()!=ACP_DRAINING) return false;
    if (atomic_load(&cp.registered)) {
        if (eh_cp_feat_peer_data_register_callback(AURA_CP_ROUTE,NULL,NULL)!=ESP_OK)
            return false; // retry from supervisor, no reclamation
        atomic_store(&cp.registered,0);
    }
    if (atomic_load(&cp.readers) || !atomic_load(&cp.worker_done) ||
        !atomic_load(&cp.sender_done) || atomic_load(&cp.tx)==READING ||
        eTaskGetState(cp.control)!=eSuspended || eTaskGetState(cp.sender)!=eSuspended) return false;
    if (!release_tasks()) return false;
    atomic_fetch_add(&cp.stopped,1);
    if (cp.broken) return quarantine();
    wipe(&cp.bank,sizeof cp.bank);
    wipe(&cp.cfg,sizeof cp.cfg);
    atomic_store(&cp.state,ACP_IDLE);
    return true;
}
