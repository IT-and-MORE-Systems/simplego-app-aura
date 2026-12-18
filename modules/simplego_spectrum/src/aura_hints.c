// SPDX-License-Identifier: AGPL-3.0-only
/* Energy-only descriptors for SimpleGo Aura (simplego.aura). */
#include "aura_hints.h"
#include "aur1_grid.h"
#include <string.h>

enum {
    LOW = -1400, HIGH = 60, MIN_REFERENCE = -1200, MIN_SIGNAL = -1050,
    LIFT = 80, PROMINENCE = 180, CONTINUITY = 4, TILE = 128
};
_Static_assert(HIGH - LOW + 1 == AURA_LEVELS, "Bad histogram bounds");
_Static_assert(SGSA_MAX_BINS <= 3200 && SGSA_MAX_CHANNELS >= 17, "Bad profile limits");
_Static_assert(SGSA_BIN_HZ * TILE == 20000000u, "Expected 20 MHz tiles");
_Static_assert(sizeof(aura_hints_t) <= 100000, "Hint scratch limit");

void aura_hints_reset(aura_hints_t *s)
{
    if (s) memset(s, 0, sizeof(*s));
}

static bool valid(int16_t value)
{
    return value == SGSA_MISSING || (value >= LOW && value <= HIGH);
}

/* Exact nearest-rank 20th percentile in 0.1 dB using bounded histogram storage. */
static int16_t floor20(aura_hints_t *s, const int16_t *v, size_t lo, size_t hi)
{
    memset(s->levels, 0, sizeof(s->levels));
    unsigned count = 0;
    for (size_t i = lo; i < hi; ++i) {
        if (v[i] == SGSA_MISSING) continue;
        ++s->levels[v[i] - LOW];
        ++count;
    }
    if (!count) return SGSA_MISSING;
    unsigned rank = (count + 4u) / 5u;
    for (int j = 0; j < AURA_LEVELS; ++j) {
        if (s->levels[j] >= rank) return (int16_t)(LOW + j);
        rank -= s->levels[j];
    }
    return SGSA_MISSING;
}

static uint8_t advance(uint8_t previous, bool present)
{
    if (!present) return 0;
    return previous < CONTINUITY ? (uint8_t)(previous + 1u) : CONTINUITY;
}

/* Return the strongest persistent local maximum. Reject missing flanks,
 * flat tops wider than two bins, and a single step at a filter edge. */
static uint32_t grid_origin(const aura_hints_t *s)
{ return s->bins==SGSA_BAND_BINS ? SGSA_BAND_ORIGIN : s->start_hz; }

static uint32_t grid_end(const aura_hints_t *s)
{ return s->bins==SGSA_BAND_BINS ? SGSA_BAND_HI : s->start_hz+(uint32_t)s->bins*SGSA_BIN_HZ; }

static uint32_t carrier(aura_hints_t *s, const int16_t *v, int offset)
{
    uint32_t center = 0;
    int strongest = LOW;
    for (size_t i = 8; i + 8 < s->bins; ++i) {
        int p = v[i];
        bool ok = p >= MIN_SIGNAL-offset && v[i-1] != SGSA_MISSING && v[i+1] != SGSA_MISSING &&
                  v[i-2] != SGSA_MISSING && v[i+2] != SGSA_MISSING && p > v[i-2] &&
                  p > v[i-1] && p >= v[i+1] && p > v[i+2];
        for (size_t d = 3; ok && d <= 8; ++d) {
            ok = v[i-d] != SGSA_MISSING && v[i+d] != SGSA_MISSING &&
                 p - v[i-d] >= PROMINENCE-offset && p - v[i+d] >= PROMINENCE-offset;
        }
        s->peaks[i] = advance(s->peaks[i], ok);
        if (s->peaks[i] == CONTINUITY && p > strongest) {
            strongest = p;
            center = grid_origin(s) + (uint32_t)i * SGSA_BIN_HZ + SGSA_BIN_HZ / 2u;
        }
    }
    return center;
}

/* A bin is missing, usable, or elevated. The reference mask never contributes
 * false zeroes to a denominator. Count entire sweeps, not elapsed radio time. */
