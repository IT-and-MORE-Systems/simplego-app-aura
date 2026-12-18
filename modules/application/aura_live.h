// SPDX-License-Identifier: AGPL-3.0-only
#ifndef SIMPLEGO_AURA_LIVE_H
#define SIMPLEGO_AURA_LIVE_H
#include "simplego_spectrum.h"
#ifdef AURA_MAGNITUDE_ONLY
#include "aura_sealed.h"
#ifdef AURA_SECURE
#include "aura_hosted_transport.h"
typedef struct {
    aus_client_t client;
    aus_keys_t keys;
    aus_ticket_t ticket;
    aura_hosted_transport_t *hosted;
    bool attached;
    // Authenticated Phone status for this generation only. Never infer from timeout.
    bool (*blocked_memory)(void *,uint32_t);
} aura_secure_stream_t;
#endif
#endif
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define AURA_LIVE_INPUT_SLOTS 2u
#ifndef AURA_MAGNITUDE_ONLY
#define AURA_LIVE_RAW_SLOTS AURA_LIVE_INPUT_SLOTS
#endif
#define AURA_LIVE_UI_SLOTS 3u

typedef struct aura_live aura_live_t;
typedef struct aura_live_config aura_live_config_t;
typedef struct {
    uint32_t generation;
    uint64_t frame_id;
    uint8_t slot;
} aura_live_token_t;

/* Immutable loan from the application pool. Arrays are inline. Return the
 * exact token once the last reader is done, including during cancellation. */
typedef struct {
    aura_live_token_t token;
    uint64_t timestamp_us, baseline_us;
    uint32_t start_hz, end_hz, hints, carrier_hz;
    uint32_t measured_hz;
    uint8_t coverage,confidence_pct,observations;
    sgsa_controls_t controls;
    int16_t floor_db10;
    uint16_t bins, occupancy_permille;
    uint8_t channel_count;
    bool has_baseline, comparison_valid, synthetic;
    sgsa_channel_t channels[SGSA_MAX_CHANNELS];
    int16_t db10[SGSA_MAX_BINS];
    int16_t average_db10[SGSA_MAX_BINS];
    int16_t peak_hold_db10[SGSA_MAX_BINS];
    int16_t baseline_db10[SGSA_MAX_BINS];
    int16_t delta_db10[SGSA_MAX_BINS];
} aura_live_frame_t;

typedef struct {
    void *user;
    sgsa_host_t analysis; /* platform callbacks; user is always platform user */
#ifndef AURA_MAGNITUDE_ONLY
    /* Bounded transport receive. Writes one complete AURA analysis block. The
     * worker calls it with a finite deadline; it must return promptly. */
    bool (*receive_block)(void *, uint16_t samples, uint32_t generation,
                          uint8_t *dst, size_t capacity, size_t *written,
                          uint32_t deadline_ms);
#endif
    /* Must revalidate current generation/policy and receive-only/exclusive
     * session state at every acquisition and processing boundary. */
    bool (*authorized)(void *, uint32_t generation);
    bool (*cancelled)(void *, uint32_t generation);
    uint64_t (*clock_us)(void *); /* local monotonic clock for DSP cost */
    void (*inhibit)(void *); /* latch service inhibition on failed restoration */
    /* Required for managed starts. begin must claim/pause through the
     * Phone owner and open the C6 session. end always attempts CLOSE, route
     * drain and ar_session_end; true means independent restoration confirmed. */
    bool (*session_begin)(void *, const aura_live_config_t *);
    bool (*session_end)(void *, uint32_t generation, bool analysis_completed);
#ifdef AURA_MAGNITUDE_ONLY
    // Compare each live service against its pre-scan profile after session_end.
    bool (*wifi_restored)(void *,uint32_t);
    bool (*ble_restored)(void *,uint32_t);
    // Best-effort notification after publishing an immutable UI frame.
    bool (*frame_ready)(void *,uint32_t generation,uint64_t frame_id);
    aura_vault_t vault;
#ifdef AURA_SECURE
    aura_secure_stream_t *stream;
#endif
#endif
} aura_live_host_t;

struct aura_live_config {
    uint32_t generation, start_hz, end_hz;
    uint16_t samples; /* AUR1 requires 4096. */
    uint8_t gain;
    uint32_t acquisition_period_us;
    uint32_t processing_period_us;
    uint32_t presentation_period_us;
    uint32_t transport_deadline_ms;
};

