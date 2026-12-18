// SPDX-License-Identifier: AGPL-3.0-only
#ifndef SIMPLEGO_SPECTRUM_H
#define SIMPLEGO_SPECTRUM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** SimpleGo Aura (simplego.aura). Step 1 is an offline analysis service.
 * Confine one instance to a single host worker. Callbacks run synchronously
 * on it, must not re-enter and must not draw or block the UI. No ISR entry.
 * Pass event values by copy. Copy borrowed arrays on the worker before
 * posting owned data to the UI. No radio, disk or network API is used. */
#define SGSA_NAME "SimpleGo Aura"
#define SGSA_APP_ID "simplego.aura"
#if defined(ESP_PLATFORM) && !defined(AURA_MAGNITUDE_ONLY) && defined(CONFIG_IDF_TARGET_ESP32P4)
#error "Use the magnitude application component"
#endif
#ifdef AURA_MAGNITUDE_ONLY
#define SGSA_MAX_BINS 535u
#else
#define SGSA_MAX_BINS 3200u
#endif
#define SGSA_MAX_CHANNELS 17u
#define SGSA_HISTORY_ROWS 128u
#define SGSA_BIN_HZ 156250u
#define SGSA_TILE_HZ 20000000u
#define SGSA_TILE_BINS 128u
#define SGSA_MISSING INT16_MIN
#define SGSA_OCCUPANCY_UNKNOWN UINT16_MAX
#define SGSA_AUR1_BYTES 292u
#define SGSA_AUR1_DENSE_TILES 5u
#define SGSA_AUR1_SPARSE_TILES 3u
#define SGSA_BAND_TILES 6u
#define SGSA_BAND_LO 2400000000u
#define SGSA_BAND_HI 2483500000u
#define SGSA_BAND_ORIGIN 2399968750u
#define SGSA_BAND_BINS 535u
#define SGSA_LIMITED_BINS 521u
#define SGSA_LIMITED_HI 2481375000u
#define SGSA_AUR1_LO 2402000000u
#define SGSA_AUR1_HI 2472000000u
#define SGSA_AUR1_STRIDE 160u
#define SGSA_AUR1_BINS (2u * SGSA_AUR1_STRIDE + SGSA_TILE_BINS)
#define SGSA_HINT_BROAD 1u
#define SGSA_HINT_CARRIER 2u
#define SGSA_HINT_BUSY 4u
#define SGSA_WIFI 1u
#define SGSA_BLE 2u
#define SGSA_DEFAULT_LO 2400000000u
#define SGSA_DEFAULT_HI 2500000000u
#define SGSA_MAX_GAP_US 2000000u

typedef struct sgsa sgsa_t;
typedef struct {
    uint8_t averaging;    /**< EMA divisor in linear power, 1..64. */
    int8_t sensitivity;   /**< -6..+6 dB. Positive lowers energy thresholds. */
} sgsa_controls_t;
int sgsa_set_controls(sgsa_t *, sgsa_controls_t);
/** Validated metadata view for an incoming transport block. */
typedef struct {
    uint32_t sequence, generation, center_hz;
    uint64_t timestamp_us;
    uint16_t samples;
    uint8_t gain;
} sgsa_block_info_t;
typedef enum { SGSA_OFF, SGSA_STARTING, SGSA_RUNNING, SGSA_BLOCKED_MEMORY, SGSA_ERROR } sgsa_state_t;
typedef enum {
    SGSA_OK = 0, SGSA_INVALID = -1, SGSA_NOT_READY = -2, SGSA_NO_MEMORY = -3,
    SGSA_NO_CONSENT = -4, SGSA_BAD_BLOCK = -5, SGSA_ORDER = -6, SGSA_DSP = -7,
    SGSA_STORAGE = -8, SGSA_SOURCE = -9, SGSA_RESTORE = -10, SGSA_BUSY = -11
} sgsa_result_t;

/** Absolute frequencies in Hz, inclusive lower edge and exclusive upper edge.
 * Range uses the 20 MHz grid from 2200 through 2700 MHz. This describes input
 * coordinates only. No RF coverage is asserted. Generation must be fresh. */
