// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_live.h"
#include <stdatomic.h>
#include <string.h>
#ifdef AURA_MAGNITUDE_ONLY
extern int aura_sealed_transfer(const aura_vault_t *,uint8_t *,const char *,void *,size_t,bool);
#endif

#ifndef AURA_MAGNITUDE_ONLY
#define input_pool_bytes raw_pool_bytes
#endif
enum { UI_FREE, UI_READY, UI_LEASED, UI_WRITING };
typedef struct { atomic_uint state; uint64_t frame_id; aura_live_frame_t frame; } ui_slot_t;
struct aura_live {
    aura_live_host_t host;
    aura_live_config_t cfg;
    sgsa_t *analyzer;
    uint8_t *pool, *input[AURA_LIVE_INPUT_SLOTS];
    size_t input_length[AURA_LIVE_INPUT_SLOTS];
    aura_aur1_receive_fn receive_aur1;
    uint32_t source_generation[AURA_LIVE_INPUT_SLOTS];
    uint64_t arrival[AURA_LIVE_INPUT_SLOTS], sweep_arrival;
    aura_live_frame_t *working;
    ui_slot_t *ui;
    atomic_bool cancelled;
    atomic_uint latest_ui;
    unsigned input_head, input_count;
    bool terminal,closing,synthetic;
    int shutdown_result;
    sgsa_controls_t controls;
    bool managed, session_active;
    uint8_t tiles_per_sweep;
    uint32_t sequence;
    uint64_t next_acquire, next_process, next_present, newest_frame, last_presented_frame;
    aura_live_stats_t stats;
};

#ifndef AURA_MAGNITUDE_ONLY
static size_t block_bytes(void) { return 40u + 4096u * 4u; }
#endif
static size_t pool_bytes(size_t block)
{
    return AURA_LIVE_INPUT_SLOTS * block + sizeof(aura_live_frame_t) +
           AURA_LIVE_UI_SLOTS * sizeof(ui_slot_t)
#ifdef AURA_MAGNITUDE_ONLY
           + AURA_RECORD_BYTES
#endif
           ;
}
size_t aura_live_internal_bytes(void) { return sizeof(aura_live_t); }
#ifndef AURA_MAGNITUDE_ONLY
size_t aura_live_psram_bytes(uint16_t samples)
{
    if (samples != 1024 && samples != 2048 && samples != 4096) return 0;
    return pool_bytes(block_bytes()) + sgsa_descriptor.psram_bytes;
}
#endif
_Static_assert(AURA_LIVE_INPUT_SLOTS == 2 &&
               (2 * SGSA_AUR1_BYTES) % _Alignof(ui_slot_t) == 0, "AUR1 pool alignment");
