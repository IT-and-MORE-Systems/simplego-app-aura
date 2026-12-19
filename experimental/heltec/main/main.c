// SPDX-License-Identifier: AGPL-3.0-only
#include "internal.h"
#include <string.h>
#include "sdkconfig.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if defined(ESP_PLATFORM) && defined(CONFIG_AURA_BENCH_APPROVED)
#error "PHY calibration can radiate. The bench flag alone cannot authorize physical reception."
#endif

bool board_authorized(void)
{
#ifdef CONFIG_AURA_BENCH_APPROVED
    return true;
#else
    return false;
#endif
}

typedef struct {
    uint32_t first_hz, end_hz;
    uint32_t tune_us, capture_us, analysis_us, tile_us;
    uint16_t floor_q6, peak_q6;
    uint8_t peak_bin;
} tile_metrics_t;

static uint32_t read32le(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}

static bool measure_tile(const aura_frame_t *frame, unsigned seq, aura_tile_t plan,
                         aura_report_t report, tile_metrics_t *m)
{
    // The standalone mailbox uses the full six-tile plan. Count each
    // overlap once, with the same half-open cuts as the P4 assembler.
    static const uint32_t cuts[AURA_BAND_TILES+1]={
        2400000000u,2417000000u,2429500000u,2444500000u,
        2457000000u,2467000000u,2483500000u
    };
    if (seq>=AURA_BAND_TILES) return false;
    aura_tile_t expected=band_tile(seq,false);
    if (plan.channel!=expected.channel || plan.shift!=expected.shift) return false;
    const uint8_t *p=frame->bytes;
    const uint32_t center=tile_center(plan);
    if (read32le(p)!=0x31525541u || read32le(p+4)!=seq ||
        read32le(p+16)!=center || read32le(p+20)!=AURA_RATE_HZ ||
        read32le(p+24)!=report.capture_us || !report.capture_us ||
        read32le(p+28)!=0x80040400u || read32le(p+288)!=aura_crc32(p,288)) return false;
    *m=(tile_metrics_t){.first_hz=cuts[seq], .end_hz=cuts[seq+1],
        .tune_us=report.tune_us,.capture_us=report.capture_us,
        .analysis_us=report.analysis_us,.tile_us=report.tile_us};
    uint16_t sorted[AURA_BINS];
    unsigned n=0;
    bool have_peak=false;
    for (unsigned j=0; j<AURA_BINS; ++j) {
        uint32_t left=center-10000000u+j*156250u;
        if (left>=m->end_hz || left+156250u<=m->first_hz) continue;
        uint16_t v=p[32+2*j] | ((uint16_t)p[33+2*j]<<8);
        if (!have_peak || v>m->peak_q6) { m->peak_q6=v; m->peak_bin=j; have_peak=true; }
        // Exclude the two groups adjacent to DC and four groups at either edge.
        int physical=(int)j+plan.shift;
        if (j<4 || j>=124 || physical==63 || physical==64) continue;
        unsigned k=n++;
        while (k && sorted[k-1]>v) { sorted[k]=sorted[k-1]; --k; }
        sorted[k]=v;
    }
    if (!n) return false;
    m->floor_q6=(sorted[(n-1)/2]+sorted[n/2]+1u)/2u;
    return true;
}

// Finite reception qualification run. Publish only after independent idle checks.
volatile struct {
    aura_frame_t tiles[AURA_BAND_TILES];
    tile_metrics_t metrics[AURA_BAND_TILES];
    uint32_t sweep_us;
    uint32_t valid;
    aura_status_t status, stop_status;
    aura_report_t report;
} bench;

void app_main(void)
{
#ifdef AURA_TRIAL
    extern void aura_trial(void);
    aura_trial();
    return;
#endif
    memset((void *)&bench, 0, sizeof bench);
    bench.valid = 0;
    bench.stop_status = AURA_LOCKED;
    bench.status = aura_start();
    if (bench.status == AURA_OK) {
        int64_t first = esp_timer_get_time();
        for (unsigned i = 0; i < AURA_BAND_TILES; ++i) {
            aura_frame_t tile;
            bench.status = aura_next_band(i,false,&tile);
            if (bench.status != AURA_OK) break;
            tile_metrics_t metric;
            if (!measure_tile(&tile,i,band_tile(i,false),aura_report(),&metric)) {
                bench.status=AURA_INVALID;
                break;
            }
            bench.tiles[i] = tile;
            bench.metrics[i] = metric;
            if (i+1<AURA_BAND_TILES) vTaskDelay(pdMS_TO_TICKS(5));
        }
        bench.sweep_us=(uint32_t)(esp_timer_get_time()-first);
        bench.stop_status = aura_stop();
    }
    bench.report = aura_report();
    if (bench.status == AURA_OK && bench.stop_status == AURA_OK && bench.report.cleanup_ok)
        bench.valid = AURA_BAND_TILES;
    else {
        memset((void *)bench.tiles, 0, sizeof bench.tiles);
        memset((void *)bench.metrics, 0, sizeof bench.metrics);
    }
}
