> See the [current Phone handoff](PHONE_HANDOFF.md) for updated pre-suspension entropy, TLS challenge, mandatory trust gate, lifecycle and memory requirements. These supersede earlier session measurements and assumptions below.

# Phone integration contract

## Integration entry

Use [service.json](service.json) as a local mapping for the local simplego-app-aura repository. This schema describes the kit. The Phone team owns the final manifest schema and registration. See the [build guide](README.md), [watchdog API](modules/cp_endpoint/aura_lease.h), [endpoint](modules/cp_endpoint/aura_cp_endpoint.h), [bank](modules/bank/aura_bank.h), [private grants](modules/aura_c6/include/aura_c6.h) and [P4-rooted session contract](SESSION_CONTRACT.md). Do not invoke low-level endpoint begin, cancel or reap in parallel with the managed lease.

### Common boot decision

Link the [boot owner](modules/cp_endpoint/aura_boot.h) on every common C6 image. Follow [BOOT_CONTRACT.md](BOOT_CONTRACT.md) before installation. Only AB_HELD may proceed. The boot exclusion is permanent for an enabled boot. The broker recycles grants inside that exclusion and never returns it to the general heap. The authenticated disabled branch bypasses all steps below. A standard boot command must be trusted independently of the experimental TLS session.

### Install once

The Phone owns MCU RPC V2, SDIO, the peer-data service, Wi-Fi/BLE arbitration and the supervisor. Use a single-core C6 with manual Hosted startup, 1 kHz FreeRTOS ticks, task notifications and static task creation support. The combined profile enables Wi-Fi and Bluetooth controller VHCI, with automatic Bluetooth startup and IEEE 802.15.4 disabled. Physical capture remains gated. The example harness retains real symbols for link inspection without calling the initializers.

Call `aura_cp_install(&platform)` after Hosted initializes. The permanent `platform` callbacks are `reserve(void *, uint32_t)` returning bool, `undo_reservation(void *, uint32_t)` returning void and `clock_us(void *)` returning a monotonic uint64_t. Reserve route `0x41555331` exclusively in the Phone registry for the lifetime of the endpoint. The SDK overwrites duplicate registrations. All other owners must respect this reservation even while the Aura callback is absent. Installation probes vendor capacity and immediately removes the probe. No task is created. Keep the platform context alive. Global Hosted deinit and hot replacement while the owner exists are unsupported.

### Independent supervisor and executor

1. On P4, consume fresh confirmation once. Bind the authenticated, one-use approval to the complete ticket. The C6 owner checks and consumes that grant independently. Use matching nonzero increasing generations per boot and a fresh random nonzero 128-bit ID. Do not wrap. Refuse stale tickets across reboot through the authenticated boot/session protocol. No embedded keys.
2. On C6, the Phone radio supervisor owns `aura_lease_start` and `aura_lease_tick`. Provide a monotonic local microsecond clock shared with the endpoint, a bounded local expiry checked against authorization, and a 10,000–1,500,000 µs authenticated idle limit. Service it every 5 ms independently of P4, RPC, UI, sender, control and lifecycle executor. Use a preemptive Phone task above the two Aura tasks (idle +4 and +3), with a measured scheduling margin. Alternatively call `aura_lease_run()` on that independent task. Never call it on the registry or worker stack.
3. On a separate Phone lifecycle task call `aura_lease_service()` continuously at most 5 ms apart when runnable. It alone invokes `aura_cp_begin` and `aura_cp_reap(generation)`. Hosted takes a mutex with portMAX_DELAY in the registration function. Never put this call on the watchdog task. Keep servicing through recovery and late task exits, even after inhibition. Keep all contexts alive until terminal closure. Quarantine requires permanent ownership until separate controlled remediation.
4. Only AL_SCANNING admits data. Cancel with `aura_lease_cancel(generation)` from task context. Cancellation is a latched request. Always inspect the returned status for the requested generation, including after a start error. AL_DENIED before taking the owner makes no changes. Once taken, progress recovery even for failed pause or insufficient budget. AL_CLOSED confirms restoration to the allowed profile and successful release. It does not mean Internet access or a successful scan. Report BLOCKED_MEMORY on the authenticated Phone control channel for AL_BLOCKED_MEMORY, tagged by ticket and generation. Set P4 `stream.blocked_memory` to query that verified outcome. A timeout alone cannot imply denial. SGSA_RESTORE takes precedence if rollback fails.

