// SPDX-License-Identifier: AGPL-3.0-only
// Share the native synthetic input, bank, storage and UI observers.
#include "magnitude_day.c"
#include "aura_source.h"
#include "aura_hosted.h"
#include "eh_host_feat_peer_data.h"
#include <psapi.h>

static aura_hosted_transport_t hosted;
static aura_secure_stream_t stream;
#ifdef AURA_CP_NATIVE
#include "aura_cp_endpoint.h"
#include "eh_cp_feat_peer_data.h"
static bool wall_time;
static uint64_t max_exchange_us;
_Static_assert(AURA_CP_ROUTE==AURA_HOSTED_ROUTE,"P4/CP ID mismatch");
#else
static aus_source_t source;
#endif
static eh_host_peer_data_cb_t callback;
static void *arg;
static uint8_t secret[32],oldreply[356],oldquery[64];
static BCRYPT_ALG_HANDLE sha;
static uint32_t used[2],loans;
static bool revoked,deny_key,fail_release;
static uint64_t freq;
static HANDLE timer;
static uint64_t micro(void)
{
    LARGE_INTEGER ticks;
    assert(QueryPerformanceCounter(&ticks));
    return (uint64_t)ticks.QuadPart/freq*1000000+((uint64_t)ticks.QuadPart%freq)*1000000/freq;
}
static uint64_t cpu_us(void)
{
    FILETIME a,b,k,u;
    assert(GetProcessTimes(GetCurrentProcess(),&a,&b,&k,&u));
    ULARGE_INTEGER x={.LowPart=k.dwLowDateTime,.HighPart=k.dwHighDateTime};
    ULARGE_INTEGER y={.LowPart=u.dwLowDateTime,.HighPart=u.dwHighDateTime};
    return (x.QuadPart+y.QuadPart)/10;
}
static void until(uint64_t due)
{
    uint64_t t;
    while ((t=micro())<due) {
        LARGE_INTEGER delay;
        delay.QuadPart=-(LONGLONG)(due-t)*10;
        assert(SetWaitableTimer(timer,&delay,0,NULL,NULL,FALSE));
        assert(WaitForSingleObject(timer,2000)==WAIT_OBJECT_0);
    }
}
static uint64_t ms(void *u) { (void)u;return micro()/1000; }
static bool allow(void *u,const aus_ticket_t *t,bool cp)
{
    (void)u;(void)cp;
    return started && !revoked && t->generation==gen && t->restricted==limited;
}
static bool borrow(void *u,const aus_ticket_t *t,bool cp,aus_key_t *k)
{
    if (!allow(u,t,cp) || used[cp]>=t->generation || (deny_key && !cp)) return false;
    used[cp]=t->generation;
    ++loans;*k=secret;return true;
}
static bool retire(void *u,aus_key_t k)
{
    (void)u;assert(k==secret && loans);--loans;return !fail_release;
}
bool aus_native_mac(aus_key_t k,bool verify,const uint8_t *p,size_t n,uint8_t *tag)
{
    assert(k==secret && (n==32 || n==324));
    uint8_t result[32];
    BCRYPT_HASH_HANDLE hash;
    assert(!BCryptCreateHash(sha,&hash,NULL,0,secret,sizeof secret,0));
    assert(!BCryptHashData(hash,(PUCHAR)p,(ULONG)n,0));
    assert(!BCryptFinishHash(hash,result,sizeof result,0));
    assert(!BCryptDestroyHash(hash));
    if (!verify) memcpy(tag,result,32);
    volatile unsigned diff=0;
    for (unsigned j=0;j<32;++j) diff|=tag[j]^result[j];
    return !diff;
}

esp_err_t eh_host_feat_peer_data_init(void) { return ESP_OK; }
esp_err_t eh_host_peer_data_register(uint32_t route,eh_host_peer_data_cb_t cb,void *ctx)
{
    assert(route==AURA_HOSTED_ROUTE && !callback);
    callback=cb;arg=ctx;return ESP_OK;
}
enum { FAULT_BAD_QUERY=1,FAULT_BAD_REPLY,FAULT_SHORT,FAULT_OLD_QUERY,FAULT_OLD_REPLY,FAULT_DUPLICATE,FAULT_WRONG_ROUTE,FAULT_LOST,
       FAULT_SEQUENCE,FAULT_PLAN,FAULT_COUNTER,FAULT_EXPIRE,FAULT_AUTH_LOST,FAULT_CROSS_SESSION,FAULT_INNER,FAULT_DEADLINE,
       FAULT_ID,FAULT_GENERATION,FAULT_WRONG_KEY,FAULT_WRAP };
