// SPDX-License-Identifier: AGPL-3.0-only
/* SimpleGo Aura (simplego.aura). Bounded single-bank complex energy input.
 * See README.md for register evidence, assumptions and unresolved gates. */
#include "aura_rx.h"
#ifdef AURA_C6_SYNTHETIC_ONLY
#include "local.h"
#endif
#if defined(ESP_PLATFORM) && defined(AURA_RX_QUALIFIED_C6) && AURA_RX_QUALIFIED_C6 == 1
#include "aura_rx_c6.h"
#endif

enum {
    BANK_WORDS = AURA_RX_BANK_BYTES / 4u,
    SELECT_MASK = 15u << 15,
    FORMAT_MASK = 0x01ffffffu,
    FORMAT_IQ = (1u << 6) | (2u << 12) | (3u << 18),
    OWNER_MASK = 0x10f00u,
    OWNER_LEVEL2 = 4u << 8,
    RATE_40 = 1u << 15,
    DONE = 1u << 18,
    START = 1u << 19,
    MAX_POLLS = 32768u
};
#define RUN UINT32_C(0x80000000)
_Static_assert(sizeof(uint32_t) == 4 && BANK_WORDS >= 4096u + 4u, "C6 bank geometry");

static bool disjoint(const volatile void *a, size_t an, const volatile void *b, size_t bn)
{
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    if (!x || !y || an > UINTPTR_MAX - x || bn > UINTPTR_MAX - y) return false;
    return x + an <= y || y + bn <= x;
}

static bool bank_valid(const aura_rx_t *s)
{
    const volatile uint32_t *p = s->bank;
#if defined(ESP_PLATFORM) && !defined(AURA_C6_SYNTHETIC_ONLY)
    if ((uintptr_t)p != AURA_RX_BANK_ADDR) return false;
#endif
    return (uintptr_t)p % _Alignof(uint32_t) == 0 &&
           disjoint(p, AURA_RX_BANK_BYTES, s, sizeof *s);
}

static uint32_t get(aura_rx_t *s, aura_rx_reg_t k)
{
    return s->io.read(s->io.user, k);
}

static void set(aura_rx_t *s, aura_rx_reg_t k, uint32_t v)
{
    s->io.write(s->io.user, k, v);
}

static bool idle(aura_rx_t *s)
{
    return !(get(s, AURA_RX_OWNER) & OWNER_MASK) && !(get(s, AURA_RX_CTRL) & ~(uint32_t)DONE);
}

/* Validate before each CPU access phase, separately from RF consent.
 * The independent memory ticket must pin the mapping throughout the phase.
 * Never retry a failed proof, even during cleanup or after a transient fault. */
static bool access_bank(aura_rx_t *s)
{
    if (s->bank_lost) return false;
    if (bank_valid(s) && s->owner.bank_access(s->owner.user, s->bank)) return true;
    s->bank_lost = true;
    s->faulted = true;
    return false;
}

static bool scrub(aura_rx_t *s)
{
    if (s->bank_lost || !idle(s) || !access_bank(s)) return false;
    for (size_t j = 0; j < BANK_WORDS; ++j) s->bank[j] = 0;
    if (!access_bank(s)) return false;
    uint32_t residue = 0;
    for (size_t j = 0; j < BANK_WORDS; ++j) residue |= s->bank[j];
    return !residue && idle(s) && access_bank(s);
}

static bool profile(uint32_t hz, uint16_t n)
{
#ifdef AURA_C6_SYNTHETIC_ONLY
    return n==AURA_PAIRS && c6_nominal_lo(hz);
#else
    return hz >= UINT32_C(2210000000) && hz <= UINT32_C(2690000000) &&
           (hz - UINT32_C(2210000000)) % UINT32_C(20000000) == 0 &&
           n && n <= 4096u && n % 1024u == 0;
#endif
}

