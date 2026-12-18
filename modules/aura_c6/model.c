// SPDX-License-Identifier: AGPL-3.0-only
// Closed simulation of snapshot I/O. Only caller-owned RAM is addressed.
#include "local.h"
#include <string.h>

enum { WORDS=AURA_RX_BANK_BYTES/4u, DONE=1u<<18, FIRE=1u<<19, RATE=1u<<15 };
enum { PREFIX_WORDS=(AURA_C6_MODEL_BYTES-AURA_RX_BANK_BYTES)/4u };
_Static_assert(PREFIX_WORDS==(AURA_C6_SINGLE_BANK ? 0u : (unsigned)WORDS),"bank offset");
_Static_assert(AURA_RX_BANK_ADDR+AURA_RX_BANK_BYTES==0x40860000u,"upper level");
_Static_assert(AURA_PAIRS+4u<=WORDS,"burst plus guard");
_Static_assert(AURA_PAIRS==4096 && AURA_RATE_HZ==40000000,"snapshot profile");
static struct {
    aura_rx_t rx;
    aura_tuning_t tune;
    aura_tuning_readback_t actual,saved;
    uint32_t *arena,regs[4],seq;
    uint64_t now,stamp;
    bool limited,held,locked,exclusive,wifi,ble,armed,restored,finished,broken,owner_lost;
} sim;

// Each fault is exclusive to native tests and cannot be selected in the image.
#if defined(AURA_C6_TEST) && !defined(ESP_PLATFORM)
static int model_fault;
void model_test_fault(int fault) { model_fault=fault; }
#define FAULT(x) (model_fault==(x))
#else
#define FAULT(x) false
#endif

static bool radio(void *p)
{ return p==&sim && sim.exclusive && !sim.wifi && !sim.ble; }
// Model only. No wake, retune calibration or attempt to repair stale state.
static bool passive_ready(void)
{
    return sim.actual.passive && sim.actual.clock_40m && sim.actual.table_current &&
           !FAULT(STALE_CAL) && !FAULT(WAKE_PENDING) &&
           !(FAULT(BACKGROUND_CAL) && sim.armed);
}
static bool qualified(void *p)
{ return p==&sim && sim.arena && !sim.broken && !cancelled() && passive_ready(); }
static bool allowed(void *p,uint32_t hz,uint8_t gain)
{
    return qualified(p) && gain==MODEL_GAIN && c6_nominal_lo(hz) &&
           (!sim.limited || hz<=2462000000u);
}
// Translate only the logical upper level. Never construct a pointer into an
// unowned neighbour, including on an injected out-of-range write.
static uint32_t *bank_span(uintptr_t addr,size_t bytes)
{
    if (!sim.arena || addr<AURA_RX_BANK_ADDR || (addr&3u) || !bytes ||
        (bytes&3u) || bytes>AURA_RX_BANK_BYTES ||
        addr-AURA_RX_BANK_ADDR>AURA_RX_BANK_BYTES-bytes) return NULL;
    return sim.arena+PREFIX_WORDS+(addr-AURA_RX_BANK_ADDR)/4u;
}
static volatile uint32_t *lease(void *p)
{
    if (!radio(p) || sim.held || !qualified(p)) return NULL;
    uint32_t *grant=bank_span(AURA_RX_BANK_ADDR,AURA_RX_BANK_BYTES);
    if (!grant) return NULL;
    sim.held=true;
    return grant;
}
static bool ticket(void *p,volatile uint32_t *b)
{
    return p==&sim && sim.held && !sim.locked && b &&
           b==bank_span(AURA_RX_BANK_ADDR,AURA_RX_BANK_BYTES) &&
           !sim.owner_lost && !(FAULT(BANK_LOST) && sim.armed) && aura_c6_bank_proven();
}
static bool give_back(void *p,volatile uint32_t *b)
{
    if (!ticket(p,b)) return false;
    sim.held=false;
    return true;
}
static bool lower_clean(void)
{
#if !AURA_C6_SINGLE_BANK
    const volatile uint32_t *a=sim.arena;
    for (unsigned j=0;j<WORDS;++j) if (a[j]!=(0xd3600000u|j)) return false;
#endif
    return true;
}
static uint64_t clock_us(void *p) { (void)p;return ++sim.now; }
static bool save(void *p) { sim.saved=sim.actual;return radio(p); }
static bool read_state(void *p,aura_tuning_readback_t *r) { *r=sim.actual;return radio(p); }
static bool select_lo(void *p,const aura_tuning_plan_t *plan)
{
    if (!radio(p) || plan->pll_mhz!=plan->reference_mhz ||
        !allowed(p,plan->pll_mhz*1000000u,plan->manual_index)) return false;
    sim.actual.center_hz=plan->pll_mhz*1000000u;
    sim.actual.pll_locked=!FAULT(BAD_PLL);
    return true;
}
static bool manual(void *p,uint8_t gain)
{ sim.actual.manual=true;sim.actual.gain_index=gain;return radio(p); }
static bool settle(void *p,uint32_t us) { sim.now+=us;return radio(p); }
static bool restore(void *p)
{
    sim.actual=sim.saved;
    if (FAULT(RESTORE_FAIL)) sim.actual.center_hz++;
    return radio(p);
}
static bool restored(void *p)
{
    sim.restored=radio(p) && sim.actual.center_hz==sim.saved.center_hz &&
                 sim.actual.manual==sim.saved.manual && !sim.held;
    return sim.restored;
}
static bool finish_tuning(void *p,bool safe)
{ sim.finished=safe && sim.restored && radio(p);return sim.finished; }

