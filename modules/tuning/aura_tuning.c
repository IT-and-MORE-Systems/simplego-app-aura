// SPDX-License-Identifier: AGPL-3.0-only
/* SimpleGo Aura (simplego.aura). No direct PHY, SDK or peripheral access. */
#include "aura_tuning.h"
#ifdef AURA_C6_SYNTHETIC_ONLY
#include "local.h"
#endif

bool aura_tuning_plan(uint32_t hz, uint8_t gain, aura_tuning_plan_t *out)
{
    if (!out) return false;
    *out = (aura_tuning_plan_t){0};
#ifdef AURA_C6_SYNTHETIC_ONLY
    if (!c6_nominal_lo(hz) || gain>=80u) return false;
    out->reference_mhz=(uint16_t)(hz/1000000u);
#else
    if (hz < UINT32_C(2210000000) || hz > UINT32_C(2690000000) ||
        (hz - UINT32_C(2210000000)) % UINT32_C(20000000) || gain >= 80u)
        return false;
    /* None of the 25 centers lies on a standard Wi-Fi channel. */
    out->reference_mhz = 2412u;
#endif
    out->pll_mhz = (uint16_t)(hz / UINT32_C(1000000));
    out->manual_index = gain;
    return true;
}

#if defined(ESP_PLATFORM) && !defined(AURA_C6_SYNTHETIC_ONLY) && (!defined(AURA_RX_QUALIFIED_C6) || AURA_RX_QUALIFIED_C6 != 1)
bool aura_tuning_init(aura_tuning_t *s, const aura_tuning_ops_t *p, aura_rx_owner_t *out)
{
    (void)s;
    (void)p;
    (void)out;
    return false;
}
#else
static bool eligible(aura_tuning_t *s)
{
    return s && s->initialized && !s->faulted && !s->failed &&
           s->ops.qualified(s->ops.user);
}

static bool radio_exclusive(void *ctx)
{
    aura_tuning_t *s=ctx;
    return s && s->ops.radio_exclusive &&
        s->ops.radio_exclusive(s->ops.radio_user ? s->ops.radio_user : s->ops.user);
}

static bool qualified(void *ctx)
{
    aura_tuning_t *s = ctx;
    return s && !s->bank && !s->entered && eligible(s);
}

static bool supports(void *ctx, uint32_t hz, uint8_t gain, uint16_t n)
{
    aura_tuning_t *s = ctx;
    aura_tuning_plan_t plan;
    return n && n <= 4096u && n % 1024u == 0 &&
           /* Non-activating capability preflight precedes radio suspension. */
           aura_tuning_plan(hz, gain, &plan) && eligible(s) &&
           s->ops.allowed(s->ops.user, hz, gain);
}

static volatile uint32_t *lease(void *ctx)
{
    aura_tuning_t *s = ctx;
    if (!qualified(s)) return NULL;
    s->bank = s->ops.lease(s->ops.user);
    return s->bank;
}

static bool bank_access(void *ctx, volatile uint32_t *bank)
{
    aura_tuning_t *s = ctx;
    if (!s || !s->entered || s->faulted) return false;
    /* Scan consent and memory ownership are separate. A failed tune or a
     * revoked scan must still permit cleanup of a grant we continue to own. */
    if (!bank || bank != s->bank || !s->ops.bank_access(s->ops.user, bank)) {
        s->faulted = true;
        return false;
    }
    return true;
}

static bool release(void *ctx, volatile uint32_t *bank)
{
    aura_tuning_t *s = ctx;
    if (!s || !s->entered || !bank || s->bank != bank || s->faulted) return false;
    if (!s->ops.release(s->ops.user, bank)) {
        s->faulted = true;
        return false;
    }
    s->bank = NULL;
    return true;
}

static bool begin(void *ctx)
{
    aura_tuning_t *s = ctx;
    if (!s || !s->bank || s->entered || !s->initialized || s->faulted ||
        !radio_exclusive(s)) return false;
    s->entered = true;
    if (!eligible(s) || !s->ops.read(s->ops.user, &s->saved) || !s->saved.passive) {
        s->inhibit = s->failed = true;
        return false;
    }
    if (!s->ops.save(s->ops.user)) {
        s->failed = true;
        return false;
    }
    s->saved_ok = true;
    return true;
}

/* Subtraction occurs only after checking order. Backward time and wrap fail. */
static bool on_time(aura_tuning_t *s)
{
    uint64_t now = s->ops.time_us(s->ops.user);
    if (!now || now < s->start_us || now < s->last_us ||
        now - s->start_us >= AURA_TUNING_LIMIT_US)
        return false;
    s->last_us = now;
    return true;
}

static uint8_t ceiling(const aura_tuning_readback_t *r)
{
    return (uint8_t)((r->ctrl7 >> 8) & 127u);
}

