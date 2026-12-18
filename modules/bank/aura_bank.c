// SPDX-License-Identifier: AGPL-3.0-only
/* SimpleGo Aura (simplego.aura). No permanent RAM reservation. */
#include "aura_bank.h"

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "Lock-free bank guard required");
_Static_assert(SIZE_MAX >= AURA_RX_BANK_BYTES + AURA_BANK_MAX_PADDING,
               "Bank span must fit size_t");

static uintptr_t address(const aura_bank_ops_t *o)
{
#ifdef ESP_PLATFORM
    (void)o;
    return AURA_RX_BANK_ADDR;
#else
    return o->simulation_bank;
#endif
}

bool aura_bank_init(aura_bank_t *s, const aura_bank_ops_t *o, size_t padding)
{
    if (!s || s->initialized || s->blocked || !o || !o->claim || !o->alloc ||
        !o->exclusive || !o->give_back || !o->drop_claim || !o->inhibit ||
        padding != 0) return false;
    uintptr_t bank = address(o);
    if (!bank || bank % _Alignof(uint32_t) || bank > UINTPTR_MAX - AURA_RX_BANK_BYTES)
        return false;
    s->ops = *o;
    s->bytes = AURA_RX_BANK_BYTES + padding;
    atomic_init(&s->busy, 0u);
    s->initialized = true;
    return true;
}

static bool enter(aura_bank_t *s)
{
    unsigned expected = 0;
    return s && s->initialized &&
           atomic_compare_exchange_strong(&s->busy, &expected, 1u);
}

static bool block(aura_bank_t *s)
{
    s->blocked = true;
    s->ops.inhibit(s->ops.user);
    return false;
}

/* Return only the original allocation and the exact requested length. */
static bool give_back(aura_bank_t *s)
{
    void *user = s->ops.user;
    if (s->base && !s->ops.give_back(user, s->base, s->bytes)) return block(s);
    s->base = NULL;
    s->bank = NULL;
    if (!s->ops.drop_claim(user)) return block(s);
    return true;
}

static bool covers(const aura_bank_t *s)
{
    uintptr_t start = (uintptr_t)s->base, bank = address(&s->ops);
    uintptr_t owner = (uintptr_t)s;
    if (!start || start > bank || start > UINTPTR_MAX - s->bytes ||
        owner > UINTPTR_MAX - sizeof *s) return false;
    return bank - start <= s->bytes - AURA_RX_BANK_BYTES &&
           (start + s->bytes <= owner || owner + sizeof *s <= start);
}

static bool exclusive(const aura_bank_t *s)
{
    return s->ops.exclusive(s->ops.user, s->base, s->bytes);
}

static bool clean(const volatile uint32_t *p)
{
    uint32_t residue = 0;
    for (size_t i = 0; i < AURA_RX_BANK_BYTES / 4u; ++i) residue |= p[i];
    return residue == 0;
}

static volatile uint32_t *acquire(aura_bank_t *s)
{
    void *user = s->ops.user;
    if (s->blocked || s->base || !s->ops.claim(user)) return NULL;
    s->base = s->ops.alloc(user, s->bytes);
    if (!covers(s)) {
        (void)give_back(s);
        return NULL;
    }
    if (!exclusive(s)) {
        (void)block(s);
        return NULL;
    }
    /* Derive the bank pointer from the granted object, never from a literal. */
    size_t offset = address(&s->ops) - (uintptr_t)s->base;
    s->bank = (volatile uint32_t *)((unsigned char *)s->base + offset);
    for (size_t i = 0; i < AURA_RX_BANK_BYTES / 4u; ++i) s->bank[i] = 0;
    if (!exclusive(s) || !clean(s->bank) || !exclusive(s)) {
        (void)block(s);
        return NULL;
    }
    return s->bank;
}

volatile uint32_t *aura_bank_lease(void *ctx)
{
    aura_bank_t *s = ctx;
    if (!enter(s)) return NULL;
    volatile uint32_t *p = acquire(s);
    atomic_store(&s->busy, 0u);
    return p;
}

static bool authorized_bank(aura_bank_t *s, volatile uint32_t *p)
{
    return p && p == s->bank && covers(s) && (uintptr_t)p == address(&s->ops) &&
           exclusive(s);
}

bool aura_bank_access(void *ctx, volatile uint32_t *p)
{
    aura_bank_t *s = ctx;
    if (!enter(s)) return false;
    bool ok = false;
    if (!s->blocked && s->base) {
        ok = authorized_bank(s, p);
        if (!ok) (void)block(s);
    }
    atomic_store(&s->busy, 0u);
    return ok;
}

bool aura_bank_release(void *ctx, volatile uint32_t *p)
{
    aura_bank_t *s = ctx;
    if (!enter(s)) return false;
    bool ok = false;
    if (!s->blocked && s->base) {
        /* RX must already have scrubbed the entire bank. Treat even one
         * changed word as possible evidence of a late writer. */
        if (!authorized_bank(s, p) || !clean(p) || !authorized_bank(s, p))
            (void)block(s);
        else ok = give_back(s);
    }
    atomic_store(&s->busy, 0u);
    return ok;
}