static void lock_model(void *p) { (void)p;sim.locked=true; }
static void unlock_model(void *p) { (void)p;sim.locked=false; }
static uint64_t elapsed(void *p)
{
    (void)p;
    if (!sim.armed || FAULT(FROZEN_CLOCK)) return sim.stamp;
    if (FAULT(NO_DONE) || FAULT(AT_DEADLINE)) return sim.stamp+AURA_RX_DEADLINE_US;
    return sim.stamp+(FAULT(BEFORE_DEADLINE) ? AURA_RX_DEADLINE_US-1u : 103u);
}
static uint32_t read_model(void *p,aura_rx_reg_t k)
{ (void)p;return sim.regs[k]; }
static void write_model(void *p,aura_rx_reg_t k,uint32_t v)
{
    if (!sim.locked || !sim.held || !radio(p)) { sim.broken=true;return; }
    if (k!=AURA_RX_CTRL) {
        if (k==AURA_RX_OWNER && sim.armed && sim.regs[k]!=0x400u) {
            // Never hand the grant back after an unexplained writer change.
            sim.owner_lost=sim.broken=true;
            return;
        }
        sim.regs[k]=v;
        return;
    }
    const uint32_t run=0x80000000u|RATE|AURA_PAIRS;
    if (v&FIRE) {
        sim.armed=true;
        if (sim.regs[k]!=run || v!=(run|FIRE) || sim.regs[AURA_RX_OWNER]!=0x400u ||
            sim.regs[AURA_RX_SOURCE]!=(15u<<15) ||
            sim.regs[AURA_RX_FORMAT]!=((1u<<6)|(2u<<12)|(3u<<18))) sim.broken=true;
    }
    if (!v && sim.armed && FAULT(STUCK_WRITER)) return;
    if (v==run && sim.regs[k]==(run|FIRE) && !sim.broken &&
        !FAULT(NO_DONE) && !FAULT(FROZEN_CLOCK)) {
        uint32_t *words=bank_span(AURA_RX_BANK_ADDR,4u*(AURA_PAIRS+4u));
        if (!words || !passive_ready() || sim.rx.bank!=words) {
            sim.broken=true;
            return;
        }
        if (FAULT(CANCEL_TRIGGER)) aura_c6_request_stop();
        size_t count=aura_c6_synthetic(words,AURA_PAIRS,sim.seq,sim.limited);
        if (count==AURA_PAIRS) v|=DONE;
        if (FAULT(TAIL_WRITE)) words[AURA_PAIRS]=0;
        if (FAULT(LAST_WORD)) words[WORDS-1]=0;
#if !AURA_C6_SINGLE_BANK
        if (FAULT(LOWER_WRITE)) sim.arena[WORDS-1]=0;
#else
        if (FAULT(LOWER_WRITE) && !bank_span(AURA_RX_BANK_ADDR-4u,4)) sim.broken=true;
#endif
        if (FAULT(HIGH_WRITE) && !bank_span(AURA_RX_BANK_ADDR+AURA_RX_BANK_BYTES,4)) sim.broken=true;
        if (FAULT(WRONG_OWNER)) sim.regs[AURA_RX_OWNER]=0;
        if (FAULT(GAIN_CHANGED)) words[19]^=1u<<20;
    }
    if (v==(RATE|AURA_PAIRS|DONE)) {
        v&=~(uint32_t)DONE;
        if (FAULT(BAD_RATE)) v^=RATE;
    }
    sim.regs[k]=v;
}