static bool observed(aura_tuning_t *s, bool settled)
{
    aura_tuning_readback_t r = {0};
    if (!s->ops.read(s->ops.user, &r)) return false;
    if (!r.passive) {
        s->inhibit = true;
        return false;
    }
    if (!r.clock_40m ||
        !r.table_current || r.center_hz != s->center_hz ||
        (r.lo_select & AURA_TUNING_ALT_LO) || !on_time(s)) return false;
    uint8_t limit = ceiling(&r);
    /* A zero field cannot distinguish a valid one-slot table from reset. */
    if (!limit || limit >= 80u || s->gain > limit) return false;
    if (settled)
        return r.pll_locked && r.manual && r.gain_index == s->gain && limit == s->ceiling;
    s->ceiling = limit;
    return true;
}

static bool permitted(aura_tuning_t *s)
{
    return eligible(s) && radio_exclusive(s) &&
        s->ops.allowed(s->ops.user, s->center_hz, s->gain) && on_time(s);
}

static bool tune(void *ctx, uint32_t hz, uint8_t gain)
{
    aura_tuning_t *s = ctx;
    if (!s || !s->entered || !s->saved_ok || !s->bank || s->faulted || s->failed)
        return false;
    aura_tuning_plan_t plan;
    s->center_hz = hz;
    s->gain = gain;
    s->start_us = s->ops.time_us(s->ops.user);
    if (s->checks || !s->start_us || s->start_us < s->last_us ||
        !aura_tuning_plan(hz, gain, &plan) || !permitted(s) ||
        !s->ops.select(s->ops.user, &plan) || !observed(s, false) || !permitted(s) ||
        !s->ops.set_manual(s->ops.user, gain) || !on_time(s)) {
        s->failed = true;
        return false;
    }
    uint64_t before = s->last_us;
    if (!s->ops.wait_us(s->ops.user, AURA_TUNING_SETTLE_US) || !on_time(s) ||
        s->last_us - before < AURA_TUNING_SETTLE_US || !permitted(s)) {
        s->failed = true;
        return false;
    }
    s->checks = 2;
    return true;
}

static bool verify(void *ctx, uint32_t hz, uint8_t gain)
{
    aura_tuning_t *s = ctx;
    if (!s || !s->entered || !s->saved_ok || !s->bank || s->faulted || s->failed)
        return false;
    if (!s->checks || s->center_hz != hz || s->gain != gain ||
        !permitted(s) || !observed(s, true) || !permitted(s)) {
        s->failed = true;
        return false;
    }
    --s->checks;
    return true;
}

static bool same(const aura_tuning_readback_t *a, const aura_tuning_readback_t *b)
{
    return a->center_hz == b->center_hz && a->ctrl7 == b->ctrl7 &&
           a->lo_select == b->lo_select && a->gain_index == b->gain_index &&
           a->manual == b->manual && a->passive == b->passive &&
           a->pll_locked == b->pll_locked && a->clock_40m == b->clock_40m &&
           a->table_current == b->table_current;
}

static bool end(void *ctx, bool safe)
{
    aura_tuning_t *s = ctx;
    if (!s || !s->entered) return false;
    s->entered = false;
    bool ok = safe && !s->bank && !s->faulted;
    if (ok && s->saved_ok) {
        /* No short-circuit across independent cleanup and reporting hooks. */
        aura_tuning_readback_t r = {0};
        bool submitted = s->ops.restore(s->ops.user);
        bool read = s->ops.read(s->ops.user, &r);
        bool checked = s->ops.restored(s->ops.user);
        ok = submitted && read && checked && same(&s->saved, &r);
    }
    ok = ok && !s->inhibit;
    if (!s->ops.finish(s->ops.user, ok) || !ok) s->faulted = true;
    s->saved = (aura_tuning_readback_t){0};
    s->start_us = s->last_us = 0;
    s->center_hz = 0;
    s->gain = s->ceiling = s->checks = 0;
    s->saved_ok = s->failed = false;
    return !s->faulted;
}

bool aura_tuning_init(aura_tuning_t *s, const aura_tuning_ops_t *p, aura_rx_owner_t *out)
{
#ifdef AURA_C6_SYNTHETIC_ONLY
    if (!model_tuning_ops(p)) return false;
#endif
    if (!s || !p || !out || s->initialized || s->faulted ||
        !p->radio_exclusive || !p->qualified || !p->allowed || !p->lease ||
        !p->bank_access || !p->release || !p->time_us ||
        !p->save || !p->read || !p->select || !p->set_manual || !p->wait_us ||
        !p->restore || !p->restored || !p->finish) return false;
    *s = (aura_tuning_t){.ops = *p, .initialized = true};
    *out = (aura_rx_owner_t){.user = s, .qualified = qualified, .supports = supports,
        .radio_exclusive=radio_exclusive,.lease = lease, .bank_access = bank_access,
        .release = release, .begin = begin, .tune = tune,
        .verify = verify, .end = end};
    return true;
}
#endif
