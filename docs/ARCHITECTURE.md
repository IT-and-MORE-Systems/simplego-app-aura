# Architecture

SimpleGo Aura is a receive-only spectrum analyzer App. It is split into a part on the ESP32-C6 coprocessor and a part on the ESP32-P4 host. It is delivered as an integration kit for the SimpleGo Phone.

## Parts

| Part | Path | Runs on | Task |
|---|---|---|---|
| C6 endpoint | modules/cp_endpoint | ESP32-C6 | Radio lease, independent watchdog, boot guard, sweep frames |
| DSP | modules/dsp | C6 and host tests | Spectrum computation (the SimpleGo Aura Heltec implementation) |
| P4 application | modules/application | ESP32-P4 | Lifecycle (`aura_app_startup`, `aura_app_tick`, `aura_app_stop`), session handling, display data |
| ESP-Hosted MCU 3.1.0 | dependencies/esp_hosted | P4 host and C6 | SDIO RPC transport between P4 and C6 |
| Tests and audits | tests, bench, evidence | PC | Host fixtures, ELF audit, qualification checks |
| Heltec experiments | experimental/heltec | PC and a Heltec board | Standalone receiver and Channel 13 diagnostics, excluded from the Phone application |

## Data flow

1. The Phone starts Aura only on explicit consent. There is no autostart.
2. The P4 opens an authenticated session with the C6 over ESP-Hosted (route `0x41555331`).
3. The C6 holds a radio lease with an independent watchdog. When the lease ends or the watchdog fires, the radio is released.
4. The C6 sends `AUR1` payloads (292 bytes, 6 frames per sweep, 535 columns, 17 markers) to the P4.
5. The P4 application turns them into display data. Raw IQ is not exported.

## Trust boundaries

- **Phone vs App:** the Phone owns SDIO, Wi-Fi and the broker. Aura gets the radio only through a lease.
- **P4 vs C6:** the P4 authenticates the C6 consumer. Sessions use TLS 1.3 profiles and independent C6 evidence. No persistent secret is kept on the C6.
- **Radio:** the Aura path is receive-only by design. The combined C6 image still includes transmit-capable vendor services. Emission has to be qualified separately (see [EMISSION_PLAN.md](../EMISSION_PLAN.md)). That qualification has not been done.
- **Network:** Aura opens no network connection.

## What is not here

Physical reception is not demonstrated. The current work is synthetic: link harnesses, host fixtures and audits. See the [README](../README.md).
