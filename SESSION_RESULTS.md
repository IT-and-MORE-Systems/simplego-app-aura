> See the [current Phone handoff](PHONE_HANDOFF.md) for updated pre-suspension entropy, TLS challenge, mandatory trust gate, lifecycle and memory requirements. These supersede earlier session measurements and assumptions below.

# Session feasibility results

Evidence includes the [ELF comparison](evidence/session_audit.txt), [native handshake and memory ledger](evidence/tls_test.txt), [boot checks](evidence/session_boot.txt), [lease and reap checks](evidence/session_lease.txt), [MAC audit](evidence/session_mac_audit.txt), [synthetic guards](evidence/session_gates.txt) and [SDK source checks](evidence/session_qualification.txt).

**Decision.** Keep the existing authenticated AUR1 pipeline as the comparison profile. Keep the TLS build isolated. The constrained design can authenticate the P4 to an honest C6. It cannot authenticate a particular C6 to the P4 with no independent C6 credential, enrollment channel or attestation. Do not authorize a real lease with the demonstration session. This repository provides no new RF capability.

## Clean ESP-IDF 6.1.1 measurements

Both profiles include the real Hosted implementation and HMAC endpoints. Only the probe enables TLS 1.3, the exporter and the separate session functions. The [ELF audit](tests/session_audit.py) checks the SDK revision, target, configuration differences, actual link symbols, C6 startup table, excluded interval, DWARF sizes and compiler frame files. The app binaries are standalone link harnesses. No service is invoked by app_main.

| Bytes | C6 MAC | C6 TLS | Increment | P4 MAC | P4 TLS | Increment |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| App image | 1,313,856 | 1,387,600 | 73,744 | 443,120 | 547,056 | 103,936 |
| DIRAM | 166,469 | 166,549 | 80 | 70,010 | 70,162 | 152 |
| BSS included in DIRAM | 26,176 | 26,256 | 80 | 9,488 | 9,632 | 144 |

DIRAM counts IRAM code, DRAM data and BSS as in the previous audit. IRAM data is unchanged at 8 bytes on C6 and zero on P4. The common C6 boot implementation adds 816 image bytes versus the prior 1,313,040-byte lease build. The **131,072-byte exclusion** is separate from section accounting. On enabled boots it is held even between scans. Disabled boots can return it once, subject to heap overhead. The 10,864-byte task block and 10,756-byte DSP grant remain transient. Keep retained BLE, allocator, policy and recovery headroom in admission. See [boot contract](BOOT_CONTRACT.md).

Both target ABIs need 1,056 bytes of owner-provided storage per TLS session including the 508-byte pipe, 268-byte SSL context and 152-byte configuration. This excludes certificate storage, owner queues and Mbed TLS heap allocations. Both configurations use 16,384-byte input and 4,096-byte output content limits. These limits are not allocation sizes. Use separate handshake and capture phases. Release TLS and keep only the volatile application key when no confidential control channel is required. Otherwise account for overlap. Real heap fragmentation and runtime peaks have not been measured on the targets.

Adapter GCC frames on both targets are 32 bytes for open, 32 for step, 96 for export and 16 for close. TLS 1.3 HKDF expand-label frames were 928 bytes on C6 and 656 on P4. SSL decrypt frames were 1,040 and 608. The 1,152-byte RSA verification frame is linked, but the test uses ECDSA. Individual compiler frames cannot size a complete call chain. Do not run a handshake on the RX callback or assume the existing worker stack is sufficient.

## Native execution

The [native fixture](tests/native/probe.c) used the Mbed TLS and TF-PSA-Crypto source trees shipped with this IDF, compiled for Windows x64 with software crypto and the same record content limits. Native randomness and temporary test certificates are host-only. Each side has its own SSL state. Both share one native PSA runtime. The C6 peer-data registry, dispatch and send hook are the actual bundled C code. The wire and P4 delivery are in-memory. No sockets or serial devices are used.

| Measured native bytes | Client representing C6 | Server representing P4 |
| --- | ---: | ---: |
| Session object, outside allocation counts | 1,592 | 1,592 |
| Credentials before setup | 1,232 | 392 |
| Configured, including credentials | 25,682 | 24,850 |
| Peak during handshake and encrypted binding | 32,715 | 30,686 |
| Increase over configured | 7,033 | 5,836 |
| Instrumented handshake stack depth | 5,873 | 5,921 |
| Instrumented MAC-only stack depth | 2,257 | 2,305 |

The combined simultaneous peak was 60,548 bytes including 2,236 shared bytes (PSA and a second negative-test trust anchor). Individual peaks occur at different times. MAC of a 324-byte response and its verification needed 680 additional transient bytes after TLS teardown. The allocation ledger wraps native calloc and free, assigns each request to the active peer, and excludes allocator overhead, untracked OS resources and stack. Final tracked outstanding bytes were zero. Stack samples use instrumented C function entry relative to the test harness stack pointer. These samples include tracing overhead and exclude some external calls. Neither Windows metric is a target watermark. Certificate encoding can vary slightly by run.

The clean handshake needed 24 frame transmissions. A second succeeded with 28 transmissions, four losses and eight duplicate deliveries. Both roles generated matching PSA HMAC results with fresh keys across sessions. Wrong trust anchor, binding mismatch, entropy denial before startup, lost entropy during handshake or at export, platform initialization failure, corrupted protected traffic and a permanently silent link all failed closed. Separate checks rejected truncation, reordering, stale generations and exhaustion. Tests checked independent lifecycle and late-reap barriers without repeating throughput or endurance benchmarks.

## Release blockers

* Supply authenticated boot decisions and an independent C6 identity if mutual authentication is required. Bind all authorization inputs to the context and verify policy outside this experiment.
* Qualify local entropy sources, trustworthy time, certificate rotation and protected P4 signing. Verify stack watermarks, allocation peaks and full cleanup on the final firmware.
* Integrate the separate reliable stream pump with the Phone route registry, queues, deadlines and callback lifetime. Qualify loss, backpressure and coexistence on actual SDIO.
* Demonstrate startup exclusion, disabled return and active ownership on the final Phone image. Verify dump placement, independent writer fencing and restoration. Complete the [emission plan](EMISSION_PLAN.md) before considering physical reception.
