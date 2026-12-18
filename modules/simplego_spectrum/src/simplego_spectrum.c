// SPDX-License-Identifier: AGPL-3.0-only
/* SimpleGo Aura (simplego.aura). The host serializes this service on a worker. */
#include "simplego_spectrum.h"
#include "aura_block.h"
#ifndef AURA_MAGNITUDE_ONLY
#include "aura_fft.h"
#endif
#include "aura_hints.h"
#include "aur1_grid.h"
#include <math.h>
#include <string.h>

typedef struct {
    uint64_t id, timestamp;
    sgsa_metrics_t metrics;
} history_t;

struct sgsa {
#ifndef AURA_MAGNITUDE_ONLY
    aura_fft_t fft;
#endif
    sgsa_controls_t controls;
    aura_hints_t hints;
    sgsa_host_t host;
    sgsa_config_t cfg;
    sgsa_stats_t stats;
    size_t bins, filled, head;
    uint64_t next, last_us, first_us, baseline_us;
    bool busy, smooth, aur1, synthetic, dense, band, restricted;
    float sweep[SGSA_MAX_BINS], mean[SGSA_MAX_BINS];
    int16_t average[SGSA_MAX_BINS], peak[SGSA_MAX_BINS];
    int16_t baseline[SGSA_MAX_BINS], delta[SGSA_MAX_BINS];
    uint8_t sealed_io[8u + 2u * SGSA_MAX_BINS];
    history_t rows[SGSA_HISTORY_ROWS];
    int16_t waterfall[];
};

#define WORKSPACE(width) (sizeof(sgsa_t) + SGSA_HISTORY_ROWS * (width) * sizeof(int16_t))
_Static_assert(WORKSPACE(SGSA_MAX_BINS) <= 1500000u, "Aura external RAM budget");
_Static_assert(SGSA_AUR1_BINS * SGSA_BIN_HZ == SGSA_AUR1_HI - SGSA_AUR1_LO, "AUR1 span");
const size_t sgsa_aur1_workspace_bytes = WORKSPACE(SGSA_AUR1_BINS);
const size_t sgsa_band_workspace_bytes = WORKSPACE(SGSA_BAND_BINS);
_Static_assert(_Alignof(sgsa_t) <= 16u, "Aura allocation alignment");
#ifndef AURA_MAGNITUDE_ONLY
_Static_assert(SGSA_MAX_BINS == 25u * SGSA_TILE_BINS, "Grid capacity");
#endif
_Static_assert(SGSA_BIN_HZ * SGSA_TILE_BINS == SGSA_TILE_HZ, "Grid alignment");

const sgsa_descriptor_t sgsa_descriptor = {
    .name = SGSA_NAME, .id = SGSA_APP_ID, .alignment = 16,
    .internal_bytes = 0, .psram_bytes = WORKSPACE(SGSA_MAX_BINS), .requires_radio = false
};

#ifndef AURA_MAGNITUDE_ONLY
bool sgsa_inspect_block(const uint8_t *data, size_t bytes, sgsa_block_info_t *out)
{
    if (!out) return false;
    *out = (sgsa_block_info_t){0};
    aura_block_t b;
    if (!aura_block_parse(data, bytes, &b)) return false;
    *out = (sgsa_block_info_t){b.sequence, b.generation, b.center_hz,
                               b.timestamp_us, b.samples, b.gain};
    return true;
}

#endif
static void clear(void *ptr, size_t n)
{
    volatile uint8_t *b = ptr;
    while (n--) *b++ = 0;
}

static bool grid(uint32_t lo, uint32_t hi)
{
    return lo >= UINT32_C(2200000000) && hi <= UINT32_C(2700000000) &&
           lo < hi && !(lo % SGSA_TILE_HZ) && !(hi % SGSA_TILE_HZ);
}

static bool gap(const sgsa_t *s, size_t bin)
{
    if (s->band) return s->restricted && bin>=SGSA_LIMITED_BINS;
    if (s->aur1) return !s->dense && bin % SGSA_AUR1_STRIDE >= SGSA_TILE_BINS;
    size_t j = bin % SGSA_TILE_BINS;
    return j == 63 || j == 64;
}

