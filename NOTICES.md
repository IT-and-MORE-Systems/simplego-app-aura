# Source and dependency notices

* SimpleGo Aura application, endpoint, supporting modules and integration tests use [GNU AGPL version 3 only](LICENSE). The shared DSP source under [modules/dsp](modules/dsp) is the existing SimpleGo Aura Heltec implementation, with the same licence. Preserve its source notices.
* [ESP-Hosted MCU 3.1.0](dependencies/esp_hosted/idf_component.yml) is bundled under [dependencies/esp_hosted](dependencies/esp_hosted). The 3,490 files include sanitized examples. SimpleGo removed bundled CI key material, test certificates and network settings for this export. Supply your own test settings only in an isolated environment. Three nested .git checkout pointers are intentionally excluded. Preserve [its licence](dependencies/esp_hosted/LICENSE), [licence collection](dependencies/esp_hosted/LICENSES) and file-specific notices including third-party exceptions. The vendor distribution includes its own examples, tests and documentation. These are separate from the Aura build targets.
* ESP-IDF 6.1.1, its FreeRTOS port, PSA crypto implementation, compiler and Python environment are external prerequisites. No SDK, target binary, production key or Phone firmware is included. The host checks additionally use a Windows GCC toolchain, Windows BCrypt and the IDF environment's pyelftools. Native TLS also uses Python cryptography, CMake, Ninja, MinGW-w64 and the installed SDK Mbed TLS and TF-PSA-Crypto sources under their respective external licences. No SDK code or generated certificates are distributed here.
* Review licence compatibility, corresponding-source obligations and the applicable Phone distribution model before combining or redistributing firmware. This package provides no additional licensing grant or physical radio authorization.

## Experimental sources

The [Heltec laboratory sources](experimental/heltec) derive from SimpleGo Aura Step 0
and retain the [AGPL v3](experimental/heltec/LICENSE) and file notices.
[ESPARGOS esp-sdr](https://github.com/ESPARGOS/esp-sdr/tree/3ab3b65bb62f2d9427ee33c2c3b627427e729294)
was consulted for receiver behavior and initialization order. Its [GPL v3 license](https://github.com/ESPARGOS/esp-sdr/blob/3ab3b65bb62f2d9427ee33c2c3b627427e729294/LICENSE)
applies to the upstream reference. No upstream firmware image or source tree is bundled.
The lab tools additionally require external esptool, pyserial, cryptography and Tcl/Tk.
Their respective licenses remain with those distributions.
