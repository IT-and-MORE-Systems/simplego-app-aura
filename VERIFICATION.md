> Historical radio lease results. See [current session measurements](SESSION_RESULTS.md) and [common boot reservation](BOOT_CONTRACT.md). Enabled boots now exclude the full bank even at idle.

# C6 radio lease and Phone integration verification

**Offline only.** Both link harnesses built with ESP-IDF 6.1.1 and the unchanged local ESP-Hosted MCU 3.1.0. No repeated endurance or COM benchmarks. The prior measurements below are retained for comparison.

| Bytes | Hosted baseline | Previous on-demand | Current lease |
| --- | ---: | ---: | ---: |
| C6 image | 1,278,224 | 1,309,712 | 1,313,040 |
| C6 DIRAM | 165,549 | 166,229 | 166,469 |
| C6 BSS | 25,256 | 25,936 | 26,176 |
| Extra static | 0 | 680 | 920 |
| P4 image | — | 443,056 | 443,120 |

All three C6 configurations agree. The current ELF has 95,664 bytes from the static end at 0x40828A50 to the exact bank. No allocated section or load segment overlaps the bank. This does not prove runtime exclusion. C6 additional tracked bytes are 920 idle, 153,612 active, 11,784 after successful source closure before joining tasks, and 920 after normal shutdown. The supervisor uses existing Phone tasks. These figures exclude retained BLE, Phone task headroom, heap overhead, SDK and cryptographic allocations. The fixture used 32,768 retained BLE bytes and an 8,192-byte reserve to test the admission boundary at 193,652 bytes. These two fixture values are not board measurements.

The ELF links the supervisor, lifecycle executor and stop latch. No direct SDK radio, Hosted or SDIO calls are imported by the lease object. The lifecycle executor reaches the real Hosted registry indirectly through the endpoint. Individual GCC frames in bytes include lease tick 32 plus a separately compiled 160-byte helper, lease start 80, run 16, lifecycle executor 16, endpoint ingress 16, worker 96, sender 64 and reap 32. No device stack high-water values have been measured.

The new host test checked an authenticated six-tile path, retained-memory denial, overflow, wrong address, four-byte partial overlap, split spans, missing grants, timeouts, suspended registration, stale cancellation, lost communication, expiry, blocked worker, late fence, queue loss, clock rollback and interruption inside a synthetic trigger. It recorded 22 successful owner releases and 58 checks for each service, with a final intentional BLE verification failure holding the owner inhibited. The independent shutdown barrier and deterministic protocol regression suites also passed. All seven synthetic configuration guard cases passed. The test clock and service callbacks are simulated. No target execution, live policy enforcement, radio silence or protected TLS handshake is implied.

Run the [offline commands](README.md) to reproduce. See [Phone obligations](PHONE_INTEGRATION.md) and [remaining security gates](SESSION_SECURITY.md).

---

# Historical on-demand endpoint measurements

**Passed on the development host and in both ESP-IDF 6.1.1 link harnesses.** This package is for integration of the synthetic receiver. No board, physical radio, serial port or flash operation was used.

## Memory

All three ESP32-C6 builds have identical generated Kconfig values. They include actual ESP-Hosted MCU 3.1.0, SDIO, RPC V2, Wi-Fi and Bluetooth controller VHCI. Startup is manual. Historical build files remained unchanged.

| C6 bytes | Combined Hosted baseline | Previous endpoint | This endpoint |
| --- | ---: | ---: | ---: |
| App image | 1,278,224 | 1,307,504 | 1,309,712 |
| DIRAM reported by IDF | 165,549 | 176,981 | 166,229 |
| BSS | 25,256 | 36,688 | 25,936 |
| Additional static RAM | 0 | 11,432 | **680** |

The new endpoint saves 10,752 static bytes at a cost of 2,208 additional image bytes versus the prior endpoint. Its permanent control object is 320 bytes. The rest of the 680-byte delta is supporting code and data. A further 8 bytes of IRAM data occur in all three images and cancel out. IDF warned about the map parser placement of a rodata entry. The audit independently reads actual ELF section sizes, load segments and binary lengths.

| Phase | Incremental static B | Task block B | Bank B | DSP B | Total tracked increment B |
| --- | ---: | ---: | ---: | ---: | ---: |
| Installed, idle | 680 | 0 | 0 | 0 | 680 |
| Active | 680 | 10,864 | 131,072 | 10,756 | 153,372 |
| Source stopped, join pending | 680 | 10,864 | 0 | 0 | 11,544 |
| Reaped | 680 | 0 | 0 | 0 | 680 |

The task block contains 6,144 and 4,096 stack bytes, two 96-byte TCBs, 64 and 356 bytes of queue storage and 12 bytes of padding. Target DWARF confirms 10,864 bytes. Compiler frame sizes include 32 bytes for ingress, 96 for the control loop, 64 for the sender loop, 32 for reap and 416 for the signed response routine. These are individual frames. Real stack watermarks, SDK allocations, PSA usage, allocator overhead and total Phone heap pressure require target measurements. The table counts only the static delta and explicit broker grants. Recovery with a lost lease deliberately retains the unproven resource.

The final C6 static end including the heap marker is `0x40828960`. No allocated section or load segment overlaps `[0x40840000,0x40860000)`. The 95,904 bytes of intervening address space do not prove heap availability. The exact bank must be excluded from unrelated firmware users by the real Phone broker. The host tests used separate writable backing memory with exact-length and ownership assertions.

The P4 application image is 443,056 bytes. Its audit checks the actual SDIO, RPC V2, peer registration, secure receiver, authenticated storage and AUR1 processing functions. The legacy raw receive path is excluded. The build emitted an upstream unused Wi-Fi function warning and an IDF size warning for an unclassified SRAM region.

## Regression evidence

* 1,000 successful activation and shutdown cycles alternating both plans. Each produced one complete six-tile authenticated sweep with 535 columns and 17 markers. The fixture counted 2,000 simulated task creations and deletions, 1,000 exact bank returns and 1,000 independent checks each for Wi-Fi and BLE. All normal cycles ended with zero outstanding tracked grants. Each held a UI loan through source shutdown.
* The original peer-data dispatcher and registry were compiled for the native tests. A dispatch was paused after the vendor saved its callback but before calling it. The fixture closed and reopened the endpoint, supplied matching new ticket bytes and verified rejection of the old callback cookie. A second stop occurred inside a pinned callback. No task grant could be reclaimed until it returned.
* Failed deregistration retained both tasks and their storage until retry. Task allocation, first and second creation failures, a full registry, malformed and stale messages, clock rollback, duplicate ownership, a shifted grant, blocked send, cancellation and credential failures were exercised. An isolated lost-proof test held the untrusted 131,072-byte bank, verified an untouched sentinel and refused reopening.
* The full regression passed with deterministic and Windows P4 deadline clocks. Each covered 20 protocol fault cases, 11 RPC acknowledgements without a valid Aura reply, three restoration failures and another 260 complete sweeps. An unrelated Hosted handler remained responsive.
* Scheduling and task-state transitions are explicitly driven in the native fixture. The tests execute Windows crypto, real Aura algorithms, vendor registry and dispatcher, with simulated memory, SDK wire, service observations and scheduler. They do not execute FreeRTOS on a device or establish RF safety. The release API requires independent Phone supervision, real-time validation and physical qualification.

The results above refer to the prior on-demand endpoint. See [current reproduction instructions](README.md) and [Phone obligations](PHONE_INTEGRATION.md).
