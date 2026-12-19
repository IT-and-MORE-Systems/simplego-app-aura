// SPDX-License-Identifier: AGPL-3.0-only
// Windows Mbed TLS experiment, no network APIs. All credentials are temporary.
#include "aura_session.h"
#include "eh_cp_feat_peer_data.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/error.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <io.h>
#include <stdlib.h>

enum { SHARED, C6, P4 };
static size_t live[3],peak[3],total_peak,allocs;
static int who;
// Sample depth from the main harness frame at SDK C function entries.
// The instrumented Windows ABI differs from either RISC-V build.
static uintptr_t origin;
static size_t depth[3];
void __attribute__((no_instrument_function)) __cyg_profile_func_enter(void *fn,void *caller)
{
    (void)fn;(void)caller;
    volatile unsigned char marker=0;
    uintptr_t here=(uintptr_t)&marker;
    if (origin>here && origin-here>depth[who]) depth[who]=origin-here;
}
void __attribute__((no_instrument_function)) __cyg_profile_func_exit(void *fn,void *caller)
{ (void)fn;(void)caller; }
static struct { void *p;size_t bytes;int owner; } ledger[4096];
void *__real_calloc(size_t,size_t);
void __real_free(void *);
void *__wrap_calloc(size_t n,size_t size)
{
    void *p=__real_calloc(n,size);
    if (!p) return NULL;
    unsigned j=0;
    while (j<4096 && ledger[j].p) ++j;
    assert(j<4096);
    ledger[j].p=p;ledger[j].bytes=n*size;ledger[j].owner=who;
    live[who]+=n*size;
    if (live[who]>peak[who]) peak[who]=live[who];
    size_t sum=live[0]+live[1]+live[2];
    if (sum>total_peak) total_peak=sum;
    ++allocs;
    return p;
}
void __wrap_free(void *p)
{
    if (!p) return;
    unsigned j=0;
    while (j<4096 && ledger[j].p!=p) ++j;
    assert(j<4096);
    live[ledger[j].owner]-=ledger[j].bytes;
    ledger[j].p=NULL;
    __real_free(p);
}
static uint64_t ticks;
static bool supply=true,init_ok=true;
static unsigned init_calls;
static uint64_t clock_us(void *p) { (void)p;return ticks; }
static at_entropy entropy(void *p)
{ (void)p;return (at_entropy){AT_BEFORE,supply,true,false}; }
static bool initialize(void *p) { (void)p;++init_calls;return init_ok; }
static unsigned char der[4096];
static size_t read_der(void)
{
    uint32_t n=0;
    assert(fread(&n,4,1,stdin)==1 && n && n<=sizeof der);
    assert(fread(der,1,n,stdin)==n);
    return n;
}
static void measure(const char *phase)
{
    printf("%s shared=%zu c6=%zu p4=%zu peak_shared=%zu peak_c6=%zu peak_p4=%zu peak_pair=%zu\n",
           phase,live[0],live[1],live[2],peak[0],peak[1],peak[2],total_peak);
}
static void reset_peak(void)
{
    memset(depth,0,sizeof depth);
    memcpy(peak,live,sizeof peak);
    total_peak=live[0]+live[1]+live[2];
}
static unsigned sent,drops,duplicates;
enum { ROUTE=0x41545031 };
bool cp_test_registry_denial;
void cp_test_after_unlock(void) {}
static aura_pipe_t *client_rx,*server_rx;
static void inbound(uint32_t id,const uint8_t *p,size_t n,void *ctx)
{
    assert(id==ROUTE && ctx==client_rx);
    (void)aura_pipe_input(client_rx,p,n);
}
static esp_err_t wire(uint32_t id,const uint8_t *p,size_t n)
{
    assert(id==ROUTE && server_rx);
    (void)aura_pipe_input(server_rx,p,n);
    return ESP_OK;
}
static void deliver(aura_pipe_t *b,const uint8_t *p,size_t n)
{
    if (b==client_rx) eh_cp_feat_peer_data_dispatch(ROUTE,p,n);
    else assert(b==server_rx && eh_cp_feat_peer_data_send(ROUTE,p,n)==ESP_OK);
}
static void pass(aura_pipe_t *a,aura_pipe_t *b,bool lossy,bool corrupt)
{
    unsigned char msg[AP_MAX];
    size_t n=aura_pipe_take(a,msg);
    if (!n) return;
    ++sent;
    if (lossy && sent%7==1) { ++drops;return; }
    if (corrupt && n>AP_HEADER && msg[AP_HEADER]==23) msg[n-1]^=1;
    deliver(b,msg,n);
    if (lossy && sent%3==0) { ++duplicates;deliver(b,msg,n); }
}
static void pipe_faults(void)
{
    aura_pipe_t a={.generation=77},b={.generation=78};
    unsigned char msg[AP_MAX],data[]={1,2,3},out[4];
    assert(aura_pipe_send(&a,data,3)==MBEDTLS_ERR_SSL_WANT_WRITE);
    size_t n=aura_pipe_take(&a,msg);
    assert(n==19 && !aura_pipe_input(&b,msg,n) && !b.used && !b.failed);
    b.generation=77;
    assert(aura_pipe_input(&b,msg,n));
    assert(aura_pipe_recv(&b,out,2)==2 && aura_pipe_recv(&b,out+2,2)==1 && !memcmp(data,out,3));
    assert(aura_pipe_input(&b,msg,n) && !b.used);
    msg[8]=3;
    assert(!aura_pipe_input(&b,msg,n) && b.failed);
    b=(aura_pipe_t){.generation=77};
    assert(!aura_pipe_input(&b,msg,n-1) && b.failed);
    a.tx=UINT32_MAX;a.pending=0;
    assert(aura_pipe_send(&a,data,3)<0 && a.failed);
    puts("PASS ordered short reads, duplicate suppression, stale generation, gap, truncation, exhaustion");
}
static bool proof_ok,fail_init,fail_entropy;
psa_status_t __real_psa_crypto_init(void);
psa_status_t __wrap_psa_crypto_init(void)
{ return fail_init ? PSA_ERROR_HARDWARE_FAILURE : __real_psa_crypto_init(); }
psa_status_t __real_psa_generate_random(uint8_t *,size_t);
psa_status_t __wrap_psa_generate_random(uint8_t *out,size_t len)
{ return fail_entropy ? PSA_ERROR_INSUFFICIENT_ENTROPY : __real_psa_generate_random(out,len); }