enum { ABSENT, USABLE, HOT };
static bool classify(aura_hints_t *s, const int16_t *v, const int16_t *ref, int floor, int offset)
{
    const bool band = s->bins == SGSA_BAND_BINS;
    const bool aur1 = band || s->bins == SGSA_AUR1_BINS;
    const bool dense = aur1 && v[TILE] != SGSA_MISSING;
    const aur1_tile_t *plan = dense ? aur1_dense : aur1_sparse;
    unsigned tiles = band ? SGSA_BAND_TILES :
                     aur1 ? (dense ? SGSA_AUR1_DENSE_TILES : SGSA_AUR1_SPARSE_TILES)
                          : (unsigned)s->bins/TILE;
    unsigned raised = 0;
    memset(s->elevated, ABSENT, s->bins * sizeof(s->elevated[0]));
    for (unsigned t=0; t<tiles; ++t) {
        const aur1_tile_t *owner = band ? band_owner(t,s->limited) : aur1 ? plan+t : NULL;
        size_t start = owner ? owner->first : t*TILE;
        size_t end = owner ? owner->end : start+TILE;
        unsigned valid_count = 0, hot = 0;
        for (size_t i = start; i < end; ++i) {
            if (v[i] == SGSA_MISSING || (ref && (ref[i] == SGSA_MISSING ||
                                      (!aur1 && ref[i] < MIN_REFERENCE)))) continue;
            int local = ref && ref[i] > floor ? ref[i] : floor;
            /* A measured zero has finite resolution (one Q6 step). */
            if (aur1 && local < -903) local = -903;
            bool high = v[i] >= MIN_SIGNAL-offset && v[i] - local >= LIFT-offset;
            s->elevated[i] = high ? HOT : USABLE;
            hot += high;
            ++valid_count;
        }
        if (valid_count * 4 >= (end-start) * 3 && hot * 5 >= valid_count * 3) ++raised;
    }
    return ref && tiles >= 3 && raised * 4 >= tiles * 3;
}

/* Integrate the actual intersection in Hz, including fractional edge cells.
 * The denominator excludes missing cells. Round once after eight sweeps. */
static uint16_t occupied(aura_hints_t *s, size_t slot, size_t lo, size_t hi,
                         uint32_t left, uint32_t right, const int16_t *v,
                         uint32_t *measured, uint32_t *usable, uint32_t *hot)
{
    *measured = *usable = *hot = 0;
    if (left<s->start_hz) left=s->start_hz;
    if (right>grid_end(s)) right=grid_end(s);
    for (size_t i = lo; i < hi; ++i) {
        uint32_t a=grid_origin(s)+(uint32_t)i*SGSA_BIN_HZ, b=a+SGSA_BIN_HZ;
        if (a<left) a=left;
        if (b>right) b=right;
        if (b<=a || v[i]==SGSA_MISSING) continue;
        *measured+=b-a;
        if (s->elevated[i]!=ABSENT) *usable+=b-a;
        if (s->elevated[i]==HOT) *hot+=b-a;
    }
    s->occupancy[slot][s->cursor].valid=*usable;
    s->occupancy[slot][s->cursor].hot=*hot;
    uint64_t n = 0, sum = 0;
    for (size_t j = 0; j < s->count; ++j) {
        n+=s->occupancy[slot][j].valid;
        sum+=s->occupancy[slot][j].hot;
    }
    if (!*measured) return SGSA_OCCUPANCY_UNKNOWN;
    return n ? (uint16_t)((1000u*sum + n/2u)/n) : 0;
}

static size_t index_at(const aura_hints_t *s, uint32_t hz, bool upper)
{
    uint32_t first = grid_origin(s);
    if (hz <= first) return 0;
    size_t i = (hz-first+(upper ? SGSA_BIN_HZ-1u : 0u))/SGSA_BIN_HZ;
    return i < s->bins ? i : s->bins;
}

static void channel(aura_hints_t *s, const int16_t *v, bool broad, uint8_t kind,
                    uint8_t number, uint32_t mhz, sgsa_metrics_t *out)
{
    uint32_t center = mhz * 1000000u;
    /* AUR1 also reports partial and entirely unobserved markers. */
    if (s->bins != SGSA_AUR1_BINS && s->bins != SGSA_BAND_BINS &&
        (center < s->start_hz || center >= s->start_hz + s->bins * SGSA_BIN_HZ)) return;
    size_t id = out->channel_count++;
    sgsa_channel_t *ch = out->channels + id;
    ch->center_hz = center;
    ch->kind = kind;
    ch->channel = number;
    uint32_t half = kind == SGSA_WIFI ? 10000000u : 1000000u;
    size_t lo = index_at(s,center-half,false), hi = index_at(s,center+half,true);
    ch->floor_db10 = floor20(s, v, lo, hi);
    for (size_t i=lo; i<hi; ++i) {
        ch->measured_bins += v[i] != SGSA_MISSING;
        if (s->peaks[i] == CONTINUITY) {
            uint32_t hz = grid_origin(s) + (uint32_t)i * SGSA_BIN_HZ + SGSA_BIN_HZ / 2u;
            if (hz >= center-half && hz < center+half) ch->carrier = true;
        }
    }
    uint32_t n, hot;
    ch->occupancy_permille = occupied(s,id,lo,hi,center-half,center+half,v,&ch->measured_hz,&n,&hot);
    ch->coverage = !ch->measured_hz ? SGSA_UNAVAILABLE :
                   ch->measured_hz==2u*half ? SGSA_FULL : SGSA_PARTIAL;
    /* Require 75 percent of the nominal span, even at the edge of a scan. */
    bool busy = s->comparing && !broad && n * 4u >= 6u * half &&
                hot * 100u >= 35u * n;
    if (busy && kind == SGSA_BLE) {
        /* A narrow peak can spill into many bins of a 2 MHz marker. */
        for (size_t i = lo; i < hi; ++i) {
            if (s->peaks[i]) { busy = false; break; }
        }
    }
    s->busy[id] = advance(s->busy[id], busy);
    ch->busy = s->busy[id] == CONTINUITY;
    if (ch->busy) out->hints |= SGSA_HINT_BUSY;
}