```c
// One supervisor task, with the separate executor already scheduled.
al_status_t phone_supervise(const al_owner_t *owner, const aura_cp_config_t *cfg,
                            uint64_t local_expiry)
{
    al_result_t started = aura_lease_start(owner, cfg, local_expiry);
    al_status_t status = aura_lease_tick();
    if (status.generation != cfg->ticket.generation ||
        (started == AL_DENIED && status.phase != AL_RECOVERING))
        return (al_status_t){ .result = AL_DENIED };
    return aura_lease_run();
}
// In each iteration of the separate lifecycle task, including while inhibited:
// aura_lease_service();
```

All owner callbacks in `al_owner_t` execute on the C6 supervisor. They must be bounded, nonblocking and independent of the Hosted mutex. Enqueue asynchronous controller work and return promptly. Use independently observed completion. The example uses existing Phone tasks, so include their stack headroom in the platform reserve. The fixture in [lease.inc](tests/lease.inc) models these scheduling boundaries.

### Broker and radio contract

* `take` consumes authorization, serializes the radio owner and snapshots the previous Wi-Fi profile, controller status, BLE/VHCI state, policy and memory budget. A failure leaves no changes. `observe` must check the generation, expiration, exclusive radio permit, pending retries and commands, SDIO control liveness, independent writer barrier and current policy. Report authorization false for an interrupted acquisition or invalid identity. Use the same lease and current policy in every key authorization. Enforce at the writer itself, even between ticks.
* Gross reservable pool after unrelated reservations must cover **131,072 + 10,756 + aura_cp_task_bytes() + retained_ble + reserve**. Use measured or conservatively bounded retained controller and associated transport bytes, including allocations still held while disabled. Never deduct hypothetical release credit. Avoid double counting already excluded memory. Missing retained size for INITED or ENABLED fails admission. Include allocator, crypto, restoration, supervision and policy margins in reserve. Aggregate arithmetic can only deny. It cannot grant ownership.
* `cfg.memory` supplies pinned, disjoint, internal, byte-accessible memory for one 16-byte aligned task block and DSP scratch. `cfg.bank` must independently claim and allocate the entire half-open interval [0x40840000,0x40860000) with zero padding. Deny split or short allocations and return NULL without aborting. Use a reservation broker with actual allocation metadata, never a pointer cast or free heap estimate. Exclude heap reuse, other CPUs, DMA, controller and other writers. Prove base, exact length, owner ticket and stable access through final scrub. A wrong-address allocation is returned untouched. Loss of exclusive proof or release failure inhibits further use and retains disputed resources. Keep the memory ticket independent of expired scan authorization. Recheck the final Phone ELF.
* `pause` freezes automatic reconnect, Wi-Fi retries and BT command ingress, drains pending HCI work and confirms quiescence. Leave SDIO, control RPC, the watchdog and recovery channel alive. `fence` must immediately revoke permission for every pending start and writer. Return true only after independent writer-stop confirmation, even when the worker cannot run. A false result defers service restoration. Repeated calls must be safe. Never reclaim a stalled worker's storage. A separate control path may restore the radio after a proven fence if independent of retained grants. Never reset SDIO for lease expiry.
* `restore` requests the effective profile idempotently and must supersede older pending commands atomically. Check policy again at execution. `wifi_matches` and `ble_matches` must independently attest current generation and actual service or intended OFF state. Verify VHCI binding and required subscriptions or reconnection by host observations. `release` succeeds only after both confirmations and endpoint join. Lost worker progress for 100 ms, unauthenticated link inactivity, stale ownership, clock rollback and absolute expiry trigger revocation. Pause and recovery each have a 2 s bound. A recovery timeout calls `inhibit`. Continue supervision after AL_INHIBITED to finish pending fencing and cleanup. No forced frees, automatic reopening or online claim. The software watchdog needs a running scheduler and trustworthy local clock.
* Deactivated is network-off. Keep Wi-Fi and BLE inactive, including during recovery. TOR_STRICT requires an independently enforced kill switch before reconnect, no direct fallback, no discovery, no ordinary DNS or connectivity probe by Aura. Restoration of connectivity additionally requires independent Phone confirmation of the protected route. A policy change interrupts scanning. The strictest policy observed applies through closure. Loss of protection requests OFF until containment is proven. The Phone owner must reject delayed contradictory commands at the point of execution.

### ESP-IDF 6.1.1 controller behavior

Consult the [Espressif controller and VHCI reference](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/api-reference/bluetooth/controller_vhci.html) for the public lifecycle. For this release the target-specific 6.1.1 source is the authority. Run [qualification.py](tests/qualification.py) against the installed SDK to verify the relevant source patterns and record file hashes.