static void reset_smoothing(sgsa_t *s)
{
    s->smooth = false;
    aura_hints_reset(&s->hints);
}

static void clear_reference(sgsa_t *s)
{
    s->baseline_us = 0;
    clear(s->baseline, sizeof s->baseline);
    clear(s->delta, sizeof s->delta);
    aura_hints_reset(&s->hints);
}

#ifndef AURA_MAGNITUDE_ONLY
static void reset_grid(sgsa_t *s, uint32_t lo, uint32_t hi)
{
    s->cfg.start_hz = lo;
    s->cfg.end_hz = hi;
    s->bins = (hi - lo) / SGSA_BIN_HZ;
    s->head = s->filled = s->stats.history_rows = 0;
    s->first_us = 0;
    s->smooth = false;
    clear_reference(s);
    clear(s->rows, sizeof s->rows);
    clear(s->waterfall, s->stats.psram_grant - sizeof *s);
    clear(s->sweep, sizeof s->sweep);
    clear(s->mean, sizeof s->mean);
    clear(s->average, sizeof s->average);
    clear(s->peak, sizeof s->peak);
}

#endif
static int start(sgsa_t **out, const sgsa_host_t *h, const sgsa_config_t *c,
                 bool aur1, bool dense, bool band, bool restricted)
{
    if (!out || *out || !h || !c || !h->consume_consent || !h->alloc || !h->release ||
        !h->on_state || !h->post || !h->finish ||
        (aur1 ? (c->start_hz != (band ? SGSA_BAND_LO : SGSA_AUR1_LO) ||
                 c->end_hz != (band ? SGSA_BAND_HI : SGSA_AUR1_HI) ||
                 c->samples != 4096 || c->gain) : !grid(c->start_hz, c->end_hz)) ||
        !c->generation || !c->samples || c->samples > 4096 || c->samples % 1024)
        return SGSA_INVALID;
    if (!h->consume_consent(h->user, c->generation)) return SGSA_NO_CONSENT;
    h->on_state(h->user, SGSA_STARTING, SGSA_OK);
    size_t bytes = band ? sgsa_band_workspace_bytes :
                   aur1 ? sgsa_aur1_workspace_bytes : sgsa_descriptor.psram_bytes;
    void *p = h->alloc(h->user, bytes, 16, false);
    if (!p || (uintptr_t)p % 16) {
        if (p) h->release(h->user, p, bytes, false);
        h->on_state(h->user, SGSA_BLOCKED_MEMORY, SGSA_NO_MEMORY);
        return SGSA_NO_MEMORY;
    }
    sgsa_t *s = p;
    memset(s, 0, bytes);
    s->host = *h;
    s->cfg = *c;
    s->controls.averaging=4;
    s->busy = true;
    s->bins = band ? SGSA_BAND_BINS : (c->end_hz - c->start_hz) / SGSA_BIN_HZ;
    s->band = band;
    s->restricted = restricted;
    s->stats.psram_grant = bytes;
    s->aur1 = aur1;
    s->dense = dense;
#ifndef AURA_MAGNITUDE_ONLY
    if (!aur1 && !aura_fft_init(&s->fft)) {
        clear(s, bytes);
        h->release(h->user, p, bytes, false);
        h->on_state(h->user, SGSA_ERROR, SGSA_DSP);
        return SGSA_DSP;
    }
#endif
    s->stats.state = SGSA_RUNNING;
    *out = s;
    h->on_state(h->user, SGSA_RUNNING, SGSA_OK);
    s->busy = false;
    return SGSA_OK;
}

#ifndef AURA_MAGNITUDE_ONLY
int sgsa_start(sgsa_t **out, const sgsa_host_t *h, const sgsa_config_t *c)
{ return start(out,h,c,false,false,false,false); }

int sgsa_start_aur1(sgsa_t **out, const sgsa_host_t *h, const sgsa_config_t *c)
{ return start(out,h,c,true,false,false,false); }