static uint8_t confidence(unsigned n,uint32_t measured,uint32_t nominal)
{
    if (n>CONTINUITY) n=CONTINUITY;
    return (uint8_t)((100ull*n*measured)/(CONTINUITY*(uint64_t)nominal));
}

bool aura_hints_adjusted(aura_hints_t *s, uint32_t start_hz, size_t bins,
                       const int16_t *current, const int16_t *baseline, sgsa_metrics_t *out, int8_t sensitivity)
{
    bool aur1 = bins == SGSA_AUR1_BINS && start_hz == SGSA_AUR1_LO;
    bool band = bins == SGSA_BAND_BINS && start_hz == SGSA_BAND_LO;
    if (!s || !current || !out || bins < TILE || bins > SGSA_MAX_BINS ||
        (!aur1 && !band && (bins % TILE || start_hz % SGSA_TILE_HZ)) ||
        start_hz < 2200000000u || start_hz > 2680000000u ||
        start_hz + bins * SGSA_BIN_HZ > 2700000000u) return false;
    bool any = false, limited=band && current[SGSA_LIMITED_BINS]==SGSA_MISSING;
    for (size_t i = 0; i < bins; ++i) {
        if (!valid(current[i]) || (baseline && !valid(baseline[i]))) return false;
        if (aur1 || band) {
            bool missing = band ? limited && i>=SGSA_LIMITED_BINS :
                           current[TILE] == SGSA_MISSING && i % SGSA_AUR1_STRIDE >= TILE;
            if ((current[i] == SGSA_MISSING) != missing ||
                (baseline && (baseline[i] == SGSA_MISSING) != missing)) return false;
        }
        any |= current[i] != SGSA_MISSING;
    }
    if (!any) return false;
    if (s->bins != bins || s->start_hz != start_hz || s->comparing != (baseline != NULL) ||
        s->limited!=limited)
        aura_hints_reset(s);
    s->limited=limited;
    s->start_hz = start_hz;
    s->bins = bins;
    s->comparing = baseline != NULL;
    if (s->count < AURA_OBSERVATIONS) ++s->count;
    memset(out, 0, sizeof(*out));
    out->floor_db10 = floor20(s, current, 0, bins);
    int floor = baseline ? floor20(s, baseline, 0, bins) : out->floor_db10;
    int offset=10*sensitivity;
    bool broad = classify(s, current, baseline, floor, offset);
    s->broad = advance(s->broad, broad);
    if (s->broad == CONTINUITY) out->hints |= SGSA_HINT_BROAD;
    out->carrier_hz = carrier(s, current, offset);
    if (out->carrier_hz) out->hints |= SGSA_HINT_CARRIER;
    uint32_t used, hot;
    out->occupancy_permille = occupied(s,SGSA_MAX_CHANNELS,0,bins,start_hz,grid_end(s),
                                        current,&out->measured_hz,&used,&hot);
    out->coverage = out->measured_hz==grid_end(s)-start_hz ? SGSA_FULL : SGSA_PARTIAL;
    for (uint8_t n = 1; n <= 14; ++n)
        channel(s, current, broad, SGSA_WIFI, n, n == 14 ? 2484u : 2407u + 5u*n, out);
    channel(s, current, broad, SGSA_BLE, 37, 2402, out);
    channel(s, current, broad, SGSA_BLE, 38, 2426, out);
    channel(s, current, broad, SGSA_BLE, 39, 2480, out);
    out->observations=s->count;
    out->confidence_pct=confidence(s->count,out->measured_hz,grid_end(s)-start_hz);
    for (size_t j=0;j<out->channel_count;++j) {
        sgsa_channel_t *ch=&out->channels[j];
        ch->confidence_pct=confidence(s->count,ch->measured_hz,
                                     ch->kind==SGSA_WIFI ? 20000000u : 2000000u);
    }
    s->cursor = (uint8_t)((s->cursor + 1u) % AURA_OBSERVATIONS);
    return true;
}

bool aura_hints_update(aura_hints_t *s,uint32_t lo,size_t bins,const int16_t *v,
                       const int16_t *ref,sgsa_metrics_t *out)
{ return aura_hints_adjusted(s,lo,bins,v,ref,out,0); }
