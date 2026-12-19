<p align="center"><img src=".github/assets/simplego_app_aura_banner.png" alt="SimpleGo Aura" width="100%"></p>

<h1 align="center">SimpleGo Aura</h1>

<p align="center">
  <strong>A receive-only spectrum analyzer App for SimpleGo Phone.</strong><br>
  ESP32-C6 radio part and ESP32-P4 App layer.
</p>

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-AGPL--3.0-blue.svg" alt="License"></a>
  <img src="https://img.shields.io/badge/version-0.1.0--alpha-orange.svg" alt="Version">
  <img src="https://img.shields.io/badge/platform-ESP32--P4%20%7C%20ESP32--C6-lightgrey.svg" alt="Platform">
  <a href="https://simplego.dev"><img src="https://img.shields.io/badge/web-simplego.dev-blue.svg" alt="Website"></a>
</p>

---

## What it is

SimpleGo Aura is an App for the SimpleGo Phone (ESP32-P4). The C6 coprocessor takes a radio lease and produces spectrum sweeps, and the P4 shows them. The design is receive-only, needs explicit consent to start, opens no network connection and exports no raw IQ.

"Aura" is a working name pending a trademark check (see [docs/TRADEMARK.md](docs/TRADEMARK.md)).

## State, in plain words

Alpha. The App layer and the receive diagnosis exist and run as a synthetic integration kit: link examples, host fixtures, an ELF audit and session tests. **Physical reception is still open.** Aura has not yet been shown to receive real signals on the device.

**Not done yet:**

- Physical reception on the C6 (the main open point).
- Emission qualification. The combined C6 image includes transmit-capable vendor services. The plan is prepared in [EMISSION_PLAN.md](EMISSION_PLAN.md); no RF measurement or qualification has been done.
- Production readiness: `service.json` states `production_ready: false` and `synthetic_only: true`.
- It has not been security-audited.

## Supported devices

| Role | Device |
|---|---|
| App host | SimpleGo Phone (ESP32-P4) |
| Radio coprocessor | ESP32-C6 over ESP-Hosted MCU 3.1.0 (SDIO) |
| Lab receiver experiments | Heltec board, see [experimental/heltec](experimental/heltec) (not part of the Phone App) |

## Build

Use ESP-IDF 6.1.1. See [docs/INTEGRATION.md](docs/INTEGRATION.md) for how to add Aura to a project and how to reproduce the isolated builds. Set `IDF_PATH` and `IDF_TOOLS_PATH` (environment variables or a git-ignored `aura.local.ps1`), and for the Heltec lab tools `SIMPLEGO_AURA_PORT`; see [docs/INTEGRATION.md](docs/INTEGRATION.md).

## Documentation

| Document | Content |
|---|---|
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Parts, P4 and C6 roles, trust boundaries |
| [docs/INTEGRATION.md](docs/INTEGRATION.md) | Integration and build instructions |
| [PHONE_INTEGRATION.md](PHONE_INTEGRATION.md) | Phone lifecycle, broker contract, shutdown |
| [BOOT_CONTRACT.md](BOOT_CONTRACT.md), [SESSION_CONTRACT.md](SESSION_CONTRACT.md) | Boot and session contracts |
| [EMISSION_PLAN.md](EMISSION_PLAN.md) | Emission qualification protocol (prepared only) |
| [docs/LEGAL.md](docs/LEGAL.md) | Legal documents and third-party licences |
| [docs/DISCLAIMER.md](docs/DISCLAIMER.md) | Disclaimer (EN/DE) |
| [docs/TRADEMARK.md](docs/TRADEMARK.md) | Trademarks and working name (EN/DE) |
| [SECURITY.md](SECURITY.md) | Reporting vulnerabilities |
| [CONTRIBUTING.md](CONTRIBUTING.md) | How to contribute |

## Radio law

Radio rules differ by country. You are responsible for using this software lawfully. Do not use it to transmit.

## License

| Part | Licence |
|---|---|
| Software | [GNU AGPL-3.0](LICENSE) |
| ESP-Hosted MCU (bundled) | Apache-2.0, see [docs/LEGAL.md](docs/LEGAL.md) |

## Acknowledgments

[Espressif](https://www.espressif.com) (ESP-IDF, ESP-Hosted MCU), [ESPARGOS esp-sdr](https://github.com/ESPARGOS/esp-sdr) (consulted for receiver behaviour; no code used).

---

<p align="center">
  <i>SimpleGo is an independent open-source project by IT &amp; MORE Systems, Recklinghausen, Germany.</i><br>
  <i>Aura is a working name pending a trademark check.</i><br>
  <i>It is not affiliated with or endorsed by any third party. See <a href="docs/DISCLAIMER.md">docs/DISCLAIMER.md</a> for full legal notices.</i>
</p>

<p align="center"><strong>SimpleGo - Encrypted messaging on dedicated hardware.</strong></p>