int sgsa_start_aur1_overlap(sgsa_t **out, const sgsa_host_t *h, const sgsa_config_t *c)
{ return start(out,h,c,true,true,false,false); }

#endif
int sgsa_start_aur1_band(sgsa_t **out,const sgsa_host_t *h,const sgsa_config_t *c,bool restricted)
{ return start(out,h,c,true,true,true,restricted); }

static int ready(const sgsa_t *s)
{
    if (!s) return SGSA_INVALID;
    if (s->busy) return SGSA_BUSY;
    return s->stats.state == SGSA_RUNNING ? SGSA_OK : SGSA_NOT_READY;
}

/* Source owner is notified exactly once. Failure does not become an OFF
 * acknowledgement, even if the caller subsequently frees the workspace. */
static int finish(sgsa_t *s, int reason)
{
    s->stats.finish_called = true;
    s->stats.finish_ok = s->host.finish(s->host.user, s->cfg.generation, reason);
    s->stats.last_error = s->stats.finish_ok ? reason : SGSA_RESTORE;
    if (s->stats.last_error) {
        s->stats.state = SGSA_ERROR;
        s->host.on_state(s->host.user, SGSA_ERROR, s->stats.last_error);
    }
    return s->stats.last_error;
}

static int fail(sgsa_t *s, int reason)
{
    s->busy = true;
    ++s->stats.rejected;
    clear(s->sweep, sizeof s->sweep);
    s->filled = 0;
    int rc = finish(s, reason);
    s->busy = false;
    return rc;
}

int sgsa_source_error(sgsa_t *s)
{
    int rc = ready(s);
    return rc ? rc : fail(s, SGSA_SOURCE);
}

int sgsa_stop(sgsa_t **owner)
{
    if (!owner) return SGSA_INVALID;
    sgsa_t *s = *owner;
    if (!s) return SGSA_OK;
    if (s->busy) return SGSA_BUSY;
    s->busy = true;
    if (!s->stats.finish_called) (void)finish(s, SGSA_OK);
    sgsa_host_t h = s->host;
    int outcome = s->stats.last_error;
    bool confirmed = s->stats.finish_ok;
#ifndef AURA_MAGNITUDE_ONLY
    if (!s->aur1) aura_fft_close(&s->fft);
#endif
    size_t bytes = s->stats.psram_grant;
    clear(s, bytes);
    *owner = NULL;
    h.release(h.user, s, bytes, false);
    if (confirmed) h.on_state(h.user, SGSA_OFF, outcome);
    return confirmed ? SGSA_OK : SGSA_RESTORE;
}

#ifndef AURA_MAGNITUDE_ONLY
int sgsa_set_range(sgsa_t *s, uint32_t lo, uint32_t hi)
{
    int rc = ready(s);
    if (rc) return rc;
    if (s->aur1 || !grid(lo, hi)) return SGSA_INVALID;
    if (s->filled) return SGSA_BUSY;
    if (lo != s->cfg.start_hz || hi != s->cfg.end_hz) reset_grid(s, lo, hi);
    return SGSA_OK;
}

#endif
static history_t *latest(sgsa_t *s)
{
    return &s->rows[(s->head + SGSA_HISTORY_ROWS - 1u) % SGSA_HISTORY_ROWS];
}

static void compare(sgsa_t *s)
{
    for (size_t j = 0; j < s->bins; ++j)
        s->delta[j] = gap(s,j) ? SGSA_MISSING : (int16_t)(s->average[j] - s->baseline[j]);
}

static int16_t level(float power)
{
    if (power <= 1.0e-14f) return -1400;
    float value = 100.0f * log10f(power);
    if (value >= 60.0f) return 60;
    return (int16_t)lroundf(value);
}