static uint8_t expected[32];
static bool current(void *u,const aus_ticket_t *t,bool cp)
{ (void)u;(void)t;(void)cp;return proof_ok; }
static bool verify(void *u,const aus_ticket_t *t,const uint8_t ch[32],bool cp)
{
    (void)u;assert(t->generation);
    if(!proof_ok) return false;
    if(!cp) memcpy(expected,ch,32);
    return !memcmp(ch,expected,32);
}
static void rng_tests(at_options *o)
{
    aura_rng r={0};
    uint8_t n[32],zero[32]={0};
    assert(aura_rng_seed(&r,o));
    fail_entropy=true;
    assert(!aura_rng_reseed(&r) && !r.initialized);
    assert(!aura_rng_seed(&r,o));
    fail_entropy=false;
    assert(aura_rng_seed(&r,o));
    for(int j=0;j<17;j++) assert(aura_rng_nonce(&r,n));
    assert(r.requests==1);
    supply=false;
    assert(!aura_rng_reseed(&r) && !r.initialized);
    assert(!aura_rng_seed(&r,o));
    supply=true;
    assert(aura_rng_seed(&r,o));
    ticks=o->deadline;
    assert(!aura_rng_nonce(&r,n) && !memcmp(n,zero,32));
    ticks=1;
    for(size_t j=0;j<sizeof r;j++) assert(!((uint8_t*)&r)[j]);
    printf("PASS CTR_DRBG startup, automatic reseed, denial, lease expiry, zeroization, host bytes=%zu\n",sizeof r);
}
int main(void)
{
    uintptr_t sp;
    __asm__ volatile ("mov %%rsp,%0" : "=r"(sp));
    origin=sp;
    assert(_setmode(_fileno(stdin),_O_BINARY)>=0);
    setvbuf(stdout,NULL,_IONBF,0);
    pipe_faults();
    for (int phase=AT_BEFORE;phase<=AT_AFTER;++phase) {
        at_entropy e={phase,true,false,false};
        assert(!aura_entropy_ok(false,e) && !aura_entropy_ok(true,e));
        e.rf_noise_active=true;
        assert(aura_entropy_ok(false,e)==(phase!=AT_SUSPENDED) && !aura_entropy_ok(true,e));
        e.sar_exclusive=true;
        assert(!aura_entropy_ok(false,e));
        e.rf_noise_active=false;
        assert(aura_entropy_ok(false,e) && aura_entropy_ok(true,e));
        e.pinned=false;
        assert(!aura_entropy_ok(false,e) && !aura_entropy_ok(true,e));
    }
    puts("PASS C6 and P4 entropy policy before, suspended, after, conflicting and lost leases");
    mbedtls_x509_crt root,cert,other;
    mbedtls_pk_context pk;
    mbedtls_x509_crt_init(&root);mbedtls_x509_crt_init(&cert);mbedtls_x509_crt_init(&other);
    mbedtls_pk_init(&pk);
    at_options client={.clock_us=clock_us,.entropy_pinned=entropy,.initialize=initialize,
        .generation=1,.deadline=10000,.certificate=&root,.binding={1}};
    at_session c={0},s={0};
    client_rx=&c.pipe;server_rx=&s.pipe;
    assert(eh_cp_feat_peer_data_init()==ESP_OK);
    assert(eh_cp_feat_peer_data_register_callback(ROUTE,inbound,client_rx)==ESP_OK);
    eh_cp_feat_peer_data_register_send_fn(wire);
    supply=false;
    assert(!aura_tls_open(&c,&client) && !init_calls);
    aura_tls_close(&c);
    supply=true;init_ok=false;
    assert(!aura_tls_open(&c,&client) && init_calls==1);
    aura_tls_close(&c);init_ok=true;
    assert(psa_crypto_init()==PSA_SUCCESS);
    fail_init=true;
    assert(!aura_tls_open(&c,&client));
    aura_tls_close(&c);
    fail_init=false;fail_entropy=true;
    assert(!aura_tls_open(&c,&client));
    aura_tls_close(&c);
    fail_entropy=false;
    puts("PASS injected PSA initialization and insufficient-entropy errors");
    measure("psa-ready");rng_tests(&client);
    who=C6;
    size_t n=read_der();assert(!mbedtls_x509_crt_parse_der(&root,der,n));
    who=P4;
    n=read_der();assert(!mbedtls_x509_crt_parse_der(&cert,der,n));
    n=read_der();assert(!mbedtls_pk_parse_key(&pk,der,n,NULL,0));
    who=SHARED;
    n=read_der();assert(!mbedtls_x509_crt_parse_der(&other,der,n));
    mbedtls_platform_zeroize(der,sizeof der);
    at_options server=client;
    server.p4_server=true;server.certificate=&cert;server.signer=&pk;
    printf("host sizeof(session)=%zu pipe=%zu allocations=%zu\n",sizeof c,sizeof c.pipe,allocs);
    assert(allocs);
    measure("identities");
    unsigned char previous[32]={0};
    for (unsigned trial=0;trial<10;++trial) {
        ticks=1;sent=drops=duplicates=0;
        client.generation=server.generation=trial+1;
        client.certificate=trial==3 ? &other : &root;
        server.binding[1]=trial==4;
        reset_peak();
        who=C6;assert(aura_tls_open(&c,&client));
        who=P4;assert(aura_tls_open(&s,&server));
        if (!trial) measure("configured");
        reset_peak();
        for (;ticks<10002;++ticks) {
            if (trial==2 && ticks==2) supply=false;
            who=C6;aura_tls_step(&c);
            who=P4;aura_tls_step(&s);
            if (trial!=5) {
                pass(&c.pipe,&s.pipe,trial==1,false);
                pass(&s.pipe,&c.pipe,trial==1,trial==6);
            }
            if (c.state==AT_FAILED || s.state==AT_FAILED ||
                (c.state==AT_READY && s.state==AT_READY)) break;
        }
        if (!trial) {
            measure("handshake");
            printf("instrumented Windows handshake depth c6=%zu p4=%zu\n",depth[C6],depth[P4]);
            assert(depth[C6] && depth[P4]);
        }
        if (trial==0 || trial==1 || trial>=7) {
            if (c.state!=AT_READY || s.state!=AT_READY)
                fprintf(stderr,"trial=%u states=%d/%d errors=%d/%d\n",trial,c.state,s.state,c.error,s.error);
            assert(c.state==AT_READY && s.state==AT_READY);
            aura_trust trust={NULL,verify,current,clock_us};
            aura_grant gx={0},gy={0};aus_keys_t kx={0},ky={0};
            aus_ticket_t ticket={.id={1},.generation=server.generation};
            proof_ok=trial<8;
            if(trial>=8) {
                if(trial==9) trust.verify_c6=NULL;
                assert(!aura_session_commit(&s,&ticket,&trust,20000,&gy,&ky));
                assert(!gy.held && !ky.acquire && s.state==AT_EMPTY);
                puts("PASS rejected missing or denied C6 evidence");
            } else if (trial==7) {
                supply=false;mbedtls_svc_key_id_t id;
                assert(!aura_tls_export(&c,&id));
            } else {
                mbedtls_svc_key_id_t x,y;
                who=P4;assert(aura_session_commit(&s,&ticket,&trust,20000,&gy,&ky));
                who=C6;assert(aura_session_commit(&c,&ticket,&trust,20000,&gx,&kx));
                assert(aura_session_bound(&kx) && s.state==AT_EMPTY && c.state==AT_EMPTY);
                assert(kx.acquire(&gx,&ticket,true,&x) && ky.acquire(&gy,&ticket,false,&y));
                assert(!kx.acquire(&gx,&ticket,true,&x) && !aura_session_retire(&gx));
                if(!trial) measure("keys-only");
                unsigned char tag[32];size_t len;
                psa_algorithm_t alg=PSA_ALG_HMAC(PSA_ALG_SHA_256);
                aura_tls_close(&s);aura_tls_close(&c);
                reset_peak();
                size_t base=total_peak;
                who=C6;
                unsigned char response[324]={0};
                memcpy(response,client.binding,32);
                assert(!psa_mac_compute(x,alg,response,sizeof response,tag,32,&len) && len==32);
                who=P4;assert(!psa_mac_verify(y,alg,response,sizeof response,tag,32));
                if (!trial) printf("MAC-only 324-byte response transient_heap=%zu depth_c6=%zu depth_p4=%zu\n",
                                  total_peak-base,depth[C6],depth[P4]);
                assert(memcmp(previous,tag,32));memcpy(previous,tag,32);
                ticks=20000;
                assert(!kx.authorized(&gx,&ticket,true));
                assert(kx.release(&gx,x) && ky.release(&gy,y));
                if (trial) assert(drops && duplicates);
                printf("PASS TLS1.3 P4 identity, matching fresh PSA HMAC, frames=%u drops=%u duplicates=%u\n",sent,drops,duplicates);
            }
        } else {
            assert(c.state==AT_FAILED || s.state==AT_FAILED);
            printf("PASS denied trial=%u errors=%d/%d\n",trial,c.error,s.error);
        }
        supply=true;
        aura_tls_close(&s);aura_tls_close(&c);
        if (!trial) measure("retired");
    }
    mbedtls_pk_free(&pk);mbedtls_x509_crt_free(&cert);mbedtls_x509_crt_free(&root);
    mbedtls_x509_crt_free(&other);
    assert(eh_cp_feat_peer_data_register_callback(ROUTE,NULL,NULL)==ESP_OK);
    mbedtls_psa_crypto_free();
    measure("shutdown");
    assert(!live[0] && !live[1] && !live[2]);
    puts("PASS entropy gate before/during/after handshake, init denial, identity, binding, timeout, corruption, cleanup");
}