bool aura_rx_init(aura_rx_t *s, const aura_rx_owner_t *o, const aura_rx_io_t *io)
{
#if defined(ESP_PLATFORM) && !defined(AURA_C6_SYNTHETIC_ONLY) && (!defined(AURA_RX_QUALIFIED_C6) || AURA_RX_QUALIFIED_C6 != 1)
    (void)s;
    (void)o;
    (void)io;
    return false;
#else
#ifdef AURA_C6_SYNTHETIC_ONLY
    // The isolated image can bind only its private RAM model, never caller I/O.
    if (!model_rx_ops(o,io)) return false;
#endif
    if (!s || s->initialized || s->faulted || !o || !io ||
        !o->qualified || !o->radio_exclusive || !o->supports || !o->lease ||
        !o->bank_access || !o->release ||
        !o->begin || !o->tune || !o->verify || !o->end ||
        !io->read || !io->write || !io->time_us || !io->lock || !io->unlock)
        return false;
    *s = (aura_rx_t){.owner = *o, .io = *io, .initialized = true};
    return true;
#endif
}

bool aura_rx_ready(void *ctx)
{
    aura_rx_t *s = ctx;
    return s && s->initialized && !s->faulted && !s->busy && !s->active &&
           !s->entered && !s->bank && s->owner.qualified(s->owner.user);
}

bool aura_rx_supports(void *ctx, uint32_t hz, uint8_t gain, uint16_t n)
{
    aura_rx_t *s = ctx;
    /* Capability preflight may run before the owner pauses Wi-Fi/BLE.
     * The held lease is mandatory at enter and every capture gate. */
    return profile(hz, n) && aura_rx_ready(s) &&
           s->owner.supports(s->owner.user, hz, gain, n);
}

/* Never let a successful callback hide a failed restoration readback.
 * If access is unsafe, quarantine the bank instead of returning live data. */
static bool finish(aura_rx_t *s)
{
    s->active = false;
    if (s->radio_lost) {
        s->faulted = true;
        if (s->entered) {
            s->entered = false;
            if (!s->owner.end(s->owner.user, false)) s->faulted = true;
        }
        s->last_stamp = 0;
        s->busy = false;
        return false;
    }
    if (s->bank) {
        if (scrub(s) && s->owner.release(s->owner.user, s->bank)) s->bank = NULL;
        else s->faulted = true;
    }
    if (s->entered) {
        s->entered = false;
        if (!s->owner.end(s->owner.user, !s->faulted)) s->faulted = true;
    }
    s->last_stamp = 0;
    s->busy = false;
    return !s->faulted;
}

/* A revoked radio lease makes register access and normal tuning restoration
 * unsafe. Preserve the bank and enter a permanent quarantine instead. */
static bool quarantine_radio(aura_rx_t *s)
{
    s->radio_lost = true;
    s->faulted = true;
    return finish(s);
}

bool aura_rx_leave(void *ctx)
{
    aura_rx_t *s = ctx;
    if (!s || !s->initialized || s->busy) return false;
    if (!s->active && !s->entered) return !s->faulted && !s->bank;
    s->busy = true;
#ifdef AURA_C6_SYNTHETIC_ONLY
    if (!s->owner.radio_exclusive(s->owner.user)) return quarantine_radio(s);
#endif
    return finish(s);
}

bool aura_rx_enter(void *ctx)
{
    aura_rx_t *s = ctx;
    if (!aura_rx_ready(s) || !s->owner.radio_exclusive(s->owner.user)) return false;
    s->busy = true;
    s->bank = s->owner.lease(s->owner.user);
    if (!s->bank) {
        s->busy = false;
        return false;
    }
    if (!bank_valid(s)) {
        s->faulted = true;
        s->busy = false;
        return false;
    }
    if (!s->owner.radio_exclusive(s->owner.user)) {
        s->busy = true;
        (void)quarantine_radio(s);
        return false;
    }
    s->entered = true;
    if (!s->owner.begin(s->owner.user) || !idle(s) || !access_bank(s)) {
        (void)finish(s);
        return false;
    }
    s->active = true;
    s->busy = false;
    return true;
}