typedef struct {
    uint64_t acquisition_attempts, acquisitions, acquisition_drops;
    uint64_t processed_blocks, processing_drops;
    uint64_t processed_frames, presented_frames, ui_drops;
    uint64_t stale_blocks, malformed_blocks, source_errors, cancellations, recoveries;
    uint64_t recovery_failures;
    uint64_t total_latency_us, max_latency_us, processing_time_us;
    size_t internal_peak_bytes, psram_peak_bytes;
#ifdef AURA_MAGNITUDE_ONLY
    size_t input_pool_bytes;
#else
    size_t raw_pool_bytes;
#endif
    size_t ui_pool_bytes, analyzer_bytes;
    uint64_t notification_drops;
#ifdef AURA_SECURE
    unsigned input_high_water;
#endif
    uint32_t acquisition_rate_millihz, processing_rate_millihz;
    uint32_t presentation_rate_millihz;
    bool running, cancelled, memory_blocked;
} aura_live_stats_t;

/* Worker-serialized API. Start consumes one fresh consent decision via the
 * analysis callbacks. No operation draws UI or performs radio work itself. */
#ifndef AURA_MAGNITUDE_ONLY
int aura_live_start(aura_live_t **out, const aura_live_host_t *host,
                    const aura_live_config_t *config, uint64_t now_us);
/* Production entry point. Refuses hosts without both lifecycle callbacks. */
int aura_live_start_managed(aura_live_t **out, const aura_live_host_t *host,
                            const aura_live_config_t *config, uint64_t now_us);
#endif
/* Bounded message source. Return the authenticated session generation of
 * the received message, never infer it from AUR1. No radio startup here. */
typedef bool (*aura_aur1_receive_fn)(void *user, uint32_t *source_generation,
    uint8_t *dst, size_t capacity, size_t *written, uint32_t deadline_ms);
#ifndef AURA_MAGNITUDE_ONLY
int aura_live_start_aur1(aura_live_t **out, const aura_live_host_t *host,
                         const aura_live_config_t *config, uint64_t now_us,
                         aura_aur1_receive_fn receive);
size_t aura_live_aur1_psram_bytes(void);
#endif
size_t aura_live_band_psram_bytes(void);
/* Six centers, 535 clipped columns. Select the same plan on both sides.
 * The restricted plan marks the top 14 columns as missing. */
#ifdef AURA_SECURE
int aura_live_start_secure(aura_live_t **,const aura_live_host_t *,
                           const aura_live_config_t *,uint64_t now_us);
#else
int aura_live_start_aur1_band(aura_live_t **out,const aura_live_host_t *host,
                              const aura_live_config_t *config,uint64_t now_us,
                              aura_aur1_receive_fn receive,bool restricted);
#endif
#ifndef AURA_MAGNITUDE_ONLY
/* Same memory and transport contract, requires five distinct centers per sweep.
 * The transport must use the matching plan throughout the generation. */
int aura_live_start_aur1_overlap(aura_live_t **out, const aura_live_host_t *host,
                                 const aura_live_config_t *config, uint64_t now_us,
                                 aura_aur1_receive_fn receive);
#endif
int aura_live_cancel(aura_live_t *live);
int aura_live_stop(aura_live_t **live);
/* Call from one serialized worker. Each step performs at most one bounded
 * unit of work; missed deadlines are skipped, never caught up in a burst. */
bool aura_live_acquire_step(aura_live_t *live, uint64_t now_us);
bool aura_live_process_step(aura_live_t *live, uint64_t now_us);
bool aura_live_present_step(aura_live_t *live, uint64_t now_us);
/* Baseline/peak controls execute on the analysis worker after the caller has
 * passed its normal UI authorization/consent command path. */
int aura_live_set_controls(aura_live_t *,sgsa_controls_t);
int aura_live_reset_peak(aura_live_t *);
#ifdef AURA_MAGNITUDE_ONLY
// Serialized worker. Automatically drains on failure or cancellation.
int aura_live_tick(aura_live_t **,uint64_t now_us);
#endif
int aura_live_snapshot(aura_live_t *live, sgsa_snapshot_op_t operation);
int aura_live_history_copy(aura_live_t *live, size_t age, sgsa_row_t *metadata,
                           int16_t *db10, size_t capacity);
int aura_live_stats(const aura_live_t *live, aura_live_stats_t *out);
size_t aura_live_internal_bytes(void);
#ifndef AURA_MAGNITUDE_ONLY
size_t aura_live_psram_bytes(uint16_t samples);
#endif
bool aura_live_frame_acquire_latest(aura_live_t *live,
                                    const aura_live_frame_t **out,
                                    aura_live_token_t *token);
bool aura_live_frame_release(aura_live_t *live, aura_live_token_t token);
#ifdef __cplusplus
}
#endif
#endif