typedef struct {
    uint32_t start_hz, end_hz, generation;
    uint16_t samples;     /**< 1, 2, 3 or 4 consecutive 1024-sample windows. */
    uint8_t gain;         /**< Fixed profile code for all blocks in the run. */
} sgsa_config_t;

enum { SGSA_UNAVAILABLE, SGSA_PARTIAL, SGSA_FULL };
/* Display bounds clip the first and last cells. The FFT grid remains anchored
 * to the receiver. Measurement availability is indicated by SGSA_MISSING. */
static inline bool sgsa_bin_edges(uint32_t start, uint32_t end, size_t i,
                                  uint32_t *lo, uint32_t *hi)
{
    if (!lo || !hi || i>=SGSA_MAX_BINS || start>=end) return false;
    uint32_t origin=start==SGSA_BAND_LO && end==SGSA_BAND_HI ? SGSA_BAND_ORIGIN : start;
    uint64_t edge=origin+(uint64_t)i*SGSA_BIN_HZ;
    if (edge>=end) return false;
    *lo=edge<start ? start : (uint32_t)edge;
    *hi=edge+SGSA_BIN_HZ>end ? end : (uint32_t)(edge+SGSA_BIN_HZ);
    return true;
}

typedef struct {
    uint32_t center_hz, measured_hz;
    int16_t floor_db10;
    uint16_t occupancy_permille;
    uint8_t kind, channel;
    bool busy;
    uint8_t measured_bins; /**< Number of measured columns intersecting this marker. */
    uint8_t coverage; /**< SGSA_UNAVAILABLE, SGSA_PARTIAL or SGSA_FULL. */
    uint8_t confidence_pct; /**< Coverage times evidence maturity, not a probability. */
    bool carrier; /**< Persistent peak with its bin center inside this marker. */
} sgsa_channel_t;

/** Hint bits describe energy patterns only. No source or intent is inferred. */
typedef struct {
    sgsa_channel_t channels[SGSA_MAX_CHANNELS];
    size_t channel_count;
    uint32_t hints, carrier_hz;
    uint8_t confidence_pct, observations;
    uint32_t measured_hz;
    uint8_t coverage;
    int16_t floor_db10;
    uint16_t occupancy_permille;
} sgsa_metrics_t;

typedef struct {
    uint64_t frame_id, timestamp_us;
    uint32_t generation, start_hz, end_hz;
    size_t bins;
    sgsa_metrics_t metrics;
    const int16_t *db10; /**< Current spectral power, tenths of dBFS per bin. */
} sgsa_row_t;

typedef struct {
    sgsa_row_t row;
    const int16_t *average_db10, *peak_db10;
    const int16_t *baseline_db10, *delta_db10; /**< Both NULL without a reference. */
    uint64_t baseline_us;
} sgsa_frame_t;

/** A small, pointer-free notification. The next frame is never blocked when
 * the host queue is full. Use generation and frame ID to discard stale work. */
typedef struct {
    uint64_t frame_id, timestamp_us;
    uint32_t generation, hints;
    uint16_t bins;
} sgsa_event_t;

typedef struct {
    void *user;
    bool (*consume_consent)(void *, uint32_t generation); /**< One fresh host decision. */
    void *(*alloc)(void *, size_t bytes, size_t alignment, bool internal);
    void (*release)(void *, void *ptr, size_t bytes, bool internal);
    void (*on_state)(void *, sgsa_state_t, int result);
    bool (*post)(void *, const sgsa_event_t *event); /**< Copy before returning. */
    /** Called once for an accepted run at normal stop or first terminal fault.
     * The owner must end its source and check restoration. False latches an
     * error. This callback alone can never certify a physical reconnection. */
    bool (*finish)(void *, uint32_t generation, int reason);
    /** Optional sealed app storage. Return 0 only for authenticated success.
     * On load, *bytes is capacity on entry and exact length on success. */
    int (*load)(void *, const char *key, void *data, size_t *bytes);
    int (*store)(void *, const char *key, const void *data, size_t bytes);
    int (*erase)(void *, const char *key);
} sgsa_host_t;

