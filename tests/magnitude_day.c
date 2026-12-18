// SPDX-License-Identifier: AGPL-3.0-only
// Windows-only accelerated integration. No device or network backend.
#include "aura_live.h"
#include "aura_c6.h"
#include "aura_hints.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <bcrypt.h>
#if defined(ESP_PLATFORM) || defined(NDEBUG) || !AURA_MAGNITUDE_ONLY || !AURA_C6_SINGLE_BANK
#error "Only the isolated native single-bank fixture is supported"
#endif

static uint32_t gen,random_state=17;
static uint64_t now;
static unsigned scene,consent,posted,ready,stops,checks_wifi,checks_ble,inhibited,frames,words_calls;
static unsigned denies,alloc_count,transport_fault,restore_fault,storage_fault,stored,loaded;
static size_t live_bytes[2],peak_bytes[2],c6_live,c6_peak;
static bool limited,started,closed,blocked,allow_drop;
static bool wifi_seen,ble_seen,owner_seen;
#ifndef AURA_SECURE
static unsigned repairs;
#endif
static aura_live_t *live;
#ifndef AURA_SECURE
static int16_t history[535];
static sgsa_row_t row;
#endif
static BCRYPT_ALG_HANDLE aes;
static BCRYPT_KEY_HANDLE key;
static const char file[]="day.sealed";
enum { N=1078 };
typedef struct { unsigned char nonce[12],data[N],tag[16]; } record_t;