static uint32_t guard(size_t j)
{
    return UINT32_C(0xe9b60000) | (uint32_t)j;
}

/* Validate idle, program only snapshot mode, then restore and check every
 * saved setting. A pre-existing DONE status is not a configuration bit. */
static bool rx_burst(aura_rx_t *s, uint16_t n, uint64_t *stamp)
{
    if (!idle(s) || !access_bank(s)) return false;
    for (size_t k = 0; k < BANK_WORDS; ++k) s->bank[k] = guard(k);
    /* Last CPU-side check before the bounded hardware ownership interval.
     * Keep owner callbacks outside the peripheral critical section. */
    if (!access_bank(s)) return false;
    bool done = false;
    s->io.lock(s->io.user);
    if (idle(s)) {
        uint32_t owner = get(s, AURA_RX_OWNER);
        uint32_t fmt = get(s, AURA_RX_FORMAT), source = get(s, AURA_RX_SOURCE);
        uint32_t lanes = (fmt & ~(uint32_t)FORMAT_MASK) | FORMAT_IQ;
        uint32_t cfg = RATE_40 | n;
        set(s, AURA_RX_CTRL, 0);
        set(s, AURA_RX_FORMAT, lanes);
        set(s, AURA_RX_SOURCE, source | SELECT_MASK);
        set(s, AURA_RX_OWNER, owner | OWNER_LEVEL2);
        set(s, AURA_RX_CTRL, cfg | DONE);
        if (get(s, AURA_RX_OWNER) == (owner | OWNER_LEVEL2) &&
            get(s, AURA_RX_FORMAT) == lanes && get(s, AURA_RX_SOURCE) == (source | SELECT_MASK) &&
            get(s, AURA_RX_CTRL) == cfg) {
            uint64_t start = s->io.time_us(s->io.user);
            if (start > s->last_stamp) {
                set(s, AURA_RX_CTRL, RUN | cfg);
                set(s, AURA_RX_CTRL, RUN | cfg | START);
                set(s, AURA_RX_CTRL, RUN | cfg);
                for (unsigned i = 0; i < MAX_POLLS; ++i) {
                    uint32_t status = get(s, AURA_RX_CTRL);
                    uint64_t now = s->io.time_us(s->io.user);
                    if (now < start || now - start >= AURA_RX_DEADLINE_US) break;
                    if (status & DONE) {
                        done = now > start && get(s, AURA_RX_OWNER) == (owner | OWNER_LEVEL2);
                        *stamp = start;
                        break;
                    }
                }
            }
        }
        set(s, AURA_RX_CTRL, 0);
        /* Never multiplex an active writer back into CPU-owned RAM. */
        if (!(get(s, AURA_RX_CTRL) & ~(uint32_t)DONE)) {
            set(s, AURA_RX_OWNER, owner);
            set(s, AURA_RX_SOURCE, source);
            set(s, AURA_RX_FORMAT, fmt);
            if (get(s, AURA_RX_OWNER) != owner || get(s, AURA_RX_SOURCE) != source ||
                get(s, AURA_RX_FORMAT) != fmt || !idle(s)) s->faulted = true;
        } else s->faulted = true;
    }
    s->io.unlock(s->io.user);
    return done && !s->faulted && idle(s);
}

static bool lane(uint32_t x, uint8_t *p)
{
    int32_t v = (int32_t)((x & 1023u) ^ 512u) - 512;
    if (v == -512 || v == 511) return false;
    if (!p) return true;
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)((uint16_t)v >> 8);
    return true;
}

static bool unpack(aura_rx_t *s, uint16_t n, uint8_t gain, uint8_t *out)
{
    uint32_t different = 0, first = s->bank[0];
    for (size_t j = 0; j < n; ++j) {
        uint32_t x = s->bank[j];
        if (x == guard(j) || (uint8_t)(x >> 20) != gain ||
            !lane(x, out ? out + 4 * j : NULL) ||
            !lane(x >> 10, out ? out + 4 * j + 2 : NULL)) return false;
        different |= (x ^ first) & 0x000fffffu;
    }
    for (size_t j = n; j < BANK_WORDS; ++j)
        if (s->bank[j] != guard(j)) return false;
    return different != 0;
}