The installed `components/bt/controller/esp32c6/bt.c` at lines 1272–1357 shows ENABLED → disable → INITED and INITED → enable(BLE) → ENABLED. Disable can fail. Enable can invoke esp_phy_enable(PHY_MODEM_BT), so recovery belongs in the emission test. Preserve IDLE and INITED as found. Never initialize a previously idle controller. The controller memory-release entry logs an unimplemented success. The separate esp_bt_mem_release at line 1411 requires IDLE and can release BSS and data regions. Neither is used. Do not deinitialize the controller for a scan.

The [Hosted implementation](dependencies/esp_hosted/coprocessor/features/eh_cp_feat_bt/src/eh_cp_feat_bt_core.c) removes the HCI binding during disable and registers it on enable. A failed disable or partial enable can leave status and callback registration inconsistent. The already-enabled shortcut cannot prove re-registration. The Phone must repair or inhibit that state and verify host operation separately. Neither controller state nor a successful API return proves radio silence. The kit models these transitions with callbacks and never calls the physical controller.

### Endpoint retirement

* The worker closes admission, retires the transport key and returns proven bank and DSP grants. The sender retains a bounded copy if blocked. Reap deregisters the vendor callback. The lifecycle executor retries until both private tasks have parked and pins have drained. A failed removal retains memory.

* The dispatcher may have copied a callback before removal. The immutable integer cookie is never dereferenced or reused. A stale dispatch without a pin sees a closed state or a different epoch. Epoch exhaustion refuses new activations. An admitted callback pins until its last notification. Reap checks the pin count, both completion flags, the sender slot and both parked task states. The single-core supervisor deletes the two non-running tasks before scrubbing and returning their storage. No self-delete or idle-task reclamation is assumed.
* Endpoint IDLE describes memory and session closure only. Inspect the latched reason for scan outcome. Treat deadline expiry, quarantine, failed closure or a retained bank as a supervisor fault. Keep reopening inhibited. Independently restore and verify both services against their prior profiles, even when closure fails. Do not infer ONLINE from a control acknowledgement, IDLE or UI state.

## P4 data and storage

See [aura_live.h](modules/application/aura_live.h), [transport](modules/hosted/aura_hosted_transport.h), [vault](modules/application/aura_sealed.h) and [analysis](modules/simplego_spectrum/include/simplego_spectrum.h).

* Initialize a permanent `aura_hosted_transport_t` once after Hosted startup. Provide monotonic milliseconds and a bounded yield. Run `aura_hosted_transport_sender_step` on its own task. Supply `host.stream` with this object, the ticket and key callbacks. Call `aura_live_start_secure` with 4,096 samples, gain 0, the band constants, matching generation, nonzero periods and a 1–750 ms deadline. `session_begin` supplies the confirmed C6 activation described above. `session_end` must also roll back partial opens and join the CP owner. Both service observers and the inhibit callback are mandatory.
* Use one outstanding 64-byte AUQ1 pull and one 356-byte AUS1 reply. Both carry a 32-byte header and a 32-byte HMAC-SHA-256 tag. Authenticate direction, session ID, generation, plan, reserved bytes and expected sequence starting at zero. The reply includes unchanged 292-byte AUR1 data. The P4 checks CRC, sequence, timestamp, plan and completeness before publishing a row. A transport ACK alone never establishes delivery. No raw samples cross the link.
* Drive `aura_live_tick` on one serialized worker. Copy event values immediately. Queue only generation and frame ID on `frame_ready`. Acquire immutable frames with `aura_live_frame_acquire_latest` and return each exact token once. Three leased frames cause dropped presentations. A pending loan may defer final P4 pool release with `SGSA_BUSY`. Radio closure and service checks precede that wait. Keep callbacks bounded and non-reentrant.
* Six tiles give 535 columns, 17 markers and up to 128 history rows. Use `sgsa_bin_edges` for clipped intervals and retain missing sentinels. Full nominal coverage is 2400–2483.5 MHz. The restricted plan ends at 2481.375 MHz. Use confidence and coverage when displaying occupancy, floor, hints and baseline deltas. Values are tenths of dBFS and changes are tenths of dB.
* Initialize PSA and use an independent per-user AES-GCM key for the vault. Provide exact-size read, atomic replace and verified erase of the 1,106-byte sealed record. Preserve the prior record on failed replace. Enforce profile isolation, clock epochs and rollback protection. Direct plaintext analysis storage callbacks must remain unset. No production credentials are bundled.
