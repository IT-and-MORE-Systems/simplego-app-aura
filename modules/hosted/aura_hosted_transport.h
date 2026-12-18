// SPDX-License-Identifier: AGPL-3.0-only
#ifndef SIMPLEGO_AURA_HOSTED_TRANSPORT_H
#define SIMPLEGO_AURA_HOSTED_TRANSPORT_H

/* P4 adapter for the ESP-Hosted MCU 3.1.0 peer-data Custom RPC API. */
#include "aura_route.h"
#include <stdatomic.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    aura_route_t route;
    aura_buffers_t buffers;
    void *user;
    uint64_t (*ms)(void *);
    bool (*yield)(void *, uint32_t remaining_ms);
    atomic_uint_fast64_t tx_calls, tx_bytes, rx_calls, rx_bytes, rx_drops;
    atomic_bool initialized, registered, attached;
} aura_hosted_transport_t;

/* Exactly one permanent P4 owner. Registration remains for process lifetime;
 * only the bounded route session is attached/detached per scan. */
bool aura_hosted_transport_init(aura_hosted_transport_t *, void *user,
                                uint64_t (*ms)(void *),
                                bool (*yield)(void *, uint32_t remaining_ms));
/* Registration may be retried after an explicit SDK registration error. */
bool aura_hosted_transport_register(aura_hosted_transport_t *);
bool aura_hosted_transport_attach(aura_hosted_transport_t *);
bool aura_hosted_transport_detach(aura_hosted_transport_t *);
/* P4 service worker adapter for al_host.exchange. */
bool aura_hosted_transport_exchange(void *, const uint8_t *, size_t,
                                    uint8_t *, size_t *, uint32_t budget_ms);
/* Dedicated P4 sender task only; the SDK call can block. */
bool aura_hosted_transport_sender_step(aura_hosted_transport_t *);
bool aura_hosted_transport_faulted(const aura_hosted_transport_t *);
size_t aura_hosted_transport_bytes(void);

#ifdef __cplusplus
}
#endif
#endif