#ifndef AURA_MAGNITUDE_ONLY
size_t aura_live_aur1_psram_bytes(void)
{ return pool_bytes(SGSA_AUR1_BYTES) + sgsa_aur1_workspace_bytes; }
#endif
size_t aura_live_band_psram_bytes(void)
{ return pool_bytes(SGSA_AUR1_BYTES) + sgsa_band_workspace_bytes; }
static void *lalloc(aura_live_t *l, size_t n, size_t a, bool internal)
{
    return l->host.analysis.alloc(l->host.analysis.user, n, a, internal);
}
static void lfree(aura_live_t *l, void *p, size_t n, bool internal)
{
    l->host.analysis.release(l->host.analysis.user, p, n, internal);
}
static bool cconsent(void *p, uint32_t g)
{
    aura_live_t *l=p;
    return l->host.analysis.consume_consent(l->host.analysis.user,g);
}
static void *calloc_cb(void *p,size_t n,size_t a,bool in)
{ aura_live_t *l=p; return lalloc(l,n,a,in); }
static void free_cb(void *p,void *m,size_t n,bool in)
{ aura_live_t *l=p; lfree(l,m,n,in); }
static void state_cb(void *p,sgsa_state_t s,int r)
{ aura_live_t *l=p; l->host.analysis.on_state(l->host.analysis.user,s,r); }
static bool post_cb(void *p,const sgsa_event_t *e)
{
    aura_live_t *l=p;
    return !l->host.analysis.post ||
        l->host.analysis.post(l->host.analysis.user,e);
}
static bool finish_cb(void *p,uint32_t g,int r)
{ aura_live_t *l=p; return l->host.analysis.finish(l->host.analysis.user,g,r); }
static int load_cb(void *p,const char *k,void *d,size_t *n)
{
    aura_live_t *l=p;
#ifdef AURA_MAGNITUDE_ONLY
    return aura_sealed_transfer(&l->host.vault,(uint8_t *)(l->ui+AURA_LIVE_UI_SLOTS),k,d,*n,false);
#else
    return l->host.analysis.load ? l->host.analysis.load(l->host.analysis.user,k,d,n) : -1;
#endif
}
static int store_cb(void *p,const char *k,const void *d,size_t n)
{
    aura_live_t *l=p;
#ifdef AURA_MAGNITUDE_ONLY
    return aura_sealed_transfer(&l->host.vault,(uint8_t *)(l->ui+AURA_LIVE_UI_SLOTS),k,(void *)d,n,true);
#else
    return l->host.analysis.store ? l->host.analysis.store(l->host.analysis.user,k,d,n) : -1;
#endif
}
static int erase_cb(void *p,const char *k)
{
    aura_live_t *l=p;
#ifdef AURA_MAGNITUDE_ONLY
    return l->host.vault.erase(l->host.vault.user,k);
#else
    return l->host.analysis.erase ? l->host.analysis.erase(l->host.analysis.user,k) : -1;
#endif
}
static bool valid_cfg(const aura_live_host_t *h,const aura_live_config_t *c,bool aur1,bool band)
{
#ifdef AURA_MAGNITUDE_ONLY
    if (!h || !aur1 || !band || !h->wifi_restored || !h->ble_restored || !h->frame_ready ||
        !h->vault.read || !h->vault.replace || !h->vault.erase || !h->analysis.post ||
        h->analysis.store || h->analysis.load || h->analysis.erase)
        return false;
#else
    if (!h || (!aur1 && !h->receive_block)) return false;
#endif
    return c && h->analysis.alloc && h->analysis.release &&
        h->analysis.consume_consent && h->analysis.on_state && h->analysis.finish &&
        h->authorized && h->cancelled && h->clock_us && h->inhibit && c->generation &&
        (aur1 ? (c->samples==4096 && !c->gain && c->start_hz==(band ? SGSA_BAND_LO : SGSA_AUR1_LO) &&
                 c->end_hz==(band ? SGSA_BAND_HI : SGSA_AUR1_HI)) :
        ((c->samples == 1024 || c->samples == 2048 || c->samples == 4096) &&
        c->start_hz >= 2200000000u &&
        c->end_hz <= 2700000000u && c->start_hz < c->end_hz &&
        !(c->start_hz % SGSA_TILE_HZ) && !(c->end_hz % SGSA_TILE_HZ) &&
        (c->end_hz-c->start_hz)/SGSA_BIN_HZ <= SGSA_MAX_BINS)) &&
        c->acquisition_period_us && c->processing_period_us &&
        c->presentation_period_us && c->transport_deadline_ms;
}

static bool restore_session(aura_live_t *l,bool completed)
{
    void *user=l->host.user;
    uint32_t gen=l->cfg.generation;
#ifdef AURA_SECURE
    aura_secure_stream_t *stream=l->host.stream;
    bool drained=!stream->attached || aura_hosted_transport_detach(stream->hosted);
    if (drained) stream->attached=false;
    bool released=aus_close(&stream->client.session);
    bool closed=l->host.session_end(user,gen,completed && drained && released) && drained && released;
#else
    bool closed=l->host.session_end(user,gen,completed);
#endif
#ifdef AURA_MAGNITUDE_ONLY
    bool wifi=l->host.wifi_restored(user,gen);
    bool ble=l->host.ble_restored(user,gen);
    return closed && wifi && ble;
#else
    return closed;
#endif
}