#ifdef AURA_CP_NATIVE
#include "cp_native.inc"
#include "idle.inc"
#include "lease.inc"
#endif
esp_err_t eh_host_peer_data_send(uint32_t route,const uint8_t *bytes,size_t n)
{
    assert(route==AURA_HOSTED_ROUTE && n==AUS_QUERY && callback);
    uint8_t q[64],p[356];
    size_t len=sizeof p;
    memcpy(q,bytes,n);
    if (transport_fault==FAULT_BAD_QUERY) q[63]^=1;
    if (transport_fault==FAULT_OLD_QUERY) memcpy(q,oldquery,64);
    if (transport_fault==FAULT_SEQUENCE) { q[24]++;assert(aus_native_mac(secret,false,q,32,q+32)); }
    if (transport_fault==FAULT_EXPIRE) {
#ifdef AURA_CP_NATIVE
        now+=500000;
        aura_cp_worker_once();
        join_tasks();
        assert(aura_cp_state()==ACP_IDLE && !c6_live);
#else
        assert(!aus_source_poll(&source,source.activity_us+source.idle_us));
#endif
        return ESP_FAIL;
    }
    if (transport_fault==FAULT_AUTH_LOST) revoked=true;
    if (transport_fault==FAULT_DEADLINE) { now+=100000;return ESP_OK; }
#ifdef AURA_CP_NATIVE
    uint64_t start=micro();
    if (!cp_round_trip(q,p)) {
        // The V2 custom RPC handler returns SUCCESS after dispatch even when
        // the application rejected the request. Exercise the P4 reply timeout.
        ++ack_without_reply;
        now+=51000;
        return ESP_OK;
    }
    uint64_t dt=micro()-start;
    if (dt>max_exchange_us) max_exchange_us=dt;
#else
    if (!aus_source_request(&source,q,n,now,p,&len)) {
        assert(!len && !source.running && !c6_live);
        return ESP_FAIL;
    }
#endif
    assert(len==356 && !memcmp(p+32,"AUR1",4));
    if (transport_fault==FAULT_BAD_REPLY) p[99]^=1;
    if (transport_fault==FAULT_ID || transport_fault==FAULT_GENERATION || transport_fault==FAULT_WRONG_KEY) {
        if (transport_fault==FAULT_WRONG_KEY) secret[0]^=1;
        else p[transport_fault==FAULT_ID ? 4 : 20]^=1;
        assert(aus_native_mac(secret,false,p,324,p+324));
        if (transport_fault==FAULT_WRONG_KEY) secret[0]^=1;
    }
    if (transport_fault==FAULT_SHORT) --len;
    if (transport_fault==FAULT_OLD_REPLY || transport_fault==FAULT_CROSS_SESSION) memcpy(p,oldreply,356);
    if (transport_fault==FAULT_PLAN || transport_fault==FAULT_COUNTER || transport_fault==FAULT_INNER) {
        p[transport_fault==FAULT_PLAN?28:transport_fault==FAULT_COUNTER?24:36]^=1;
        assert(aus_native_mac(secret,false,p,324,p+324));
    }
    if (!transport_fault) { memcpy(oldreply,p,356);memcpy(oldquery,q,64); }
    if (transport_fault==FAULT_LOST) return ESP_FAIL;
    callback(route+(transport_fault==FAULT_WRONG_ROUTE),p,len,arg);
    if (transport_fault==FAULT_DUPLICATE) callback(route,p,len,arg);
    return ESP_OK;
}
static bool relay(void *u,uint32_t remaining)
{
    (void)u;assert(remaining);
    return aura_hosted_transport_sender_step(&hosted);
}
static uint64_t route_time(void *u)
#ifdef AURA_CP_NATIVE
{
    // Keep timeout injections deterministic even on the wall-clock pass.
    return wall_time && !transport_fault && inject==NORMAL ? ms(u) : now/1000;
}
#else
{ return transport_fault==FAULT_DEADLINE ? now/1000 : ms(u); }
#endif

