// SPDX-License-Identifier: AGPL-3.0-only
// This translation unit belongs exclusively to the RAM-only DSP benchmark.
#include "benchmark.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stddef.h>

enum { CAPS = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, INPUT_BYTES = 4*AURA_PAIRS };
static uint32_t *samples;

bool cancelled(void) { return !samples; }

static void generate(unsigned tile, unsigned cycle)
{
#ifdef AURA_BAND_RAM
    // Independent broadband fingerprints expose swapped tiles and seam errors.
    // Quiet, one louder tile at a time, then all six raised.
    unsigned scene=cycle%8;
    uint32_t state=0x5a17u+257u*tile+8191u*scene;
    uint32_t mask=(scene==7 || scene==tile+1) ? 255u : 15u;
    for (unsigned j=0; j<AURA_PAIRS; ++j) {
        state=1664525u*state+1013904223u;
        uint32_t i=(state>>24)&mask, q=(state>>12)&mask;
        samples[j]=((i-mask/2)&1023u) | (((q-mask/2)&1023u)<<10);
    }
#else
    (void)cycle;
    // Exact integer fixtures at signed FFT indices +64, -128 and +192.
    static const int16_t wave[16] = {128,118,91,49,0,-49,-91,-118,-128,-118,-91,-49,0,49,91,118};
    static const unsigned step[TILES] = {1,14,3};
    for (unsigned j=0; j<AURA_PAIRS; ++j) {
        unsigned phase = (step[tile]*j)&15u;
        uint32_t i = (uint32_t)(wave[phase]+9)&1023u;
        uint32_t q = (uint32_t)(wave[(phase+12)&15u]-7)&1023u;
        samples[j] = i | (q<<10);
    }
#endif
}

static bool stop_dsp(void)
{
    bool ok = spectrum_shutdown();
    if (samples) {
        volatile uint32_t *p = samples;
        for (unsigned j=0; j<AURA_PAIRS; ++j) p[j]=0;
        for (unsigned j=0; j<AURA_PAIRS; ++j) if (p[j]) ok=false;
        heap_caps_free(samples);
        samples = NULL;
    }
    return ok;
}

bool bench_cycle(bench_record_t *r, const uint8_t challenge[8], uint32_t cycle)
{
    if (!r || !challenge || samples || cycle>=CYCLES) return false;
    memset(r,0,sizeof *r);
    memcpy(r->magic,BENCH_MAGIC,4);
    memcpy(r->challenge,challenge,8);
    r->cycle=cycle;
    r->before=heap_caps_get_free_size(CAPS);
    r->largest_before=heap_caps_get_largest_free_block(CAPS);
    int64_t start=esp_timer_get_time();
    samples=heap_caps_malloc(INPUT_BYTES,CAPS);
    if (!samples) r->status=AURA_MEMORY;
    else spectrum_init();
    r->start_us=(uint32_t)(esp_timer_get_time()-start);
    r->active=heap_caps_get_free_size(CAPS);
    r->largest_active=heap_caps_get_largest_free_block(CAPS);
    for (unsigned k=0; k<TILES && !r->status; ++k) {
        int64_t g=esp_timer_get_time();
        generate(k,cycle);
        int64_t t=esp_timer_get_time();
        r->generate_us+=(uint32_t)(t-g);
#ifdef AURA_BAND_RAM
        bool valid=spectrum_tile(samples,band_tile(k,false),cycle*TILES+k,t,0,&r->frames[k]);
#else
        bool valid=spectrum_process(samples,1+5*k,k,t,0,&r->frames[k]);
#endif
        r->dsp_us[k]=(uint32_t)(esp_timer_get_time()-t);
        if (valid && spectrum_scratch_clean()) r->checks |= 1u<<k;
        else r->status=AURA_INVALID;
    }
    int64_t end=esp_timer_get_time();
    if (stop_dsp()) r->checks|=SCRUBBED;
    else r->status=AURA_RELEASE;
    int64_t now=esp_timer_get_time();
    r->stop_us=(uint32_t)(now-end);
    r->cycle_us=(uint32_t)(now-start);
    r->minimum=heap_caps_get_minimum_free_size(CAPS);
    r->after=heap_caps_get_free_size(CAPS);
    r->largest_after=heap_caps_get_largest_free_block(CAPS);
    if (heap_caps_check_integrity_all(false)) r->checks|=INTEGRITY;
    if (r->after>=r->before && r->largest_after>=r->largest_before) r->checks|=RECOVERED;
    r->stack_free=uxTaskGetStackHighWaterMark(NULL);
    if (!r->status && r->checks!=ALL_CHECKS) r->status=AURA_RELEASE;
    if (r->status) memset(r->frames,0,sizeof r->frames);
    r->crc=aura_crc32((const uint8_t *)r,offsetof(bench_record_t,crc));
    return r->status==AURA_OK;
}