static void setup_key(void)
{
    unsigned char secret[32];
    assert(!BCryptGenRandom(NULL,secret,sizeof secret,BCRYPT_USE_SYSTEM_PREFERRED_RNG));
    assert(!BCryptOpenAlgorithmProvider(&aes,BCRYPT_AES_ALGORITHM,NULL,0));
    assert(!BCryptSetProperty(aes,BCRYPT_CHAINING_MODE,(PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                              sizeof BCRYPT_CHAIN_MODE_GCM,0));
    assert(!BCryptGenerateSymmetricKey(aes,&key,NULL,0,secret,sizeof secret,0));
    SecureZeroMemory(secret,sizeof secret);
}
int aura_native_gcm(aura_key_id_t id,bool write_mode,const uint8_t *aad,size_t size,
                    uint8_t *record,void *plain)
{
    assert(id==key && size==27 && !memcmp(aad,"simplego.aura/v1/",17));
    record_t *r=(record_t *)(void *)record;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO auth;
    BCRYPT_INIT_AUTH_MODE_INFO(auth);
    auth.pbNonce=r->nonce;auth.cbNonce=sizeof r->nonce;
    auth.pbTag=r->tag;auth.cbTag=sizeof r->tag;
    auth.pbAuthData=(PUCHAR)aad;auth.cbAuthData=(ULONG)size;
    ULONG done=0;
    if (write_mode) {
        if (BCryptGenRandom(NULL,r->nonce,sizeof r->nonce,BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return -1;
        if (BCryptEncrypt(key,plain,N,&auth,NULL,0,r->data,N,&done,0)) return -1;
    } else if (BCryptDecrypt(key,r->data,N,&auth,NULL,0,plain,N,&done,0)) return -1;
    if (!write_mode && done==N) ++loaded;
    return done==N ? 0 : -1;
}
static int save_ref(void *u,const char *name,const void *ptr,size_t n)
{
    (void)u;assert(n==sizeof(record_t) && name[1]==(limited?'r':'b'));
    if (storage_fault==1) return -1;
    FILE *f=fopen("pending.sealed","wb");
    assert(f && fwrite(ptr,1,n,f)==n && !fclose(f));
    assert(MoveFileExA("pending.sealed",file,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH));
    ++stored;return 0;
}
static int load_ref(void *u,const char *name,void *ptr,size_t *n)
{
    (void)u;(void)name;assert(*n==sizeof(record_t));
    FILE *f=fopen(file,"rb");
    if (!f) return -1;
    record_t r;
    size_t read=fread(&r,1,sizeof r,f);
    bool exact=read==sizeof r && fgetc(f)==EOF && !ferror(f);
    fclose(f);
    if (!exact || storage_fault==2) return -1;
    if (storage_fault==3) r.data[17]^=1;
    memcpy(ptr,&r,sizeof r);
    *n=storage_fault==4 ? sizeof r-1 : sizeof r;
    return 0;
}
static int erase_ref(void *u,const char *k)
{ (void)u;(void)k;return storage_fault==5 ? -1 : remove(file); }

// Only the hardware-word source is replaced. Run the actual snapshot, FFT,
// power conversion and AUR1 encoder for every tile.
static int noise(unsigned mask)
{
    random_state^=random_state<<13;random_state^=random_state>>17;random_state^=random_state<<5;
    return (int)(random_state&mask)-(int)(mask/2);
}
size_t aura_c6_synthetic(uint32_t *dst,size_t cap,uint32_t seq,bool restricted)
{
    assert(cap==4096 && restricted==limited);
    unsigned mask=scene==2 || (scene==3 && seq%6==2) ? 127u : 7u;
    static const int ci[]={80,0,-80,0},cq[]={0,80,0,-80};
    ++words_calls;
    for (unsigned j=0;j<cap;++j) {
        int i=noise(mask),q=noise(mask);
        if (scene==1 && seq%6==0) { i+=ci[j%4];q-=cq[j%4]; }
        dst[j]=((uint32_t)i&1023u)|(((uint32_t)-q&1023u)<<10)|(13u<<20);
    }
    return cap;
}
static void *loan(void *u,size_t n)
{
    (void)u;assert(n==131072 || n==10756);
    if (denies==4 && n==10756) return NULL;
    c6_live+=n;
    if (c6_live>c6_peak) c6_peak=c6_live;
    return malloc(n);
}
static bool proof(void *u,void *p,size_t n)
{ (void)u;return p && n==131072 && c6_live>=131072 && started; }
static bool give(void *u,void *p,size_t n)
{
    (void)u;
    for (size_t j=0;j<n;++j) assert(!((uint8_t*)p)[j]);
    assert(c6_live>=n);c6_live-=n;free(p);return true;
}
static void *request(void *u,size_t n,size_t align,bool in)
{
    (void)u;
    if (++alloc_count==denies) return NULL;
    void *p=_aligned_malloc(n,align);
    assert(p);live_bytes[in]+=n;
    if (peak_bytes[in]<live_bytes[in]) peak_bytes[in]=live_bytes[in];
    return p;
}
static void give_memory(void *u,void *p,size_t n,bool in)
{
    (void)u;assert(live_bytes[in]>=n);live_bytes[in]-=n;
    _aligned_free(p);
}
static bool permission(void *u,uint32_t g)
{ (void)u;return !blocked && g==gen; }
static bool consume_once(void *u,uint32_t g)
{ if (!permission(u,g) || !consent) return false;consent=0;return true; }
static bool cancel(void *u,uint32_t g) { (void)u;(void)g;return false; }
static uint64_t timestamp(void *u) { (void)u;return now; }
static void state(void *u,sgsa_state_t s,int r) { (void)u;(void)s;(void)r; }
static bool finish(void *u,uint32_t g,int r) { (void)u;(void)r;return g==gen; }
static void inhibit(void *u) { (void)u;++inhibited;blocked=true; }
static bool on_row(void *u,const sgsa_event_t *e)
{ (void)u;assert(e->generation==gen && e->bins==535);++posted;return true; }
static bool publish(void *u,uint32_t g,uint64_t id)
{ (void)u;assert(g==gen && id);++ready;return !allow_drop; }
#ifndef AURA_SECURE
static bool begin(void *u,const aura_live_config_t *c)
{
    (void)u;assert(!started && !consent && c->generation==gen);
    started=true;closed=false;wifi_seen=ble_seen=owner_seen=false;
    const aura_c6_memory_t mem={NULL,loan,give};
    return aura_c6_start_checked(limited ? AURA_C6_RESTRICTED : AURA_C6_FULL,&mem,proof)==AURA_C6_OK;
}
static bool end(void *u,uint32_t g,bool ok)
{
    (void)u;(void)ok;assert(g==gen && started);
    ++stops;assert(aura_c6_stop()==AURA_C6_OK && !c6_live);
    started=false;closed=true;
    wifi_seen=restore_fault!=1;ble_seen=restore_fault!=2;owner_seen=restore_fault!=3;
    return owner_seen;
}
#endif
static bool wifi(void *u,uint32_t g)
{ (void)u;assert(g==gen && closed);++checks_wifi;return wifi_seen; }
static bool ble(void *u,uint32_t g)
{ (void)u;assert(g==gen && closed);++checks_ble;return ble_seen; }
#ifndef AURA_SECURE
static bool supervisor_recheck(void)
{
    bool w=wifi(NULL,gen),b=ble(NULL,gen);
    if (!closed || started || c6_live || !owner_seen || !w || !b) return false;
    blocked=false;
    return true;
}
static bool receive(void *u,uint32_t *g,uint8_t *dst,size_t capacity,size_t *n,uint32_t deadline)
{
    (void)u;assert(capacity==292 && deadline==50 && started);
    aura_c6_frame_t b;
    if (transport_fault==1) return false;
    assert(aura_c6_result(now,&b)==AURA_C6_OK);
    memcpy(dst,b.bytes,292);*n=transport_fault==2?291:292;
    if (transport_fault==3) memcpy(dst,"AURA",4);
    *g=gen+(transport_fault==4);
    return true;
}
static int start(void)
{
    const aura_live_host_t h={.analysis={.consume_consent=consume_once,.alloc=request,
        .release=give_memory,.on_state=state,.post=on_row,.finish=finish},
        .vault={NULL,key,load_ref,save_ref,erase_ref},.authorized=permission,.cancelled=cancel,
        .clock_us=timestamp,.inhibit=inhibit,.session_begin=begin,.session_end=end,
        .wifi_restored=wifi,.ble_restored=ble,.frame_ready=publish};
    const aura_live_config_t c={++gen,2400000000u,2483500000u,4096,0,1000,1000,1000,50};
    alloc_count=0;consent=1;
    return aura_live_start_aur1_band(&live,&h,&c,now,receive,limited);
}
static void drained(void)
{
    assert(!started && !live && !live_bytes[0] && !live_bytes[1] && !c6_live);
    assert(checks_wifi==stops+2*repairs && checks_ble==stops+2*repairs);
}
static void advance(unsigned count)
{
    for (unsigned j=0;j<count;++j) {
        now+=100000;
        assert(aura_live_tick(&live,now)==SGSA_OK);
    }
}
static const aura_live_frame_t *acquire(aura_live_token_t *t)
{
    const aura_live_frame_t *v;
    assert(aura_live_frame_acquire_latest(live,&v,t));
    assert(v->bins==535 && v->channel_count==17 && v->synthetic);
    return v;
}
static void snapshot(sgsa_snapshot_op_t op,int result)
{ assert(aura_live_snapshot(live,op)==result); }

static void check_sensitivity(void)
{
    int16_t v[535],reference[535];
    sgsa_metrics_t metrics;
    for (unsigned j=0;j<535;++j) { reference[j]=-600; v[j]=-530; }
    for (int sensitivity=-2;sensitivity<=2;sensitivity+=2) {
        aura_hints_t classifier={0};
        for (unsigned j=1;j<=4;++j) {
            assert(aura_hints_adjusted(&classifier,SGSA_BAND_LO,535,v,reference,
                                       &metrics,(int8_t)sensitivity));
            assert(!!(metrics.hints & SGSA_HINT_BROAD)==(j==4 && sensitivity==2));
            assert(metrics.confidence_pct==25*j);
        }
    }
}

int main(int argc,char **argv)
{
    unsigned hours=argc==2 ? (unsigned)atoi(argv[1]) : 24;
    assert(hours>=1 && hours<=24);
    setup_key();check_sensitivity();
    for (unsigned hour=0;hour<hours;++hour) {
        limited=hour%2;
        uint64_t origin=3600000000ull*hour;
        now=origin+1;
        for (denies=1;denies<=4;++denies) {
            assert(start()==(denies==4 ? SGSA_NOT_READY : SGSA_NO_MEMORY));drained();
        }
        denies=0;
        assert(!start());
        assert(aura_live_set_controls(live,(sgsa_controls_t){0,0})==SGSA_INVALID);
        assert(aura_live_set_controls(live,(sgsa_controls_t){4,7})==SGSA_INVALID);
        for (unsigned j=0;j<3596;++j) {
            now=origin+1000000ull*j+1;
            unsigned step=j%120;
            scene=step<20 ? 0 : step<50 ? 1 : step<80 ? 2 : step<105 ? 3 : 0;
            allow_drop=step==30;
            advance(6);
            aura_live_token_t t;
            const aura_live_frame_t *v=acquire(&t);
            assert(v->token.frame_id==j+1 && v->coverage==(limited ? SGSA_PARTIAL : SGSA_FULL));
            assert(v->confidence_pct<=100 && v->observations>0 && v->observations<=8);
            assert(v->measured_hz==(limited ? 81375000u : 83500000u));
            assert(v->channels[13].coverage==SGSA_PARTIAL);
            for (unsigned m=14;m<17;++m) assert(v->channels[m].coverage==SGSA_FULL);
            if (limited) for (unsigned k=521;k<535;++k)
                assert(v->db10[k]==SGSA_MISSING && v->average_db10[k]==SGSA_MISSING &&
                       v->peak_hold_db10[k]==SGSA_MISSING && v->delta_db10[k]==SGSA_MISSING);
            if (j==0) {
                assert(v->confidence_pct==(limited ? 24 : 25));
                if (hour) snapshot(SGSA_LOAD,SGSA_STORAGE);
                snapshot(SGSA_MARK,0);snapshot(SGSA_SAVE,0);
                for (storage_fault=1;storage_fault<=5;++storage_fault) {
                    snapshot(storage_fault==1 ? SGSA_SAVE : storage_fault==5 ? SGSA_DELETE : SGSA_LOAD,SGSA_STORAGE);
                }
                storage_fault=0;snapshot(SGSA_LOAD,0);
            }
            if (j>0) assert(v->has_baseline && v->comparison_valid);
            if (step==10) assert(v->confidence_pct==(limited ? 97 : 100));
            if (step==25) assert(v->hints&SGSA_HINT_CARRIER);
            if (step==21) assert(v->average_db10[13]<v->db10[13]);
            if (step==51) assert(v->peak_hold_db10[13]>v->db10[13]);
            if (step==60) assert((v->hints&SGSA_HINT_BROAD) && v->delta_db10[100]>80);
            if (step==96) assert(v->hints&SGSA_HINT_BUSY);
            if (step==100) assert(!aura_live_reset_peak(live));
            if (step==110) assert(!aura_live_set_controls(live,(sgsa_controls_t){1,2}));
            if (step==111) {
                assert(v->controls.averaging==1 && v->controls.sensitivity==2);
                assert(!memcmp(v->average_db10,v->db10,535*sizeof(int16_t)));
                assert(!aura_live_set_controls(live,(sgsa_controls_t){4,0}));
            }
            if (j>=127 && !(j%127)) {
                assert(!aura_live_history_copy(live,127,&row,history,535));
                assert(row.frame_id==j-126 && row.metrics.floor_db10!=SGSA_MISSING &&
                       row.metrics.occupancy_permille<=1000);
                assert(aura_live_history_copy(live,128,&row,history,535)==SGSA_NOT_READY);
            }
            assert(aura_live_frame_release(live,t) && !aura_live_frame_release(live,t));
            ++frames;
        }
        aura_live_stats_t stats;
        assert(!aura_live_stats(live,&stats) && stats.processed_frames==3596 && stats.notification_drops==30);
        assert(stats.input_pool_bytes==584 && stats.ui_drops==0);
        unsigned prior=posted;
        advance(5);snapshot(SGSA_MARK,SGSA_BUSY);
        assert(aura_live_set_controls(live,(sgsa_controls_t){1,0})==SGSA_BUSY);
        transport_fault=1+hour%4;now+=100000;
        assert(aura_live_tick(&live,now)==SGSA_SOURCE && posted==prior);drained();
        transport_fault=0;
        assert(!start());advance(6);++frames;
        snapshot(SGSA_LOAD,0);
        aura_live_token_t leases[3];
        for (unsigned i=0;i<3;++i) {
            if (i) { advance(6);++frames; }
            const aura_live_frame_t *v=acquire(&leases[i]);
            if (i) assert(v->comparison_valid);
        }
        advance(6);++frames;
        assert(!aura_live_stats(live,&stats) && stats.ui_drops==1);
        assert(!aura_live_cancel(live));
        restore_fault=hour%4;
        assert(aura_live_tick(&live,now)==SGSA_BUSY && !started && !c6_live);
        assert(!aura_live_stats(live,&stats) && !stats.running && stats.cancellations==1);
        assert(stats.recovery_failures==(restore_fault!=0) && stats.recoveries==(restore_fault==0));
        assert(aura_live_stop(&live)==SGSA_BUSY && blocked==(restore_fault!=0));
        for (unsigned i=0;i<3;++i) assert(aura_live_frame_release(live,leases[i]));
        assert(aura_live_stop(&live)==(restore_fault ? SGSA_RESTORE : SGSA_OK));drained();
        if (restore_fault) {
            assert(blocked && !supervisor_recheck() && blocked);
            assert(start()==SGSA_NO_CONSENT && !live && !started);
            // Separate test supervisor repairs the simulated services.
            restore_fault=0;owner_seen=wifi_seen=ble_seen=true;
            assert(supervisor_recheck());++repairs;drained();
        }
        assert(now<origin+3600000000ull);
        now=origin+3600000000ull;
        printf("hour=%u virtual_us=%llu frames=%u posted=%u blocked_restorations=%u outstanding=0\n",
               hour+1,(unsigned long long)now,frames,posted,inhibited);fflush(stdout);
    }
    assert(frames==3600*hours && posted==frames && ready==frames-hours);
    assert(stored==hours && loaded==2*hours && c6_peak==141828);
    printf("PASS hours=%u sweeps=%u good_frames=%u capture_calls=%u P4_internal=%zu P4_external=%zu C6_grants=%zu\n",
           hours,frames,frames*6,words_calls,peak_bytes[1],peak_bytes[0],c6_peak);
    printf("PASS AES-GCM saves=%u loads=%u storage_faults=%u pressure=%u interrupted=%u cancellation=%u wifi=%u ble=%u inhibited=%u\n",
           stored,loaded,hours*5,hours*4,hours,hours,checks_wifi,checks_ble,inhibited);
    assert(repairs==inhibited && repairs==hours-(hours+3)/4);
    printf("PASS closing_sessions=%u independently_rechecked=%u UI_drops=%u notification_drops=%u\n",
           stops,repairs,hours,30*hours);
    assert(!BCryptDestroyKey(key));assert(!BCryptCloseAlgorithmProvider(aes,0));
    return 0;
}
#endif