static bool begin(void *u,const aura_live_config_t *c)
{
    (void)u;assert(!started && !consent && c->generation==gen);
    started=true;closed=false;wifi_seen=ble_seen=owner_seen=false;
#ifdef AURA_CP_NATIVE
    aura_cp_config_t cfg=configuration();
    if (managed_lease) return supervised_start(&cfg);
    if (!aura_cp_begin(&cfg)) return false;
    assert(!aura_cp_begin(&cfg));
    assert(!aura_cp_cancel(c->generation+1));
    if (inject==CANCEL_BEFORE_OPEN) assert(aura_cp_cancel(c->generation));
    aura_cp_worker_once();
    return aura_cp_state()==ACP_ACTIVE;
#else
    const aura_c6_memory_t mem={NULL,loan,give};
    return aus_source_start(&source,&stream.ticket,&stream.keys,&mem,proof,now,500000);
#endif
}
static bool end(void *u,uint32_t g,bool ok)
{
    (void)u;(void)ok;assert(g==gen && started);
    ++stops;
#ifdef AURA_CP_NATIVE
    bool stopped;
    if (managed_lease) stopped=supervised_stop();
    else {
        if (aura_cp_state()==ACP_ACTIVE) assert(aura_cp_cancel(g));
        aura_cp_worker_once();
        if (aura_cp_state()==ACP_DRAINING) join_tasks();
        stopped=aura_cp_state()==ACP_IDLE;
    }
#else
    bool stopped=aus_source_stop(&source);
#endif
    assert(!c6_live && !loans);
    started=false;closed=true;
    wifi_seen=restore_fault!=1;ble_seen=restore_fault!=2;owner_seen=stopped && restore_fault!=3;
    return owner_seen;
}
#include "aura_app.h"
static aura_app app;
static bool app_mode,contained=true,off_requested;
static unsigned wipes,detaches;
static bool guarded(void *u) { (void)u;return contained; }
static bool off(void *u) { (void)u;off_requested=true;return true; }
static bool wipe_data(void *u)
{
    (void)u;assert(off_requested && !started && !loans && !task_live);
    ++wipes;return true;
}
static bool detach_service(void *u)
{ (void)u;assert(wipes && !started);++detaches;return true; }
static int start_secure(void)
{
    assert(!live && !started);
    ++gen;
    stream.keys=(aus_keys_t){NULL,borrow,allow,retire};
    stream.hosted=&hosted;
    stream.ticket.generation=gen;
    stream.ticket.restricted=limited;
    assert(!BCryptGenRandom(NULL,stream.ticket.id,16,BCRYPT_USE_SYSTEM_PREFERRED_RNG));
    const aura_live_host_t h={.analysis={.consume_consent=consume_once,.alloc=request,
        .release=give_memory,.on_state=state,.post=on_row,.finish=finish},
        .vault={NULL,key,load_ref,save_ref,erase_ref},.authorized=permission,.cancelled=cancel,
        .clock_us=timestamp,.inhibit=inhibit,.session_begin=begin,.session_end=end,
        .wifi_restored=wifi,.ble_restored=ble,.frame_ready=publish,.stream=&stream};
    const aura_live_config_t c={gen,SGSA_BAND_LO,SGSA_BAND_HI,4096,0,1,1,1,50};
    alloc_count=0;consent=1;
    if(app_mode) {
        if(!app.ops.policy) {
            aura_app_ops ops={h,guarded,off,wipe_data,detach_service};
            assert(aura_app_install(&app,&ops));
        }
        assert(aura_app_startup(&app));
        return aura_app_scan(&app,&c,now);
    }
    return aura_live_start_secure(&live,&h,&c,now);
}
static void drained(void)
{
    assert(!started && !live && !live_bytes[0] && !live_bytes[1] && !c6_live && !loans);
#ifdef AURA_CP_NATIVE
    assert(aura_cp_state()==ACP_IDLE || aura_cp_state()==ACP_QUARANTINED);
    assert(!task_live && !tasks_running && !claimed);
#else
    assert(!source.running);
#endif
    assert(!stream.attached && !hosted.route.buffers);
    assert(checks_wifi==stops && checks_ble==stops);
}
static void good(unsigned count)
{
    while (count--) {
        now+=10000;
        int rc=aura_live_tick(&live,now);
#ifdef AURA_CP_NATIVE
        if (rc) {
            aura_cp_metrics_t m;
            aura_cp_metrics(&m);
            fprintf(stderr,"tick=%d gen=%u state=%d reason=%d sent=%u received=%u now=%llu\n",
                    rc,gen,aura_cp_state(),m.reason,m.sent,m.queued,(unsigned long long)now);
        }
#endif
        assert(rc==SGSA_OK);
    }
}
static void faults(void)
{
    now=1;
    deny_key=true;assert(start_secure()==SGSA_NOT_READY);drained();deny_key=false;
    for (transport_fault=0;transport_fault<FAULT_WRAP;) {
        unsigned test=transport_fault+1;
        transport_fault=0;
        assert(!start_secure());
        aus_session_t again={0};
        assert(!aus_open(&again,&stream.ticket,&stream.keys,true));
        assert(!aus_open(&again,&stream.ticket,&stream.keys,false));
        if (test==FAULT_CROSS_SESSION) {
            good(1);assert(!aura_live_stop(&live));drained();assert(!start_secure());
        } else good(5);
        assert(posted==0);
        unsigned prior=words_calls;
        transport_fault=test;
        if (test==FAULT_WRAP) stream.client.session.next=UINT32_MAX;
        now+=10000;
        assert(aura_live_tick(&live,now)==SGSA_SOURCE);
        if (test==FAULT_BAD_QUERY || test==FAULT_OLD_QUERY || test==FAULT_SEQUENCE || test==FAULT_EXPIRE ||
            test==FAULT_AUTH_LOST || test==FAULT_WRAP) assert(words_calls==prior);
        assert(!posted && !blocked);
        drained();revoked=false;
    }
    transport_fault=0;
    for (restore_fault=0;restore_fault<=3;++restore_fault) {
        assert(!start_secure());
        aura_live_token_t t[3];
        const aura_live_frame_t *v;
        for (unsigned j=0;j<3;++j) {
            good(6);
            if (!j) {
                assert(!aura_live_snapshot(live,SGSA_MARK));
                assert(!aura_live_snapshot(live,SGSA_SAVE));
                assert(!aura_live_snapshot(live,SGSA_CLEAR));
                assert(!aura_live_snapshot(live,SGSA_LOAD));
            }
            assert(aura_live_frame_acquire_latest(live,&v,&t[j]));
            if (j) assert(v->comparison_valid);
        }
        good(6*5+2);
        assert(!aura_live_cancel(live) && aura_live_tick(&live,++now)==SGSA_BUSY);
        assert(!loans && !c6_live && !hosted.route.buffers && closed);
        assert(blocked==(restore_fault!=0) && checks_wifi==stops && checks_ble==stops);
        aura_live_stats_t st;
        assert(!aura_live_stats(live,&st) && st.ui_drops==5 && !st.running);
        for (unsigned j=0;j<3;++j) assert(aura_live_frame_release(live,t[j]));
        assert(aura_live_stop(&live)==(restore_fault ? SGSA_RESTORE : 0));
        drained();
        if (blocked) {
            assert(start_secure()==SGSA_NO_CONSENT);
            owner_seen=wifi_seen=ble_seen=true;
            blocked=false;
        }
    }
    restore_fault=0;
    assert(!start_secure());
    for (unsigned i=0;i<3;++i) {
        now+=100;
        assert(aura_live_acquire_step(live,now)==(i<2));
    }
    aura_live_stats_t pressure;
    assert(!aura_live_stats(live,&pressure) && pressure.input_high_water==2 && pressure.acquisition_drops==1);
    assert(!aura_live_stop(&live));drained();
#ifdef AURA_CP_NATIVE
    cp_additional();
#endif
    assert(!start_secure());good(1);fail_release=true;
    assert(aura_live_stop(&live)==SGSA_RESTORE && blocked);drained();
#ifdef AURA_CP_NATIVE
    assert(aura_cp_state()==ACP_QUARANTINED);
#else
    assert(source.quarantined);
#endif
    printf("PASS transport_faults=%d key_denial reuse quarantine held_UI_sessions=4 restoration_failures=3 queue_peak=2/2 pressure_drop=1 checks=%u/%u\n",
           FAULT_WRAP,checks_wifi,checks_ble);
}

