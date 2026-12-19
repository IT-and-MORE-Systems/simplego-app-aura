# SPDX-License-Identifier: AGPL-3.0-only
"""Offline ELF and import audit for the locked Heltec image. Run with IDF Python."""
import hashlib
import json
from pathlib import Path
import sys
from elftools.elf.elffile import ELFFile

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root.parent/"aura-ok"/"tools"))
from check_image import check_elf  # Reuse Step 0 section, segment and reservation checks.

build = root/"build-rx40"
desc = json.loads((build/"project_description.json").read_text())
cfg = json.loads((build/"config/sdkconfig.json").read_text())
assert desc["git_revision"] == "v6.1.1"
assert cfg["IDF_TARGET"] == "esp32" and cfg["XTAL_FREQ"] == 40
assert cfg["ESP_REV_MIN_FULL"] == 100 and cfg["XTAL_FREQ_40"]
print("PASS ESP32 revision 1.0 minimum, fixed 40 MHz crystal")
for key in ("AURA_BENCH_APPROVED", "ESP_WIFI_SOFTAP_SUPPORT", "ESP_WIFI_NVS_ENABLED",
            "ESP_PHY_CALIBRATION_AND_DATA_STORAGE", "ESP_WIFI_CSI_ENABLED", "SPIRAM",
            "PM_ENABLE", "ESP_PHY_ENABLE_CERT_TEST", "ESP_PHY_DEBUG"):
    assert not cfg.get(key), key
for key in ("FREERTOS_UNICORE", "BT_CONTROLLER_ONLY", "BTDM_CTRL_MODE_BLE_ONLY",
            "ESP_CONSOLE_NONE", "ESP_COREDUMP_ENABLE_TO_NONE", "ESPTOOLPY_FLASHSIZE_4MB"):
    assert cfg[key], key
assert cfg["AURA_BENCH_APPROVED"] is False
binary = (build/desc["app_bin"]).read_bytes()
elf = build/desc["app_elf"]
assert check_elf(elf.read_bytes(),"esp32") == 65536
print("PASS ESP32 IDF 6.1.1 gate closed, 65536 bytes reserved, both aliases clear")
print("Image bytes",len(binary),"SHA256",hashlib.sha256(binary).hexdigest())
with elf.open("rb") as f:
    e = ELFFile(f)
    symbols = {s.name:s for s in e.get_section_by_name(".symtab").iter_symbols()
               if s["st_shndx"] != "SHN_UNDEF"}
    for key in ("aura_start","aura_next","aura_stop","aura_report","aura_request_stop",
                "burst","spectrum_process","spectrum_tile","aura_next_band","bank_safe","board_authorized","phy_get_modem_flag",
                "esp_bt_controller_get_status","esp_wifi_get_mode","esp_wifi_set_channel"):
        assert symbols[key]["st_size"] > 0, key
    for name in ("scratch","cosine","bench","report"):
        print(name, symbols[name]["st_size"], hex(symbols[name]["st_value"]))
    for key, address in {"rom_pbus_workmode":0x4000446c, "rom_pbus_xpd_tx_off":0x40004590,
                         "rom_pbus_xpd_rx_on":0x4000453c, "rom_set_rxclk_en":0x40003594}.items():
        assert symbols[key]["st_value"] == address
    print("PASS capture, DSP, observers, public API and four ROM bindings linked")
    for section in e.iter_sections():
        if section["sh_flags"] & 2 and section.name.startswith((".dram",".iram")) and section.data_size:
            print(section.name, section.data_size)

romdir = Path("D:/SimpleGo/espressif/tools/esp-rom-elfs/20260528")
for rev in ("0","300"):
    with (romdir/f"esp32_rev{rev}_rom.elf").open("rb") as f:
        text = ELFFile(f).get_section_by_name(".text")
        offset = text["sh_addr"]
        code = text.data()[0x4000355c-offset:0x400035ba-offset]
        assert hashlib.sha256(code).hexdigest()=="49659522e534c71810bcfde0702f02bc2be32ed9451b0a7e0fabf582f649f7b6"
print("PASS reviewed RX clock code and constants in both local ROM ELFs")
allowed = set("""
aura_next aura_report aura_start aura_stop aura_crc32 spectrum_shutdown bank_safe board_authorized burst cancelled
esp_chip_info esp_clk_xtal_freq aura_next_band spectrum_tile
cosf esp_bt_controller_get_status esp_event_loop_create_default esp_event_loop_delete_default
esp_rom_delay_us esp_timer_get_time esp_wifi_deinit esp_wifi_get_channel esp_wifi_get_mode
esp_wifi_get_promiscuous esp_wifi_get_promiscuous_filter esp_wifi_init esp_wifi_set_channel
esp_wifi_set_mode esp_wifi_set_promiscuous esp_wifi_set_promiscuous_filter esp_wifi_set_ps
esp_wifi_set_storage esp_wifi_start esp_wifi_stop g_wifi_default_wpa_crypto_funcs g_wifi_osi_funcs
heap_caps_get_free_size heap_caps_get_largest_free_block heap_caps_get_minimum_free_size
heap_caps_walk_all memcpy memset phy_get_modem_flag rom_pbus_workmode rom_pbus_xpd_rx_on
rom_pbus_xpd_tx_off rom_set_rxclk_en spectrum_init spectrum_process sqrtf uxTaskGetStackHighWaterMark
vPortExitCritical vTaskDelay xPortEnterCriticalTimeout xTaskGetCurrentTaskHandle
""".split())
obj = build/"esp-idf/main/CMakeFiles/__idf_main.dir"
files = list(obj.glob("*.obj"))
assert len(files)==4
imports = set()
stack = {}
for path in files:
    with path.open("rb") as f:
        imports.update(s.name for s in ELFFile(f).get_section_by_name(".symtab").iter_symbols()
                       if s.name and s["st_shndx"] == "SHN_UNDEF")
    for line in path.with_suffix(".su").read_text().splitlines():
        func, size, kind = line.split("\t")
        assert kind=="static"
        stack[func.split(":")[-1]] = int(size)
assert imports <= allowed, imports-allowed
print("PASS application object imports only, no TX, scan, connect, packet callback or data output API")
print("Stack bytes, individual GCC frames only",stack)
print("Main task configured bytes",cfg["ESP_MAIN_TASK_STACK_SIZE"])
print("No runtime heap, stack, timing, radio or emission measurements.")
