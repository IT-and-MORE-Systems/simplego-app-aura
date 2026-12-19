# Legal documents and third-party components

## Documents

| Document | Content |
|---|---|
| [LICENSE](../LICENSE) | GNU AGPL-3.0, the licence of this repository |
| [DISCLAIMER.md](DISCLAIMER.md) | Liability disclaimer (English, German) |
| [TRADEMARK.md](TRADEMARK.md) | Third-party trademarks and the working name (English, German) |
| [SECURITY.md](../SECURITY.md) | How to report a vulnerability |
| [NOTICES.md](../NOTICES.md) | Source and dependency notices |

## Licence of this repository

AGPL-3.0-only (see `service.json`). The experimental Heltec sources carry their own AGPL-3.0 licence file.

## Third-party components

| Component | Licence | AGPL-3.0 compatible | Where | Source |
|---|---|---|---|---|
| ESP-Hosted MCU 3.1.0 | Apache-2.0 (project licence; the file-level SPDX identifier is authoritative) | yes (Apache-2.0 is compatible with GPLv3 and AGPLv3) | dependencies/esp_hosted, bundled; CI key material, test certificates and network settings removed | https://github.com/espressif/esp-hosted-mcu |
| ESP-Hosted: shared protocol headers | GPL-2.0-only OR Apache-2.0 | yes, used under Apache-2.0 | dependencies/esp_hosted/common | same |
| ESP-Hosted: Linux kernel module sources (`host/linux`) | GPL-2.0-only | **removed from this repository on 2026-12-19** (not used by any Aura target, not combinable with AGPL-3.0). Other `GPL-2.0-only` mentions that remain are licence texts, documentation and example files for Linux hosts, not built here | removed | same |
| ESP-Hosted examples and tests | CC0-1.0, Unlicense OR CC0-1.0 | yes | dependencies/esp_hosted/examples, tests | same |
| ESP-IDF 6.1.1 (FreeRTOS, mbedTLS, TF-PSA-Crypto) | Apache-2.0 and others per file | yes | external prerequisite, not bundled | https://github.com/espressif/esp-idf |
| ESPARGOS esp-sdr | GPL-3.0 | consulted for receiver behaviour only; no code bundled | none | https://github.com/ESPARGOS/esp-sdr |
| esptool, pyserial, cryptography, pyelftools | GPL-2.0+, BSD-3-Clause, Apache-2.0 or BSD, MIT | lab tools run separately, not bundled or linked | external prerequisites | see each project |
| CMake, Ninja, MinGW-w64, Python, Tcl/Tk | BSD, Apache-2.0, GPL with runtime exception, PSF, BSD-style | build tools, not distributed | external prerequisites | see each project |

## Notes for redistribution

- The `dependencies/esp_hosted/host/linux` kernel module sources (GPL-2.0-only) were removed in a commit after the first publication. They remain in the earlier Git history of this repository; they were never linked into Aura code. The vendor `CHECKSUMS.json` still lists them and therefore no longer matches the tree.
- Preserve the vendor licence collection in `dependencies/esp_hosted/LICENSES` and the file-specific notices.
- Review the Phone distribution model before combining firmware. See [NOTICES.md](../NOTICES.md).