static int cmp(const void *p,const void *q)
{
    uint64_t a=*(const uint64_t *)p,b=*(const uint64_t *)q;
    return (a>b)-(a<b);
}
static void profile(unsigned rate)
{
    enum {SECONDS=10};
    uint64_t latency[30*SECONDS],finish_us[30*SECONDS],tile_max=0,sum=0;
    unsigned count=rate*SECONDS,late=0;
    unsigned hz=rate*6;
    assert(rate==5 || rate==10 || rate==20 || rate==30);
    limited=rate==10 || rate==30;
    now=micro();
    assert(!start_secure());
    ULONG64 cycles0,cycles1;
    assert(QueryProcessCycleTime(GetCurrentProcess(),&cycles0));
    uint64_t cpu=cpu_us(),origin=micro(),first=0,work=0;
    for (unsigned j=0;j<count*6;++j) {
        uint64_t due=origin+(uint64_t)j*1000000/hz;
        until(due);
        now=micro();
        if (j%6==0) first=now;
        scene=(j/60)%4;
        assert(!aura_live_tick(&live,now));
        uint64_t elapsed=micro()-now;
        if (elapsed>tile_max) tile_max=elapsed;
        if (j%6==5) {
            aura_live_token_t t;
            const aura_live_frame_t *v;
            assert(aura_live_frame_acquire_latest(live,&v,&t));
            assert(v->bins==535 && v->channel_count==17 && v->synthetic && t.frame_id==j/6+1);
            assert(v->coverage==(limited ? SGSA_PARTIAL : SGSA_FULL));
            uint64_t at=micro();
            latency[j/6]=at-first;
            finish_us[j/6]=at-now;
            sum+=latency[j/6];
            assert(aura_live_frame_release(live,t));
            ++frames;
        }
        uint64_t done=micro();
        work+=done-now;
        if (done>origin+(uint64_t)(j+1)*1000000/hz) ++late;
    }
    until(origin+SECONDS*1000000ull);
    uint64_t total=micro()-origin;
    cpu=cpu_us()-cpu;
    assert(QueryProcessCycleTime(GetCurrentProcess(),&cycles1) && cycles1>cycles0);
    printf("rate=%u process_cycles=%llu cycles_per_sweep=%.0f worker_us=%llu worker_pct=%.3f\n",
           rate,(unsigned long long)(cycles1-cycles0),(double)(cycles1-cycles0)/count,
           (unsigned long long)work,100.0*work/total);
    aura_live_stats_t st;
    assert(!aura_live_stats(live,&st));
    assert(st.acquisitions==6*count && st.processed_frames==count && st.presented_frames==count);
    assert(!st.ui_drops && !st.processing_drops && !st.acquisition_drops && !st.notification_drops);
    assert(frames==count && posted==count && ready==count && words_calls==count*6);
    assert(atomic_load(&hosted.rx_bytes)==356*6*count && atomic_load(&hosted.tx_bytes)==64*6*count);
    qsort(latency,count,sizeof *latency,cmp);
    qsort(finish_us,count,sizeof *finish_us,cmp);
    PROCESS_MEMORY_COUNTERS mem={0};
    assert(GetProcessMemoryInfo(GetCurrentProcess(),&mem,sizeof mem));
    assert(!aura_live_stop(&live));drained();
    printf("rate=%u sweeps=%u tiles=%u seconds=%.6f achieved=%.4f bytes_s=%.1f cpu_us=%llu core_pct=%.3f queue=%u/2 drops=0 late_tiles=%u latency_avg_us=%.1f p95_us=%llu max_us=%llu last_tile_p95_us=%llu max_tile_us=%llu peak_RSS=%zu\n",
           rate,count,count*6,total/1e6,count*1e6/total,count*2520e6/total,
           (unsigned long long)cpu,100.0*cpu/total,st.input_high_water,late,(double)sum/count,
           (unsigned long long)latency[count*95/100-1],(unsigned long long)latency[count-1],
           (unsigned long long)finish_us[count*95/100-1],(unsigned long long)tile_max,(size_t)mem.PeakWorkingSetSize);
    printf("PASS grants internal=%zu external=%zu C6=%zu hosted=%zu stream=%zu source=%zu outstanding=0 restored=both\n",
           peak_bytes[1],peak_bytes[0],c6_peak,sizeof hosted,sizeof stream,sizeof(aus_source_t));
}
static void app_tests(void)
{
    now=1;managed_lease=app_mode=true;
    assert(!start_secure());
    for(unsigned j=0;j<6;++j) assert(!aura_app_tick(&app,now+=10000));
    aura_live_token_t t;
    const aura_live_frame_t *v;
    assert(aura_live_frame_acquire_latest(app.live,&v,&t));
    assert(aura_app_stop(&app,APP_SLEEP)==SGSA_BUSY && app.state==APP_DRAIN);
    assert(!task_live && !c6_live && !held_owner);
    assert(aura_live_frame_release(app.live,t));
    assert(!aura_app_tick(&app,now) && app.state==APP_STANDBY);drained();
    assert(!start_secure());
    assert(!aura_app_tick(&app,now+=10000));
    contained=false;
    assert(aura_app_tick(&app,now+=10000)==SGSA_NO_CONSENT);
    assert(!aura_app_startup(&app) && !held_owner);drained();
    contained=true;
    assert(!start_secure());
    assert(!aura_app_stop(&app,APP_SHUTDOWN) && app.state==APP_OFF);
    assert(!start_secure());
    assert(!aura_app_stop(&app,APP_DEACTIVATE) && app.state==APP_DISABLED);
    assert(!aura_app_startup(&app) && off_requested);
    assert(!aura_app_stop(&app,APP_WIPE) && wipes==1);
    assert(!aura_app_stop(&app,APP_REMOVE) && detaches==1);
    assert(!aura_app_startup(&app) && app.state==APP_REMOVED);
    drained();
    puts("PASS app install, sweep, UI loan, standby, containment loss, shutdown, deactivate, wipe and removal");
}
int main(int argc,char **argv)
{
    assert(argc==2);
    setvbuf(stdout,NULL,_IONBF,0);
    LARGE_INTEGER f;
    assert(QueryPerformanceFrequency(&f));freq=f.QuadPart;
    timer=CreateWaitableTimerExW(NULL,NULL,2,TIMER_ALL_ACCESS);
    if (!timer) timer=CreateWaitableTimerW(NULL,FALSE,NULL);
    assert(timer);
    setup_key();
    assert(!BCryptGenRandom(NULL,secret,32,BCRYPT_USE_SYSTEM_PREFERRED_RNG));
    assert(!BCryptOpenAlgorithmProvider(&sha,BCRYPT_SHA256_ALGORITHM,NULL,BCRYPT_ALG_HANDLE_HMAC_FLAG));
    assert(aura_hosted_transport_init(&hosted,NULL,route_time,relay));
#ifdef AURA_CP_NATIVE
    wall_time=!strcmp(argv[1],"wall");
    cp_setup();
#endif
    int rate=atoi(argv[1]);
    if (!strcmp(argv[1],"app")) app_tests();
    else if (!strcmp(argv[1],"lease")) lease_tests();
    else if (!strcmp(argv[1],"cycles")) cycles();
    else if (!strcmp(argv[1],"barriers")) barriers();
    else if (rate) profile((unsigned)rate);else faults();
#ifdef AURA_CP_NATIVE
    printf("PASS P4 deadline clock=%s max_successful_exchange_us=%llu\n",
           wall_time ? "Windows" : "fixture",(unsigned long long)max_exchange_us);
#endif
    SecureZeroMemory(secret,sizeof secret);
    assert(!BCryptCloseAlgorithmProvider(sha,0));
    assert(!BCryptDestroyKey(key));assert(!BCryptCloseAlgorithmProvider(aes,0));
    assert(CloseHandle(timer));
    return 0;
}