#ifdef AURA_C6_SYNTHETIC_ONLY
bool aura_rx_local_tile(aura_rx_t *s,uint32_t hz,uint8_t gain,render_t *arg)
{
    const uint16_t n=AURA_PAIRS;
    uint8_t *out=NULL;
#else
bool aura_rx_capture(void *ctx, uint32_t hz, uint8_t gain, uint16_t n,
                     uint8_t *out, size_t capacity, uint64_t *stamp)
{
    aura_rx_t *s = ctx;
#endif
    if (!s || !s->initialized || !s->active || s->busy || s->faulted) return false;
    s->busy = true;
#ifdef AURA_C6_SYNTHETIC_ONLY
    if (!arg || !profile(hz,n)) { (void)finish(s); return false; }
#else
    bool valid = profile(hz, n) && capacity == 4u * n &&
        disjoint(out, capacity, s->bank, AURA_RX_BANK_BYTES) &&
        disjoint(stamp, sizeof *stamp, s->bank, AURA_RX_BANK_BYTES) &&
        disjoint(out, capacity, stamp, sizeof *stamp) &&
        disjoint(out, capacity, s, sizeof *s) && disjoint(stamp, sizeof *stamp, s, sizeof *s) &&
        (uintptr_t)stamp % _Alignof(uint64_t) == 0;
    if (!valid) { (void)finish(s); return false; }
    *stamp = 0;
    volatile uint8_t *discard = out;
    for (size_t j = 0; j < capacity; ++j) discard[j] = 0;
#endif
#define RADIO_STILL_EXCLUSIVE() do { \
    if (!s->owner.radio_exclusive(s->owner.user)) return quarantine_radio(s); \
} while (0)
    RADIO_STILL_EXCLUSIVE();
    if (!access_bank(s) || !s->owner.supports(s->owner.user,hz,gain,n)) goto failed;
    RADIO_STILL_EXCLUSIVE();
    if (!s->owner.tune(s->owner.user,hz,gain)) goto failed;
    RADIO_STILL_EXCLUSIVE();
    if (!s->owner.verify(s->owner.user,hz,gain)) goto failed;
    RADIO_STILL_EXCLUSIVE();
    uint64_t when=0;
    if (!rx_burst(s,n,&when)) goto failed;
    RADIO_STILL_EXCLUSIVE();
    if (!s->owner.verify(s->owner.user,hz,gain) || !idle(s) ||
        !access_bank(s) || !unpack(s,n,gain,out)) goto failed;
#ifdef AURA_C6_SYNTHETIC_ONLY
    // Borrow only validated CPU-owned words. The grant remains pinned until
    // this synchronous callback returns. Never deliver data across a lost lease.
    RADIO_STILL_EXCLUSIVE();
    if (!access_bank(s)) goto failed;
    bool accepted=model_render(s->bank,n,when,arg);
    RADIO_STILL_EXCLUSIVE();
    if (!accepted || !access_bank(s)) goto failed;
#endif
    if (!scrub(s)) { s->faulted=true; goto failed; }
    s->last_stamp=when;
#ifndef AURA_C6_SYNTHETIC_ONLY
    *stamp=when;
#endif
    s->busy=false;
#undef RADIO_STILL_EXCLUSIVE
    return true;
failed:
#ifndef AURA_C6_SYNTHETIC_ONLY
    for (size_t j=0;j<capacity;++j) discard[j]=0;
#else
    if (!s->owner.radio_exclusive(s->owner.user)) return quarantine_radio(s);
#endif
    (void)finish(s);
#undef RADIO_STILL_EXCLUSIVE
    return false;
}