static const aura_rx_io_t io={&sim,read_model,write_model,elapsed,lock_model,unlock_model};
static const aura_tuning_ops_t ops={
    .user=&sim,.radio_exclusive=radio,.qualified=qualified,.allowed=allowed,
    .lease=lease,.bank_access=ticket,.release=give_back,.time_us=clock_us,
    .save=save,.read=read_state,.select=select_lo,.set_manual=manual,.wait_us=settle,
    .restore=restore,.restored=restored,.finish=finish_tuning
};
static const aura_rx_owner_t *binding;
bool model_tuning_ops(const aura_tuning_ops_t *p) { return p==&ops; }
bool model_rx_ops(const aura_rx_owner_t *o,const aura_rx_io_t *i)
{ return binding && o==binding && i==&io; }

bool model_start(uint32_t *arena,bool limited)
{
    if (!arena || sim.arena) return false;
    sim.arena=arena;sim.limited=limited;
    sim.wifi=sim.ble=true;
    sim.actual=(aura_tuning_readback_t){.center_hz=2412000000u,.ctrl7=79u<<8,
        .passive=true,.clock_40m=true,.table_current=true,.pll_locked=true};
#if !AURA_C6_SINGLE_BANK
    for (unsigned j=0;j<WORDS;++j) arena[j]=0xd3600000u|j;
#endif
    aura_rx_owner_t owner;
    if (!aura_tuning_init(&sim.tune,&ops,&owner)) return false;
    binding=&owner;
    bool ok=aura_rx_init(&sim.rx,&owner,&io);
    binding=NULL;
    if (!ok) return false;
    for (unsigned i=0;i<AURA_BAND_TILES;++i) {
        aura_tile_t t=band_tile(i,limited);
        t.shift=0;
        if (!aura_rx_supports(&sim.rx,tile_center(t),MODEL_GAIN,AURA_PAIRS)) return false;
    }
    sim.wifi=FAULT(WIFI_BUSY);sim.ble=FAULT(BLE_BUSY);
    sim.exclusive=!sim.wifi && !sim.ble;
    return aura_rx_enter(&sim.rx);
}

bool model_render(const volatile uint32_t *bank,size_t n,uint64_t t,render_t *r)
{
    if (!r || !r->frame || !sim.rx.busy || !sim.rx.active || bank!=sim.rx.bank ||
        n!=AURA_PAIRS || t!=sim.stamp || !lower_clean() || !qualified(&sim) ||
        !ticket(&sim,sim.rx.bank) || !spectrum_tile(bank,r->tile,sim.seq,t,0,r->frame)) return false;
    if (FAULT(LOSS_DURING_FFT)) sim.exclusive=false;
    return radio(&sim) && qualified(&sim) && ticket(&sim,sim.rx.bank);
}
bool model_tile(aura_tile_t tile,uint32_t seq,uint64_t timestamp,aura_frame_t *encoded)
{
    aura_tile_t expected=band_tile(seq%6,sim.limited);
    if (!encoded || tile.channel!=expected.channel || tile.shift!=expected.shift ||
        timestamp>UINT64_MAX-AURA_RX_DEADLINE_US) return false;
    sim.armed=false;sim.seq=seq;sim.stamp=timestamp;
    if (FAULT(EXPIRE)) sim.exclusive=false;
    render_t render_args={tile,encoded};
    tile.shift=0;
    return aura_rx_local_tile(&sim.rx,tile_center(tile),MODEL_GAIN,&render_args) &&
           !sim.broken && lower_clean();
}
bool model_releasable(void) { return !sim.held && !sim.locked && !sim.rx.bank; }
bool model_stop(void)
{
    if (!sim.arena) return true;
    bool clean=!sim.rx.initialized || aura_rx_leave(&sim.rx);
    clean=clean && model_releasable() && !sim.broken && lower_clean() &&
          (!sim.exclusive || sim.finished);
    if (clean) {
        sim.exclusive=false;
        // The modeled restore request and service observations are distinct.
        sim.wifi=true;
        sim.ble=true;
        bool wifi_confirmed=sim.wifi && !FAULT(WIFI_FAIL);
        bool ble_confirmed=sim.ble && !FAULT(BLE_FAIL);
        clean=wifi_confirmed && ble_confirmed;
    }
    if (model_releasable()) memset(&sim,0,sizeof sim);
    return clean;
}
