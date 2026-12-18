// SPDX-License-Identifier: AGPL-3.0-only
/* SimpleGo Aura (simplego.aura). P4 Custom RPC ingress/egress adapter. */
#include "aura_hosted_transport.h"
#include "aura_hosted.h"
#include "eh_host_feat_peer_data.h"
#include <string.h>

_Static_assert((unsigned)AURA_HOSTED_MIN == AL_HEADER && (unsigned)AURA_HOSTED_MAX == AL_MAX,
               "P4 transport frame bounds must match the Aura protocol");

static aura_hosted_transport_t *permanent_owner;

static uint64_t clock_ms(void *p)
{
    aura_hosted_transport_t *t = p;
    return t->ms(t->user);
}

static bool wait_for_reply(void *p, uint32_t remaining)
{
    aura_hosted_transport_t *t = p;
    return t->yield(t->user, remaining);
}

/* This is called by aura_route_send_step on its dedicated task. The SDK
 * operation is synchronous/blocking on this API version. */
static bool sdk_send(const uint8_t *frame, size_t bytes)
{
    aura_hosted_transport_t *t = permanent_owner;
    if (!t || !atomic_load_explicit(&t->registered, memory_order_acquire) ||
        !frame || bytes < AURA_HOSTED_MIN || bytes > AURA_HOSTED_MAX)
        return false;
    atomic_fetch_add_explicit(&t->tx_calls, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&t->tx_bytes, bytes, memory_order_relaxed);
    return eh_host_peer_data_send(AURA_HOSTED_ROUTE, frame, bytes) == ESP_OK;
}

static void receive(uint32_t route, const uint8_t *data, size_t bytes, void *ctx)
{
    aura_hosted_transport_t *t = ctx;
    if (!t) t = permanent_owner;
    if (!t) return;
    if (t != permanent_owner || route != AURA_HOSTED_ROUTE) {
        aura_route_fault(&t->route);
        return;
    }
    /* Late data after detach is intentionally discarded by aura_route_copy;
     * the permanent callback context and owner remain valid. */
    if (!atomic_load_explicit(&t->attached, memory_order_acquire)) {
        atomic_fetch_add_explicit(&t->rx_drops, 1, memory_order_relaxed);
        return;
    }
    if (!data || bytes < AURA_HOSTED_MIN || bytes > AURA_HOSTED_MAX) {
        aura_route_fault(&t->route);
        return;
    }
    atomic_fetch_add_explicit(&t->rx_calls, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&t->rx_bytes, bytes, memory_order_relaxed);
    if (!aura_route_copy(&t->route, data, bytes))
        aura_route_fault(&t->route);
}

bool aura_hosted_transport_init(aura_hosted_transport_t *t, void *user,
                                uint64_t (*ms)(void *),
                                bool (*yield)(void *, uint32_t))
{
    if (!t || !ms || !yield || (permanent_owner && permanent_owner != t)) return false;
    memset(t, 0, sizeof *t);
    t->user = user;
    t->ms = ms;
    t->yield = yield;
    atomic_init(&t->tx_calls, 0);
    atomic_init(&t->tx_bytes, 0);
    atomic_init(&t->rx_calls, 0);
    atomic_init(&t->rx_bytes, 0);
    atomic_init(&t->rx_drops, 0);
    atomic_init(&t->registered, false);
    atomic_init(&t->attached, false);
    atomic_init(&t->initialized, false);
    permanent_owner = t;
    if (!aura_route_init(&t->route, t, clock_ms, wait_for_reply, sdk_send)) {
        permanent_owner = NULL;
        return false;
    }
    atomic_store_explicit(&t->initialized, true, memory_order_release);
    return aura_hosted_transport_register(t);
}

bool aura_hosted_transport_register(aura_hosted_transport_t *t)
{
    if (!t || t != permanent_owner ||
        !atomic_load_explicit(&t->initialized, memory_order_acquire)) return false;
    if (atomic_load_explicit(&t->registered, memory_order_acquire)) return true;
    if (eh_host_feat_peer_data_init() != ESP_OK) return false;
    if (eh_host_peer_data_register(AURA_HOSTED_ROUTE, receive, t) != ESP_OK) return false;
    atomic_store_explicit(&t->registered, true, memory_order_release);
    return true;
}

bool aura_hosted_transport_attach(aura_hosted_transport_t *t)
{
    if (!t || t != permanent_owner ||
        !atomic_load_explicit(&t->registered, memory_order_acquire) ||
        atomic_load_explicit(&t->attached, memory_order_acquire)) return false;
    if (!aura_route_attach(&t->route, &t->buffers)) return false;
    atomic_store_explicit(&t->attached, true, memory_order_release);
    return true;
}

bool aura_hosted_transport_detach(aura_hosted_transport_t *t)
{
    if (!t || t != permanent_owner ||
        !atomic_load_explicit(&t->attached, memory_order_acquire)) return false;
    /* Close admission first. The route's pin count decides whether storage is
     * safe to scrub now or must remain quarantined for an in-flight SDK call. */
    atomic_store_explicit(&t->attached, false, memory_order_release);
    if (aura_route_detach(&t->route)) return true;
    atomic_store_explicit(&t->attached, true, memory_order_release);
    return false;
}

bool aura_hosted_transport_exchange(void *ctx, const uint8_t *request,
                                    size_t request_bytes, uint8_t *reply,
                                    size_t *reply_bytes, uint32_t budget_ms)
{
    aura_hosted_transport_t *t = ctx;
    if (!t || t != permanent_owner ||
        !atomic_load_explicit(&t->attached, memory_order_acquire) ||
        !atomic_load_explicit(&t->registered, memory_order_acquire)) return false;
    return aura_route_exchange(&t->route, request, request_bytes, reply,
                               reply_bytes, budget_ms);
}

bool aura_hosted_transport_sender_step(aura_hosted_transport_t *t)
{
    return t && t == permanent_owner &&
        atomic_load_explicit(&t->attached, memory_order_acquire) &&
        aura_route_send_step(&t->route);
}

bool aura_hosted_transport_faulted(const aura_hosted_transport_t *t)
{
    return !t || atomic_load_explicit(&t->route.failed, memory_order_acquire) != 0;
}

size_t aura_hosted_transport_bytes(void) { return sizeof(aura_hosted_transport_t); }