typedef struct {
    sgsa_state_t state;
    int last_error;
    uint64_t blocks, frames, rejected, events_dropped, discontinuities;
    size_t history_rows, internal_grant, psram_grant;
    bool finish_called, finish_ok;
} sgsa_stats_t;

typedef struct {
    const char *id, *name;
    size_t internal_bytes, psram_bytes, alignment;
    bool requires_radio;
} sgsa_descriptor_t;
extern const sgsa_descriptor_t sgsa_descriptor;
extern const size_t sgsa_aur1_workspace_bytes;
extern const size_t sgsa_band_workspace_bytes;

typedef enum {
    SGSA_MARK,      /**< Mark current linear-power average in RAM. */
    SGSA_SAVE,      /**< Explicitly save the marked reference, never raw samples. */
    SGSA_LOAD,      /**< Authenticate a compatible sealed reference after a frame. */
    SGSA_CLEAR,     /**< Forget the in-memory reference only. */
    SGSA_DELETE     /**< Delete the sealed reference for this grid and forget it. */
} sgsa_snapshot_op_t;

#ifndef AURA_MAGNITUDE_ONLY
/** Initialize *out to NULL first. A rejected start acquires no input source. */
int sgsa_start(sgsa_t **out, const sgsa_host_t *host, const sgsa_config_t *config);
/** Magnitude-only profile. Fixed AUR1 grid, 4096 samples, gain field unused (zero).
 * The transport must authenticate generation separately from the wire CRC. */
int sgsa_start_aur1(sgsa_t **out, const sgsa_host_t *host, const sgsa_config_t *config);
/** Require all five centers on channels 1, 3, 6, 9 and 11. */
int sgsa_start_aur1_overlap(sgsa_t **out, const sgsa_host_t *host, const sgsa_config_t *config);
#endif
int sgsa_start_aur1_band(sgsa_t **out, const sgsa_host_t *host, const sgsa_config_t *config,
                         bool restricted);
int sgsa_feed_aur1(sgsa_t *, uint32_t generation, const uint8_t *frame, size_t bytes);
bool sgsa_inspect_aur1(const uint8_t *data, size_t bytes, sgsa_block_info_t *out);
/** End the source, erase working memory, release the grant and null *instance.
 * A failed finish remains an error. Repeated stop on NULL is harmless. */
int sgsa_stop(sgsa_t **instance);
#ifndef AURA_MAGNITUDE_ONLY
/** Range changes at sweep boundaries discard history, peaks and RAM baseline.
 * Sequence numbering continues. Endpoints must lie on the input grid. */
int sgsa_set_range(sgsa_t *, uint32_t start_hz, uint32_t end_hz);
/** Process one complete validated input block. The caller owns and clears
 * its input. Bad data terminates the current run. Call stop even on error. */
int sgsa_feed(sgsa_t *, const uint8_t *block, size_t bytes);
/** Validate a transport block and copy its metadata without exposing internals. */
bool sgsa_inspect_block(const uint8_t *block, size_t bytes, sgsa_block_info_t *out);
#endif
/** Tell the worker about timeout, cancellation by the source or link failure. */
int sgsa_source_error(sgsa_t *);
/** Borrow views until the next mutation or stop. Age 0 is the latest row. */
int sgsa_frame(const sgsa_t *, sgsa_frame_t *out);
int sgsa_history(const sgsa_t *, size_t age, sgsa_row_t *out);
/** Reset peak hold to the current sweep. */
int sgsa_reset_peak(sgsa_t *);
int sgsa_snapshot(sgsa_t *, sgsa_snapshot_op_t operation);
/** Copy aggregate service statistics. Read before stop frees the instance. */
int sgsa_stats(const sgsa_t *, sgsa_stats_t *out);

#ifdef __cplusplus
}
#endif
#endif
