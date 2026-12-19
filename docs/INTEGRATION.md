# SimpleGo Aura - simplego.aura

**Synthetic integration kit for ESP32-C6 and ESP32-P4.** Use this directory as a unit. The link examples start no services and perform no capture. The combined CP image includes transmit-capable vendor services. No physical reception is qualified. Do not deploy the example images.

* [Service descriptor](../service.json) for the local simplego-app-aura repository
* [C6 radio lease and independent watchdog](../modules/cp_endpoint/aura_lease.h)
* [Session feasibility results](../SESSION_RESULTS.md), [boot contract](../BOOT_CONTRACT.md), [security contract](../SESSION_CONTRACT.md) and [emission qualification protocol](../EMISSION_PLAN.md)
* [Phone lifecycle, broker contract and shutdown](../PHONE_INTEGRATION.md)
* [Prior radio lease measurements](../VERIFICATION.md)
* [Dependencies and licences](../NOTICES.md)
* [C6 API](../modules/cp_endpoint/aura_cp_endpoint.h) and [P4 API](../modules/application/aura_live.h)
* [Runnable host fixture](../tests/idle.inc) and [ELF audit](../tests/audit.py)

## Add to an existing project

Use ESP-IDF 6.1.1 and the bundled, unchanged ESP-Hosted MCU 3.1.0 or a single identical dependency already present in the Phone. Declare the actual IDF target before [aura.cmake](../aura.cmake) runs. Include it once before IDF project discovery. The following example assumes that this directory is installed as `simplego_aura` under the project root.

```cmake
# Before include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Set this only if the matching vendor dependency is already discoverable.
set(AURA_USE_PHONE_HOSTED ON)
include("${CMAKE_CURRENT_LIST_DIR}/simplego_aura/aura.cmake")
```

Use `REQUIRES cp_endpoint` on C6 or `REQUIRES application` on P4. Use the public compiler definitions exported by the components. Do not add all subdirectories indiscriminately or link historical Aura components. Keep the existing host, SDK and radio owner. Only the test harness uses [main](../main). [config](../config) contains example defaults for isolated builds. Compare the required settings with the Phone configuration before integration.

## Current release candidate

Start with the [Phone handoff](../PHONE_HANDOFF.md). Use the TLS profile with a qualified source and independent identity evidence. Keep the MAC build isolated for comparison. The new tests use the in-tree modules and no devices.

## Your paths and your serial port

Two settings are yours; nothing about your machine is stored in Git.

```powershell
# ESP-IDF location: environment variables, or a git-ignored file aura.local.ps1 in the repository root
$env:IDF_PATH = 'C:\path\to\esp-idf\v6.1.1'
$env:IDF_TOOLS_PATH = 'C:\path\to\espressif'
# Serial port of the Heltec lab board (experimental/heltec only): variable, or the first line of experimental/heltec/aura_port.local
$env:SIMPLEGO_AURA_PORT = 'COM3'
```

## Reproducing the isolated builds

Use Windows x64, ESP-IDF 6.1.1, its tools folder with the Python environment, native MinGW-w64 GCC, CMake and Ninja. [build.ps1](../build.ps1) sets only process-local environment values. Before you build, tell it where your installation is (see below). Use a short checkout path and external empty output directories. Both images are link harnesses. Never deploy them.

```powershell
$py="$env:IDF_TOOLS_PATH\python_env\idf6.1_py3.13_env\Scripts\python.exe"
$baseline=Join-Path (Split-Path $PWD.Path) 'session-builds'
$probe=Join-Path (Split-Path $PWD.Path) 'clean-session'
foreach ($target in 'esp32c6','esp32p4') {
    pwsh -NoProfile -File ./build.ps1 -Target $target -Profile mac -OutputRoot $baseline
    if ($LASTEXITCODE) {throw 'MAC build failed'}
    pwsh -NoProfile -File ./build.ps1 -Target $target -Profile tls -OutputRoot $probe
    if ($LASTEXITCODE) {throw 'TLS build failed'}
}
& $py -B tests/session_audit.py $baseline $probe
& $py -B tests/audit.py "$baseline/mac_esp32c6" "$baseline/mac_esp32p4"
& $py -B tests/gates.py "$probe/tls_esp32c6"
& $py -B tests/qualification.py $env:IDF_PATH "$probe/tls_esp32c6" "$probe/tls_esp32p4"
& $py -B tests/boot.py
& $py -B tests/tls_test.py ../native_tls
& $py -B tests/run.py app lease barriers 0 wall cycles
& $py -B tests/day.py
& $py -B tests/verify_files.py
```

Check each exit code. The native TLS test requires cryptography and the native test compiler on PATH. It builds the existing SDK library sources out of tree, using two host-only forwarding headers, linker allocation wrappers and function instrumentation. It uses no sockets or devices. The security probe is separate from the production-facing authenticated magnitude endpoint. Its compile-time selector is set by the build script. Do not select either profile as a runtime fallback for the other.

The previous deterministic protocol, endurance and Windows deadline test selectors remain available in tests/run.py. The release manifest covers every distributed file except itself. Git metadata is excluded. It provides an inventory, not a signature.

## Hardware experiments

[Standalone Heltec receiver and Channel 13 diagnostics](../experimental/heltec/README.md) are excluded from the Phone application. Physical reception remains unresolved.
