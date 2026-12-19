// SPDX-License-Identifier: AGPL-3.0-only
#include "internal.h"
#include <math.h>
#include <string.h>

enum { N = 1024, WINDOWS = 4, GROUP = 4, HEADER = 32 };
_Static_assert(N * WINDOWS == AURA_PAIRS && GROUP * AURA_BINS == N / 2, "tile geometry");
_Static_assert(HEADER + AURA_BINS * 2 + 4 == sizeof(aura_frame_t), "frame size");
_Static_assert(AURA_RATE_HZ * GROUP == N * 156250, "AUR1 grouped frequency grid");

typedef struct { float i, q; } pair_t;
typedef struct {
    pair_t x[N];
    float power[AURA_BINS];
} spectrum_scratch_t;
#ifdef AURA_C6_SYNTHETIC_ONLY
#include "local.h"
typedef struct {
    spectrum_scratch_t fft;
    float table[N / 2 + 1];
} transient_t;
_Static_assert(sizeof(transient_t)==AURA_C6_DSP_BYTES,"owner request");
static transient_t *workspace;
void aura_c6_bind_dsp(void *grant) { workspace=grant; }
#define scratch (workspace->fft)
#define cosine (workspace->table)
#else
static spectrum_scratch_t scratch;
static float cosine[N / 2 + 1];
#endif

static bool clear_state(const volatile void *data, size_t n)
{
    const volatile uint8_t *p = data;
    uint8_t any = 0;
    while (n--) any |= *p++;
    return any == 0;
}

bool spectrum_scratch_clean(void)
{
    return clear_state(&scratch, sizeof scratch);
}

bool spectrum_shutdown(void)
{
    bool clean = spectrum_scratch_clean();
    volatile uint8_t *p = (volatile uint8_t *)&scratch;
    for (size_t j=0; j<sizeof scratch; ++j) p[j] = 0;
    memset(cosine, 0, sizeof cosine);
    return clean && spectrum_scratch_clean() && clear_state(cosine, sizeof cosine);
}

void spectrum_init(void)
{
    for (unsigned j = 0; j <= N/2; ++j)
        cosine[j] = cosf(6.283185307179586f * j / N);
}

static int lane(uint32_t x)
{
    return (int)((x & 1023u) ^ 512u) - 512;
}

static int quadrature(uint32_t word)
{
#ifdef AURA_C6_SYNTHETIC_ONLY
    // The C6 snapshot records I,-Q. Reject raw clipping before conjugation
    // in the capture engine. Only the C6 path uses this orientation.
    return -lane(word >> 10);
#else
    return lane(word >> 10);
#endif
}

static bool accumulate(const volatile uint32_t *p, int shift)
{
    int sum_i = 0, sum_q = 0;
    for (unsigned j = 0; j < N; ++j) {
        uint32_t w = p[j];
        int i = lane(w), q = lane(w >> 10);
        if (i == -512 || i == 511 || q == -512 || q == 511) return false;
        sum_i += i;
        sum_q += quadrature(w);
    }
    if (cancelled()) return false;
    pair_t *x = scratch.x;
    unsigned rev = 0;
    for (unsigned j = 0; j < N; ++j) {
        uint32_t w = p[j];
        float hann = 0.5f * (1.0f - cosine[j <= N/2 ? j : N-j]);
        x[rev].i = (lane(w) - sum_i * (1.0f/N)) * hann;
        x[rev].q = (quadrature(w) - sum_q * (1.0f/N)) * hann;
        unsigned bit = N/2;
        while (rev & bit) { rev ^= bit; bit >>= 1; }
        rev ^= bit;
    }

    for (unsigned half = 1; half < N; half *= 2) {
        if (cancelled()) return false;
        unsigned stride = N / (2 * half);
        for (unsigned b = 0; b < half; ++b) {
            unsigned k = stride * b;
            float c = cosine[k], s = cosine[k < N/4 ? N/4-k : k-N/4];
            for (unsigned j = b; j < N; j += 2 * half) {
                pair_t a = x[j], z = x[j+half];
                float re = c*z.i + s*z.q, im = c*z.q - s*z.i;
                x[j] = (pair_t){a.i+re, a.q+im};
                x[j+half] = (pair_t){a.i-re, a.q-im};
            }
        }
    }
    // A shifted 20 MHz slice still lies inside the signed Nyquist interval.
    int first = -N/4 + GROUP*shift;
    for (unsigned j = 0; j < N/2; ++j) {
        pair_t v = x[((unsigned)(N+first) + j) % N];
        scratch.power[j/GROUP] += v.i*v.i + v.q*v.q;
    }
    return true;
}

static void put(uint8_t *p, uint64_t value, unsigned size)
{
    for (unsigned i = 0; i < size; ++i) {
        p[i] = (uint8_t)value;
        value >>= 8;
    }
}

uint32_t aura_crc32(const uint8_t *p, unsigned n)
{
    uint32_t crc = UINT32_MAX;
    for (unsigned j = 0; j < n; ++j) {
        crc ^= p[j];
        for (unsigned k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
    return ~crc;
}

bool spectrum_process(volatile const uint32_t *bank, uint8_t channel, uint32_t seq,
                      uint64_t trigger_us, uint32_t elapsed, aura_frame_t *frame)
{
    return spectrum_tile(bank,(aura_tile_t){channel,0},seq,trigger_us,elapsed,frame);
}

bool spectrum_tile(volatile const uint32_t *bank, aura_tile_t tile, uint32_t seq,
                   uint64_t trigger_us, uint32_t elapsed, aura_frame_t *frame)
{
    bool valid = tile.shift>=-64 && tile.shift<=64;
    for (unsigned w = 0; valid && w < WINDOWS; ++w) {
        if (!accumulate(bank + w*N,tile.shift)) {
            valid = false;
            break;
        }
    }
    if (valid) {
        uint8_t *p = frame->bytes;
        memcpy(p, "AUR1", 4);
        put(p+4, seq, 4);
        put(p+8, trigger_us, 8);
        put(p+16, tile_center(tile), 4);
        put(p+20, AURA_RATE_HZ, 4);
        put(p+24, elapsed, 4);
        put(p+28, N, 2);
        p[30] = WINDOWS;
        p[31] = AURA_BINS;
        // Parseval with periodic Hann energy 3N/8. Q10.6 complex RMS.
        const float scale = 8.0f / (3.0f * N * N * WINDOWS);
        for (unsigned j = 0; j < AURA_BINS; ++j) {
            float v = 64.0f * sqrtf(scratch.power[j] * scale);
            if (!(v >= 0 && v <= 65535)) { valid = false; break; }
            put(p+HEADER+2*j, (uint16_t)(v + 0.5f), 2);
        }
        if (valid) put(p+AURA_BYTES-4, aura_crc32(p, AURA_BYTES-4), 4);
    }
    volatile uint8_t *destroy = (volatile uint8_t *)&scratch;
    for (unsigned j = 0; j < sizeof scratch; ++j) destroy[j] = 0;
    if (!valid) memset(frame, 0, sizeof *frame);
    return valid;
}