static bool publish(sgsa_t *s)
{
    history_t *row = &s->rows[s->head];
    int16_t *db = s->waterfall + s->head * s->bins;
    for (size_t j = 0; j < s->bins; ++j) {
        if (gap(s,j)) {
            s->peak[j] = s->average[j] = db[j] = SGSA_MISSING;
            continue;
        }
        float x = s->sweep[j];
        if (!isfinite(x) || x < 0 || x > 4.0f) return false;
        float alpha=1.0f/s->controls.averaging;
        s->mean[j] = s->smooth ? (1.0f-alpha)*s->mean[j]+alpha*x : x;
        db[j] = level(x);
        s->average[j] = s->smooth ? level(s->mean[j]) : db[j];
        if (!s->stats.history_rows || db[j] > s->peak[j]) s->peak[j] = db[j];
    }
    if (s->baseline_us) compare(s);
    if (!aura_hints_adjusted(&s->hints, s->cfg.start_hz, s->bins, db,
                           s->baseline_us ? s->baseline : NULL, &row->metrics, s->controls.sensitivity)) return false;
    s->smooth = true;
    row->id = ++s->stats.frames;
    row->timestamp = s->last_us;
    s->head = (s->head + 1u) % SGSA_HISTORY_ROWS;
    if (s->stats.history_rows < SGSA_HISTORY_ROWS) ++s->stats.history_rows;
    sgsa_event_t event = {.frame_id = row->id, .timestamp_us = row->timestamp,
        .generation = s->cfg.generation, .hints = row->metrics.hints, .bins = (uint16_t)s->bins};
    if (!s->host.post(s->host.user, &event)) ++s->stats.events_dropped;
    return true;
}

#ifndef AURA_MAGNITUDE_ONLY
int sgsa_feed(sgsa_t *s, const uint8_t *data, size_t bytes)
{
    int rc = ready(s);
    if (rc) return rc;
    if (s->aur1) return fail(s, SGSA_BAD_BLOCK);
    aura_block_t b;
    if (!aura_block_parse(data, bytes, &b)) return fail(s, SGSA_BAD_BLOCK);
    if (b.generation != s->cfg.generation || b.sequence != s->next ||
        b.samples != s->cfg.samples || b.gain != s->cfg.gain ||
        b.center_hz != s->cfg.start_hz + (uint32_t)s->filled * SGSA_BIN_HZ + SGSA_TILE_HZ / 2u ||
        b.timestamp_us <= s->last_us) return fail(s, SGSA_ORDER);
    if (!s->filled) {
        if (s->last_us && b.timestamp_us - s->last_us > SGSA_MAX_GAP_US) {
            reset_smoothing(s);
            ++s->stats.discontinuities;
        }
        s->first_us = b.timestamp_us;
    } else if (b.timestamp_us - s->first_us > SGSA_MAX_GAP_US) return fail(s, SGSA_ORDER);
    s->busy = true;
    if (!aura_fft_tile(&s->fft, b.iq, b.samples, s->sweep + s->filled)) return fail(s, SGSA_DSP);
    ++s->stats.blocks;
    ++s->next;
    s->last_us = b.timestamp_us;
    s->filled += SGSA_TILE_BINS;
    if (s->filled == s->bins) {
        s->filled = 0;
        if (!publish(s)) return fail(s, SGSA_DSP);
    }
    s->busy = false;
    return SGSA_OK;
}

#endif
/* The radio already integrated four Hann FFTs. Align by frequency, never
 * packet position. In AUR1 mode filled is the selected plan's presence mask. */
