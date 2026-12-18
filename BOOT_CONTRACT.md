# Common C6 firmware and bank contract

## Reconciliation with the radio lease review

The earlier on-demand endpoint reduced static RAM. A free interval in an ELF did not reserve that interval against ESP-IDF heap initialization. The [common image implementation](modules/cp_endpoint/aura_boot.c) uses the C6-specific IDF reservation table before heap initialization. It leaves service startup under the Phone's control. The link harness references the entry points without running them. The real Phone must link the boot object even for a disabled app. No production boot path was changed.

The ESP-IDF 6.1.1 sources `components/heap/port/esp32c6/memory_layout.c` and `components/heap/include/heap_memory_layout.h` identify level 2, its original heap capabilities and the half-open reservation ABI. Verify the table and all loaded sections again on every final firmware. Both comparison profiles reserve exactly [0x40840000,0x40860000) before deciding. Code and data must fit outside this bank. The separate 131,072-byte exclusion affects usable heap even when absent from DIRAM section totals.

## Once per boot

1. Keep admission closed, initialize the trusted owner and control plane outside the bank. Verify the common image, boot epoch, approval authenticity, policy and firmware compatibility. The P4 decides whether Aura is enabled for this boot. The P4 trust anchor and early control channel remain Phone dependencies. An unprotected SDIO command cannot authorize this decision.
2. On one serialized C6 startup task call `aura_boot_decide(&ops, authenticated, enabled)`. Supply a non-reentrant `exclusive(user, start, bytes)` proof of actual startup reservation, compatibility, absence of other users including DMA and trace, and ownership through the transfer. No allocation based on total free memory. Only the first call can decide. A duplicate reports BLOCKED and does not change the first decision.
3. Enabled returns `AB_HELD`. Keep the reservation outside general heaps for this whole boot. Install the endpoint once after Hosted is ready. Feed the exact allocation to the existing broker only as a generation-scoped grant. On completion give it back to the dedicated owner. Never add it to the heap between scans. Verify the independent proof at every access. Count 131,072 once in the gross owner budget. The remaining active task and scratch grants require 21,620 additional bytes plus all platform margins and retained BLE. Boot permission does not replace scan consent.
4. Authenticated disabled returns `AB_RETURNED` only after successful `heap_caps_add_region(0x40840000,0x40860000)`. IDF chooses the original region capabilities and registers end minus start bytes before allocator overhead. Skip installation, never retry registration, never re-enable or borrow this bank during this boot. A policy change from disabled to enabled requires a new trusted boot, never an automatic reset.
5. If no trustworthy decision is available, wait with admission closed. A negative decision proof, an invalid ticket or an add failure cannot authorize a grant. A failed boot decision stays blocked with no retry. Inhibit on ambiguous ownership. Supply a safe platform fallback with networking policy preserved. Runtime pressure or wrong placement remains BLOCKED_MEMORY. Never take extra memory from BLE or reset SDIO.

## Capture placement investigation

The pinned [C6 chip definition](https://github.com/ESPARGOS/esp-sdr/blob/3ab3b65bb62f2d9427ee33c2c3b627427e729294/main/targets/esp32c6/chip.h) sets IQ_BUFFER at 0x40840000. The [single-trigger receiver](https://github.com/ESPARGOS/esp-sdr/blob/3ab3b65bb62f2d9427ee33c2c3b627427e729294/main/families/c5_c6_c61/receiver.c) uses IQ_BUFFER[j] and four trailing guards. The [ring header](https://github.com/ESPARGOS/esp-sdr/blob/3ab3b65bb62f2d9427ee33c2c3b627427e729294/main/common/ring_capture.h) sets C6 stride to 0x20000, overriding the 0x10000 default. A 16,384-word circular payload also occupies 64 KiB. Neither implies a 64 KiB displacement inside the C6 bank. The upstream continuous implementation reserves two banks.

| Candidate | First address | End exclusive including four guards |
| --- | --- | --- |
| Reference burst | 0x40840000 | 0x40844010 |
| Hypothetical +64 KiB | 0x40850000 | 0x40854010 |

The [geometry tests](tests/native/boot.c) check both windows, out-of-range count and invalid displacement without touching the addresses. Only the zero-offset model is used. Physical placement and neighboring-bank isolation remain unverified. A future authorized test requires an independently fenced writer and sentinels in both candidate windows and outside the payload, with an approved safe surrounding reservation. Record only changed-word bounds, guards and timing. Any unexpected write blocks qualification. No physical selector or register behavior is inferred.

## Reaping

An enabled boot never conveys ownership of task memory to the watchdog. The independent executor must continue `aura_lease_service()` through startup rollback, expiry, cancellation and late returns. It alone invokes `aura_cp_reap(generation)` after a managed open. Reap checks the generation, deregistration, active readers, sender slot, both completion flags and suspended task states. Only then can it delete parked tasks and return their grant. A blocked deregistration or missing fence is not permission to free. Continue service after inhibition for late cleanup. Keep bank reservation separate from task retirement and independent Wi-Fi/BLE verification. See the [complete lease contract](PHONE_INTEGRATION.md).