static int live_start(aura_live_t **out,const aura_live_host_t *h,
                      const aura_live_config_t *c,uint64_t now,bool managed,
                      aura_aur1_receive_fn receive,unsigned tiles,bool restricted)
{
    bool band=tiles==SGSA_BAND_TILES;
    if (!out || *out || !valid_cfg(h,c,receive!=NULL,band) ||
        (managed && (!h->session_begin || !h->session_end))) return SGSA_INVALID;
    aura_live_t *l=h->analysis.alloc(h->analysis.user,sizeof *l,16,true);
    if (!l || (uintptr_t)l%16u) {
        if (l) h->analysis.release(h->analysis.user,l,sizeof *l,true);
        return SGSA_NO_MEMORY;
    }
    memset(l,0,sizeof *l); l->host=*h; l->cfg=*c;
    atomic_init(&l->cancelled,false); atomic_init(&l->latest_ui,UINT32_MAX);
    l->stats.internal_peak_bytes=sizeof *l;
    l->receive_aur1=receive;
    l->tiles_per_sweep=(uint8_t)tiles;
    l->controls.averaging=4;
    size_t block=SGSA_AUR1_BYTES;
#ifndef AURA_MAGNITUDE_ONLY
    if (!receive) block=block_bytes();
#endif
    l->stats.input_pool_bytes=AURA_LIVE_INPUT_SLOTS*block;
    l->stats.ui_pool_bytes=pool_bytes(block)-l->stats.input_pool_bytes;
    l->stats.analyzer_bytes=band ? sgsa_band_workspace_bytes :
                            receive ? sgsa_aur1_workspace_bytes : sgsa_descriptor.psram_bytes;
    size_t pb=pool_bytes(block);
    l->pool=lalloc(l,pb,16,false);
    if (!l->pool || (uintptr_t)l->pool%16u) {
        if (l->pool) lfree(l,l->pool,pb,false);
        h->analysis.on_state(h->analysis.user,SGSA_BLOCKED_MEMORY,SGSA_NO_MEMORY);
        memset(l,0,sizeof *l); h->analysis.release(h->analysis.user,l,sizeof *l,true);
        return SGSA_NO_MEMORY;
    }
    memset(l->pool,0,pb);
    l->input[0]=l->pool; l->input[1]=l->pool+block;
    l->working=(aura_live_frame_t *)(void *)(l->pool+2u*block);
    l->ui=(ui_slot_t *)(void *)(l->pool+2u*block+sizeof(aura_live_frame_t));
    for (unsigned j=0;j<AURA_LIVE_UI_SLOTS;++j) atomic_init(&l->ui[j].state,UI_FREE);
    sgsa_host_t sh={.user=l,.consume_consent=cconsent,.alloc=calloc_cb,.release=free_cb,
        .on_state=state_cb,.post=post_cb,.finish=finish_cb,
        .load=load_cb,.store=store_cb,.erase=erase_cb};
    sgsa_config_t sc={c->start_hz,c->end_hz,c->generation,c->samples,c->gain};
    int rc=SGSA_INVALID;
    if (band) rc=sgsa_start_aur1_band(&l->analyzer,&sh,&sc,restricted);
#ifndef AURA_MAGNITUDE_ONLY
    else if (tiles==SGSA_AUR1_DENSE_TILES) rc=sgsa_start_aur1_overlap(&l->analyzer,&sh,&sc);
    else if (receive) rc=sgsa_start_aur1(&l->analyzer,&sh,&sc);
    else rc=sgsa_start(&l->analyzer,&sh,&sc);
#endif
    if (rc!=SGSA_OK) {
        memset(l->pool,0,pb); lfree(l,l->pool,pb,false);
        memset(l,0,sizeof *l); h->analysis.release(h->analysis.user,l,sizeof *l,true);
        return rc;
    }
    l->managed=managed;
    if (managed) {
        bool opened=h->session_begin(h->user,c);
#ifdef AURA_SECURE
        aura_secure_stream_t *stream=h->stream;
        if (opened) {
            stream->client.route=stream->hosted;
            stream->client.exchange=aura_hosted_transport_exchange;
            opened=stream->ticket.generation==c->generation && stream->ticket.restricted==restricted &&
                   aus_open(&stream->client.session,&stream->ticket,&stream->keys,false);
            if (opened) opened=stream->attached=aura_hosted_transport_attach(stream->hosted);
        }
#endif
        if (!opened) {
            bool denied=false;
#ifdef AURA_SECURE
            denied=stream->blocked_memory && stream->blocked_memory(h->user,c->generation);
#endif
            bool restored=restore_session(l,false);
            if (sgsa_stop(&l->analyzer)!=SGSA_OK) restored=false;
            if (denied) h->analysis.on_state(h->analysis.user,SGSA_BLOCKED_MEMORY,SGSA_NO_MEMORY);
            memset(l->pool,0,pb); lfree(l,l->pool,pb,false);
            if (!restored) h->inhibit(h->user);
            memset(l,0,sizeof *l); h->analysis.release(h->analysis.user,l,sizeof *l,true);
            return !restored ? SGSA_RESTORE : denied ? SGSA_NO_MEMORY : SGSA_NOT_READY;
        }
        l->session_active=true;
    }
    l->stats.psram_peak_bytes=pb+l->stats.analyzer_bytes;
    l->stats.acquisition_rate_millihz=(uint32_t)(1000000000ull/c->acquisition_period_us);
    l->stats.processing_rate_millihz=(uint32_t)(1000000000ull/c->processing_period_us);
    l->stats.presentation_rate_millihz=(uint32_t)(1000000000ull/c->presentation_period_us);
    l->stats.running=true; l->next_acquire=l->next_process=l->next_present=now;
    *out=l; return SGSA_OK;
}
#ifndef AURA_MAGNITUDE_ONLY
int aura_live_start(aura_live_t **out,const aura_live_host_t *h,
                    const aura_live_config_t *c,uint64_t now)
{ return live_start(out,h,c,now,false,NULL,0,false); }
int aura_live_start_managed(aura_live_t **out,const aura_live_host_t *h,
                            const aura_live_config_t *c,uint64_t now)
{ return live_start(out,h,c,now,true,NULL,0,false); }
int aura_live_start_aur1(aura_live_t **out,const aura_live_host_t *h,
                         const aura_live_config_t *c,uint64_t now,aura_aur1_receive_fn receive)
{ return receive ? live_start(out,h,c,now,true,receive,SGSA_AUR1_SPARSE_TILES,false) : SGSA_INVALID; }
int aura_live_start_aur1_overlap(aura_live_t **out,const aura_live_host_t *h,
                                 const aura_live_config_t *c,uint64_t now,aura_aur1_receive_fn receive)
{ return receive ? live_start(out,h,c,now,true,receive,SGSA_AUR1_DENSE_TILES,false) : SGSA_INVALID; }
#endif
#ifdef AURA_SECURE
int aura_live_start_secure(aura_live_t **out,const aura_live_host_t *h,
                           const aura_live_config_t *c,uint64_t now)
{
    if (!h || !c || !h->stream || !h->stream->hosted || h->stream->attached ||
        h->stream->client.session.open || c->transport_deadline_ms>AL_REPLY_MS ||
        h->stream->ticket.generation!=c->generation) return SGSA_INVALID;
    return live_start(out,h,c,now,true,aus_receive,SGSA_BAND_TILES,h->stream->ticket.restricted);
}
#else
int aura_live_start_aur1_band(aura_live_t **out,const aura_live_host_t *h,
                              const aura_live_config_t *c,uint64_t now,
                              aura_aur1_receive_fn receive,bool restricted)
{ return receive ? live_start(out,h,c,now,true,receive,SGSA_BAND_TILES,restricted) : SGSA_INVALID; }
#endif
int aura_live_cancel(aura_live_t *l)
{
    if (!l || !l->stats.running) return SGSA_NOT_READY;
    atomic_store_explicit(&l->cancelled,true,memory_order_release);
    return SGSA_OK;
}
static bool due(uint64_t now,uint64_t *next,uint32_t period)
{
    if (now<*next) return false;
    *next=now+period; /* skip missed periods: no catch-up burst */
    return true;
}
bool aura_live_acquire_step(aura_live_t *l,uint64_t now)
{
    if (!l || !l->stats.running || l->terminal || atomic_load_explicit(&l->cancelled,memory_order_acquire) ||
        !due(now,&l->next_acquire,l->cfg.acquisition_period_us)) return false;
    if (!l->host.authorized(l->host.user,l->cfg.generation) ||
        l->host.cancelled(l->host.user,l->cfg.generation)) {
        atomic_store_explicit(&l->cancelled,true,memory_order_release);
        return false;
    }
    ++l->stats.acquisition_attempts;
    if (l->input_count==AURA_LIVE_INPUT_SLOTS) { ++l->stats.acquisition_drops; return false; }
    unsigned slot=(l->input_head+l->input_count)%AURA_LIVE_INPUT_SLOTS;
    size_t n=0;
    uint32_t generation=0;
    bool received;
    if (l->receive_aur1) received=
#ifdef AURA_SECURE
        l->receive_aur1(&l->host.stream->client,&generation,l->input[slot],SGSA_AUR1_BYTES,
#else
        l->receive_aur1(l->host.user,&generation,l->input[slot],SGSA_AUR1_BYTES,
#endif
                        &n,l->cfg.transport_deadline_ms);
#ifdef AURA_MAGNITUDE_ONLY
    else received=false;
#else
    else received=l->host.receive_block(l->host.user,l->cfg.samples,l->cfg.generation,
                              l->input[slot],block_bytes(),&n,l->cfg.transport_deadline_ms);
#endif
    if (!received) {
        ++l->stats.source_errors;
        (void)sgsa_source_error(l->analyzer);
        l->terminal=true;
        return false;
    }
    sgsa_block_info_t b;
    bool valid=false;
    if (l->receive_aur1) valid=
        (generation==l->cfg.generation && sgsa_inspect_aur1(l->input[slot],n,&b));
#ifndef AURA_MAGNITUDE_ONLY
    else valid=
        (sgsa_inspect_block(l->input[slot],n,&b) && b.generation==l->cfg.generation &&
         b.samples==l->cfg.samples && b.gain==l->cfg.gain);
#endif
    if (!valid) {
        ++l->stats.malformed_blocks;
        (void)sgsa_source_error(l->analyzer); l->terminal=true; return false;
    }
    l->source_generation[slot]=generation;
    l->arrival[slot]=now;
    l->input_length[slot]=n;
    ++l->input_count; ++l->stats.acquisitions;
#ifdef AURA_SECURE
    if (l->input_count>l->stats.input_high_water) l->stats.input_high_water=l->input_count;
#endif
    return true;
}
static void copy_analysis(aura_live_t *l,const sgsa_frame_t *f)
{
    aura_live_frame_t *o=l->working; const sgsa_row_t *r=&f->row;
    o->token=(aura_live_token_t){r->generation,r->frame_id,0};
    o->timestamp_us=r->timestamp_us; o->baseline_us=f->baseline_us;
    o->start_hz=r->start_hz; o->end_hz=r->end_hz; o->hints=r->metrics.hints;
    o->carrier_hz=r->metrics.carrier_hz; o->floor_db10=r->metrics.floor_db10;
    o->bins=(uint16_t)r->bins; o->occupancy_permille=r->metrics.occupancy_permille;
    o->measured_hz=r->metrics.measured_hz; o->coverage=r->metrics.coverage;
    o->channel_count=(uint8_t)r->metrics.channel_count;
    o->confidence_pct=r->metrics.confidence_pct;
    o->observations=r->metrics.observations;
    o->controls=l->controls;
    o->synthetic=l->synthetic;
    o->has_baseline=f->baseline_db10!=NULL; o->comparison_valid=o->has_baseline;
    memcpy(o->channels,r->metrics.channels,r->metrics.channel_count*sizeof o->channels[0]);
    memcpy(o->db10,r->db10,r->bins*sizeof o->db10[0]);
    memcpy(o->average_db10,f->average_db10,r->bins*sizeof o->average_db10[0]);
    memcpy(o->peak_hold_db10,f->peak_db10,r->bins*sizeof o->peak_hold_db10[0]);
    if (f->baseline_db10) {
        memcpy(o->baseline_db10,f->baseline_db10,r->bins*sizeof o->baseline_db10[0]);
        memcpy(o->delta_db10,f->delta_db10,r->bins*sizeof o->delta_db10[0]);
    } else for (size_t j=0;j<r->bins;++j)
        o->baseline_db10[j]=o->delta_db10[j]=SGSA_MISSING;
    l->newest_frame=r->frame_id;
}
bool aura_live_process_step(aura_live_t *l,uint64_t now)
{
    if (!l || !l->stats.running || l->terminal || atomic_load_explicit(&l->cancelled,memory_order_acquire) ||
        !due(now,&l->next_process,l->cfg.processing_period_us)) return false;
    if (!l->host.authorized(l->host.user,l->cfg.generation) ||
        l->host.cancelled(l->host.user,l->cfg.generation)) {
        atomic_store_explicit(&l->cancelled,true,memory_order_release);
        return false;
    }
    if (!l->input_count) return false;
    unsigned slot=l->input_head;
#ifndef AURA_MAGNITUDE_ONLY
    sgsa_block_info_t b;
    if (!l->receive_aur1 && !sgsa_inspect_block(l->input[slot],l->input_length[slot],&b)) {
        ++l->stats.malformed_blocks; l->input_head=(l->input_head+1u)%AURA_LIVE_INPUT_SLOTS;
        --l->input_count; return false;
    }
    if (!l->receive_aur1 && (b.sequence!=l->sequence || b.generation!=l->cfg.generation)) {
        ++l->stats.stale_blocks; l->input_head=(l->input_head+1u)%AURA_LIVE_INPUT_SLOTS;
        --l->input_count; (void)sgsa_source_error(l->analyzer); l->terminal=true; return false;
    }
#endif
    uint64_t cost_start=l->host.clock_us(l->host.user);
    if (l->receive_aur1 && !(l->sequence%l->tiles_per_sweep)) l->sweep_arrival=l->arrival[slot];
    int rc=SGSA_INVALID;
    if (l->receive_aur1) {
        const uint8_t *p=l->input[slot];
        l->synthetic=!(p[24]|p[25]|p[26]|p[27]);
        rc=
        sgsa_feed_aur1(l->analyzer,l->source_generation[slot],l->input[slot],l->input_length[slot]);
    }
#ifndef AURA_MAGNITUDE_ONLY
    else rc=sgsa_feed(l->analyzer,l->input[slot],l->input_length[slot]);
#endif
    uint64_t cost_end=l->host.clock_us(l->host.user);
    if (cost_end>=cost_start) l->stats.processing_time_us+=cost_end-cost_start;
    l->input_head=(l->input_head+1u)%AURA_LIVE_INPUT_SLOTS; --l->input_count;
    if (rc!=SGSA_OK) {
        if (rc==SGSA_ORDER) ++l->stats.stale_blocks; else ++l->stats.malformed_blocks;
        l->terminal=true; return false;
    }
    ++l->sequence; ++l->stats.processed_blocks;
    sgsa_frame_t frame;
    if (sgsa_frame(l->analyzer,&frame)==SGSA_OK && frame.row.frame_id>l->newest_frame) {
        copy_analysis(l,&frame); ++l->stats.processed_frames;
        uint64_t origin=l->receive_aur1 ? l->sweep_arrival : frame.row.timestamp_us;
        uint64_t latency=now>origin ? now-origin : 0;
        l->stats.total_latency_us+=latency;
        if (latency>l->stats.max_latency_us) l->stats.max_latency_us=latency;
    }
    return true;
}
bool aura_live_present_step(aura_live_t *l,uint64_t now)
{
    if (!l || !l->stats.running || l->terminal || atomic_load_explicit(&l->cancelled,memory_order_acquire) ||
        !due(now,&l->next_present,l->cfg.presentation_period_us) || !l->newest_frame) return false;
    if (l->newest_frame==l->last_presented_frame) return false;
    unsigned slot=AURA_LIVE_UI_SLOTS;
    for (unsigned j=0;j<AURA_LIVE_UI_SLOTS;++j) {
        unsigned expected=UI_FREE;
        if (atomic_compare_exchange_strong_explicit(&l->ui[j].state,&expected,UI_WRITING,
                memory_order_acq_rel,memory_order_relaxed)) { slot=j; break; }
    }
    if (slot==AURA_LIVE_UI_SLOTS) {
        uint64_t oldest=UINT64_MAX;
        for (unsigned j=0;j<AURA_LIVE_UI_SLOTS;++j) {
            if (atomic_load_explicit(&l->ui[j].state,memory_order_acquire)==UI_READY &&
                l->ui[j].frame_id<oldest) { oldest=l->ui[j].frame_id; slot=j; }
        }
        if (slot<AURA_LIVE_UI_SLOTS) {
            unsigned expected=UI_READY;
            if (!atomic_compare_exchange_strong_explicit(&l->ui[slot].state,&expected,UI_WRITING,
                    memory_order_acq_rel,memory_order_relaxed)) slot=AURA_LIVE_UI_SLOTS;
        }
    }
    if (slot==AURA_LIVE_UI_SLOTS) {
        ++l->stats.ui_drops;
#ifdef AURA_SECURE
        // Drop this presentation once, even when UI ticks outpace complete sweeps.
        l->last_presented_frame=l->newest_frame;
#endif
        return false;
    }
    l->ui[slot].frame=*l->working;
    l->ui[slot].frame.token.slot=(uint8_t)slot;
    l->ui[slot].frame_id=l->newest_frame;
    atomic_store_explicit(&l->ui[slot].state,UI_READY,memory_order_release);
    atomic_store_explicit(&l->latest_ui,slot,memory_order_release);
    l->last_presented_frame=l->newest_frame;
    ++l->stats.presented_frames;
#ifdef AURA_MAGNITUDE_ONLY
    if (!l->host.frame_ready(l->host.user,l->cfg.generation,l->newest_frame))
        ++l->stats.notification_drops;
#endif
    (void)now;
    return true;
}
static int control_ready(aura_live_t *l)
{
    if (!l || !l->stats.running || l->terminal || atomic_load(&l->cancelled)) return SGSA_NOT_READY;
    if (!l->host.authorized(l->host.user,l->cfg.generation) ||
        l->host.cancelled(l->host.user,l->cfg.generation)) return SGSA_NO_CONSENT;
    if (l->input_count || (l->tiles_per_sweep && l->sequence%l->tiles_per_sweep)) return SGSA_BUSY;
    return SGSA_OK;
}
int aura_live_set_controls(aura_live_t *l,sgsa_controls_t controls)
{
    int rc=control_ready(l);
    if (!rc) rc=sgsa_set_controls(l->analyzer,controls);
    if (!rc) l->controls=controls;
    return rc;
}
int aura_live_reset_peak(aura_live_t *l)
{
    int rc=control_ready(l);
    return rc ? rc : sgsa_reset_peak(l->analyzer);
}
int aura_live_snapshot(aura_live_t *l,sgsa_snapshot_op_t operation)
{
    if (!l || !l->stats.running) return SGSA_NOT_READY;
    if (!l->host.authorized(l->host.user,l->cfg.generation) ||
        l->host.cancelled(l->host.user,l->cfg.generation)) return SGSA_NO_CONSENT;
    int rc=control_ready(l);
    return rc ? rc : sgsa_snapshot(l->analyzer,operation);
}
int aura_live_history_copy(aura_live_t *l,size_t age,sgsa_row_t *meta,
                           int16_t *db10,size_t capacity)
{
    if (!l || !meta || !db10 || !l->stats.running) return SGSA_INVALID;
    sgsa_row_t view;
    int rc=sgsa_history(l->analyzer,age,&view);
    if (rc!=SGSA_OK) return rc;
    if (capacity<view.bins) return SGSA_INVALID;
    memcpy(db10,view.db10,view.bins*sizeof *db10);
    *meta=view; meta->db10=db10;
    return SGSA_OK;
}
int aura_live_stats(const aura_live_t *l,aura_live_stats_t *o)
{ if (!l||!o) return SGSA_INVALID; *o=l->stats; o->cancelled=atomic_load_explicit(&l->cancelled,memory_order_acquire); return SGSA_OK; }
bool aura_live_frame_acquire_latest(aura_live_t *l,const aura_live_frame_t **out,aura_live_token_t *t)
{
    if (!l||!out||!t) return false;
    *out=NULL;
    for (unsigned attempt=0;attempt<AURA_LIVE_UI_SLOTS;++attempt) {
        unsigned i=atomic_load_explicit(&l->latest_ui,memory_order_acquire);
        if (i>=AURA_LIVE_UI_SLOTS) return false;
        unsigned expected=UI_READY;
        if (!atomic_compare_exchange_strong_explicit(&l->ui[i].state,&expected,UI_LEASED,
                memory_order_acq_rel,memory_order_relaxed)) continue;
        *out=&l->ui[i].frame; *t=l->ui[i].frame.token; return true;
    }
    return false;
}
bool aura_live_frame_release(aura_live_t *l,aura_live_token_t t)
{
    if (!l||t.slot>=AURA_LIVE_UI_SLOTS) return false;
    ui_slot_t *s=&l->ui[t.slot];
    if (atomic_load_explicit(&s->state,memory_order_acquire)!=UI_LEASED) return false;
    if (s->frame.token.generation!=t.generation||s->frame.token.frame_id!=t.frame_id) return false;
    unsigned expected=UI_LEASED;
    return atomic_compare_exchange_strong_explicit(&s->state,&expected,UI_FREE,
            memory_order_release,memory_order_relaxed);
}
int aura_live_stop(aura_live_t **owner)
{
    if (!owner) return SGSA_INVALID;
    aura_live_t *l=*owner;
    if (!l) return SGSA_OK;
    if (l->closing) goto release_pool;
    l->closing=true;
    atomic_store_explicit(&l->latest_ui,UINT32_MAX,memory_order_release);
    int rc=sgsa_stop(&l->analyzer); l->stats.running=false;
    bool restored=true;
    if (l->managed && l->session_active) {
        restored=restore_session(l,rc==SGSA_OK && !l->terminal && !l->input_count &&
            (!l->tiles_per_sweep || !(l->sequence%l->tiles_per_sweep)) &&
            !atomic_load_explicit(&l->cancelled,memory_order_acquire));
        l->session_active=false;
    }
    l->stats.processing_drops+=l->input_count;
    if (rc!=SGSA_OK || !restored) {
        ++l->stats.recovery_failures;
        l->host.inhibit(l->host.user);
    }
    if (atomic_load_explicit(&l->cancelled,memory_order_acquire)) {
        ++l->stats.cancellations;
        if (rc==SGSA_OK && restored) ++l->stats.recoveries;
    }
    l->shutdown_result=rc!=SGSA_OK || !restored ? SGSA_RESTORE : SGSA_OK;
release_pool:
    for (unsigned j=0;j<AURA_LIVE_UI_SLOTS;++j)
        if (atomic_load_explicit(&l->ui[j].state,memory_order_acquire)==UI_LEASED)
            return SGSA_BUSY;
    int result=l->shutdown_result;
    size_t pb=l->stats.input_pool_bytes+l->stats.ui_pool_bytes;
    memset(l->pool,0,pb); lfree(l,l->pool,pb,false);
    aura_live_host_t h=l->host; memset(l,0,sizeof *l); *owner=NULL;
    h.analysis.release(h.analysis.user,l,sizeof *l,true);
    return result;
}

#ifdef AURA_MAGNITUDE_ONLY
int aura_live_tick(aura_live_t **owner,uint64_t now)
{
    if (!owner || !*owner) return SGSA_NOT_READY;
    aura_live_t *l=*owner;
    if (l->closing) return aura_live_stop(owner);
    (void)aura_live_acquire_step(l,now);
    (void)aura_live_process_step(l,now);
    if (!l->host.authorized(l->host.user,l->cfg.generation) ||
        l->host.cancelled(l->host.user,l->cfg.generation)) atomic_store(&l->cancelled,true);
    if (l->terminal || atomic_load(&l->cancelled)) {
        int cause=l->terminal ? SGSA_SOURCE : SGSA_NO_CONSENT;
        int rc=aura_live_stop(owner);
        return rc ? rc : cause;
    }
    (void)aura_live_present_step(l,now);
    return SGSA_OK;
}
#endif