int sgsa_feed_aur1(sgsa_t *s, uint32_t generation, const uint8_t *p, size_t bytes)
{
    int rc = ready(s);
    if (rc) return rc;
    sgsa_block_info_t b;
    if (!s->aur1 || !sgsa_inspect_aur1(p,bytes,&b)) return fail(s,SGSA_BAD_BLOCK);
    bool synthetic = !(p[24] | p[25] | p[26] | p[27]);
    unsigned count = s->band ? SGSA_BAND_TILES :
                     s->dense ? SGSA_AUR1_DENSE_TILES : SGSA_AUR1_SPARSE_TILES;
    unsigned index = s->band ? band_index(b.center_hz,s->restricted) : aur1_index(b.center_hz,s->dense);
    if (index >= count) return fail(s,SGSA_BAD_BLOCK);
    const aur1_tile_t *tile = s->band ? band_owner(index,s->restricted) :
                              (s->dense ? aur1_dense : aur1_sparse) + index;
    size_t bit = 1u << index;
    if (generation != s->cfg.generation || b.sequence != s->next ||
        (s->filled & bit) || (s->next && synthetic != s->synthetic) ||
        b.timestamp_us <= s->last_us) return fail(s,SGSA_ORDER);
    if (!s->filled) {
        if (s->last_us && b.timestamp_us - s->last_us > SGSA_MAX_GAP_US) {
            reset_smoothing(s);
            ++s->stats.discontinuities;
        }
        s->first_us = b.timestamp_us;
    } else if (b.timestamp_us - s->first_us > SGSA_MAX_GAP_US) return fail(s,SGSA_ORDER);
    s->busy = true;
    s->synthetic = synthetic;
    for (size_t bin=tile->first; bin<tile->end; ++bin) {
        size_t j = (size_t)((int)bin - tile->offset);
        if (j>=SGSA_TILE_BINS || bin>=s->bins) return fail(s,SGSA_BAD_BLOCK);
        unsigned rms = p[32+2*j] | ((unsigned)p[33+2*j] << 8);
        float normalized = rms * (1.0f / (64.0f * 512.0f));
        s->sweep[bin] = normalized * normalized;
    }
    ++s->stats.blocks;
    ++s->next;
    s->last_us = b.timestamp_us;
    s->filled |= bit;
    if (s->filled == (1u << count)-1u) {
        s->filled = 0;
        if (!publish(s)) return fail(s,SGSA_DSP);
    }
    s->busy = false;
    return SGSA_OK;
}

int sgsa_stats(const sgsa_t *s, sgsa_stats_t *out)
{
    if (!s || !out) return SGSA_INVALID;
    if (s->busy) return SGSA_BUSY;
    *out = s->stats;
    return SGSA_OK;
}

int sgsa_history(const sgsa_t *s, size_t age, sgsa_row_t *out)
{
    if (!out) return SGSA_INVALID;
    *out = (sgsa_row_t){0};
    int rc = ready(s);
    if (rc) return rc;
    if (age >= s->stats.history_rows) return SGSA_NOT_READY;
    const history_t *row = &s->rows[(s->head + SGSA_HISTORY_ROWS - 1u - age) % SGSA_HISTORY_ROWS];
    *out = (sgsa_row_t){.frame_id = row->id, .timestamp_us = row->timestamp, .bins = s->bins,
        .generation = s->cfg.generation, .start_hz = s->cfg.start_hz, .end_hz = s->cfg.end_hz,
        .metrics = row->metrics, .db10 = s->waterfall + (row - s->rows) * s->bins};
    return SGSA_OK;
}

int sgsa_frame(const sgsa_t *s, sgsa_frame_t *out)
{
    if (!out) return SGSA_INVALID;
    *out = (sgsa_frame_t){0};
    int rc = sgsa_history(s, 0, &out->row);
    if (rc) return rc;
    out->average_db10 = s->average;
    out->peak_db10 = s->peak;
    if (s->baseline_us) {
        out->baseline_db10 = s->baseline;
        out->baseline_us = s->baseline_us;
        out->delta_db10 = s->delta;
    }
    return SGSA_OK;
}

int sgsa_set_controls(sgsa_t *s,sgsa_controls_t c)
{
    int rc=ready(s);
    if (rc) return rc;
    if (!c.averaging || c.averaging>64 || c.sensitivity < -6 || c.sensitivity>6)
        return SGSA_INVALID;
    if (s->filled) return SGSA_BUSY;
    if (s->controls.sensitivity!=c.sensitivity) aura_hints_reset(&s->hints);
    s->controls=c;
    return SGSA_OK;
}

int sgsa_reset_peak(sgsa_t *s)
{
    int rc = ready(s);
    if (rc) return rc;
    if (!s->stats.history_rows) return SGSA_NOT_READY;
    memcpy(s->peak, s->waterfall + (latest(s) - s->rows) * s->bins, s->bins * sizeof(int16_t));
    return SGSA_OK;
}


/* The host authenticates the profile key as associated metadata. The
 * sealed payload contains only the time and the spectral magnitudes. */
