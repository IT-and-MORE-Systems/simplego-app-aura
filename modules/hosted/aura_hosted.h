// SPDX-License-Identifier: AGPL-3.0-only
#ifndef SIMPLEGO_AURA_HOSTED_H
#define SIMPLEGO_AURA_HOSTED_H

/* SimpleGo Aura (simplego.aura). The permanent radio owner owns the route. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef AURA_SECURE
#include "aura_secure.h"
#define AURA_HOSTED_ROUTE UINT32_C(0x41555331)
#define AURA_HOSTED_MIN AUS_QUERY
#define AURA_HOSTED_MAX AUS_RESPONSE
#else
#define AURA_HOSTED_ROUTE UINT32_C(0x41555241)
#define AURA_HOSTED_MIN 32u
#define AURA_HOSTED_MAX 1056u
#endif

/** Install once from the initialized owner. Serialize registration and never
 * retry a failure in this owner lifetime. Reserve the ID before calling. */
bool aura_hosted_register(void);

/** Worker only, after registration. The pointer remains stable through return.
 * True means the SDK accepted the request. Require a separate protocol reply. */
bool aura_hosted_send(const uint8_t *frame, size_t length);

/** Application functions, resolved at link time. Never run a send from them.
 * Copy the borrowed bytes to an owner queue before returning. Use a zero wait.
 * Return false on overflow. When detached discard late events and return true.
 * Fault latches a pending error for worker cleanup without blocking. */
bool aura_hosted_try_copy(const uint8_t *frame, size_t length);
void aura_hosted_fault(void);

#ifdef __cplusplus
}
#endif
#endif