static void reference_key(const sgsa_t *s, char key[11])
{
    const char hex[] = "0123456789abcdef";
    uint8_t fields[4] = {(uint8_t)((s->cfg.start_hz - 2200000000u) / SGSA_TILE_HZ),
        (uint8_t)(s->bins / SGSA_TILE_BINS), s->cfg.gain, (uint8_t)(s->cfg.samples / 1024)};
    key[0] = 'a';
    key[1] = s->aur1 ? (s->synthetic ? 's' : 'm') : '1';
    if (s->dense) key[1] = s->synthetic ? 'd' : 't';
    if (s->band) key[1] = s->restricted ? (s->synthetic ? 'r' : 'R') :
                                          (s->synthetic ? 'b' : 'B');
    for (size_t j = 0; j < 4; ++j) {
        key[2 + 2*j] = hex[fields[j] >> 4];
        key[3 + 2*j] = hex[fields[j] & 15u];
    }
    key[10] = '\0';
}

static int store_reference(sgsa_t *s, const char *key, size_t n)
{
    if (!s->baseline_us) return SGSA_NOT_READY;
    if (!s->host.store) return SGSA_STORAGE;
    for (size_t j = 0; j < 8; ++j) s->sealed_io[j] = (uint8_t)(s->baseline_us >> (8u*j));
    for (size_t j = 0; j < s->bins; ++j) {
        uint16_t v = (uint16_t)s->baseline[j];
        s->sealed_io[8 + 2*j] = (uint8_t)v;
        s->sealed_io[9 + 2*j] = (uint8_t)(v >> 8);
    }
    return s->host.store(s->host.user, key, s->sealed_io, n) ? SGSA_STORAGE : SGSA_OK;
}

static int load_reference(sgsa_t *s, const char *key, size_t n)
{
    size_t read = n;
    clear_reference(s);
    if (!s->host.load || s->host.load(s->host.user, key, s->sealed_io, &read) || read != n)
        return SGSA_STORAGE;
    uint64_t stamp = 0;
    for (size_t j = 0; j < 8; ++j) stamp |= (uint64_t)s->sealed_io[j] << (8u*j);
    if (!stamp || stamp > latest(s)->timestamp) return SGSA_STORAGE;
    for (size_t j = 0; j < s->bins; ++j) {
        int32_t raw = s->sealed_io[8 + 2*j] + 256 * (int32_t)s->sealed_io[9 + 2*j];
        if (raw > INT16_MAX) raw -= 65536;
        if (gap(s,j) ? raw != SGSA_MISSING : (raw < -1400 || raw > 60)) {
            clear_reference(s);
            return SGSA_STORAGE;
        }
        s->baseline[j] = (int16_t)raw;
    }
    s->baseline_us = stamp;
    compare(s);
    return SGSA_OK;
}

int sgsa_snapshot(sgsa_t *s, sgsa_snapshot_op_t op)
{
    int rc = ready(s);
    if (rc) return rc;
    if (s->filled) return SGSA_BUSY;
    if ((op == SGSA_MARK || op == SGSA_LOAD || (s->aur1 && op == SGSA_DELETE)) &&
        !s->stats.history_rows) return SGSA_NOT_READY;
    char key[11];
    reference_key(s, key);
    const size_t n = 8u + s->bins * 2u;
    s->busy = true;
    switch (op) {
    case SGSA_MARK:
        clear_reference(s);
        memcpy(s->baseline, s->average, s->bins * sizeof(int16_t));
        s->baseline_us = latest(s)->timestamp;
        compare(s);
        break;
    case SGSA_SAVE:
        rc = store_reference(s, key, n);
        break;
    case SGSA_LOAD:
        rc = load_reference(s, key, n);
        break;
    case SGSA_CLEAR:
        clear_reference(s);
        break;
    case SGSA_DELETE:
        clear_reference(s);
        if (!s->host.erase || s->host.erase(s->host.user, key)) rc = SGSA_STORAGE;
        break;
    default:
        rc = SGSA_INVALID;
    }
    clear(s->sealed_io, sizeof s->sealed_io);
    s->busy = false;
    return rc;
}
