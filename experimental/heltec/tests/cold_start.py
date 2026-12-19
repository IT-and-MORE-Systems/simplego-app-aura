# SPDX-License-Identifier: AGPL-3.0-only
"""Read-only regression for the specific 6.1.1 receiver ELF's cold entry."""
from pathlib import Path
import hashlib
import re
import json
from elftools.elf.elffile import ELFFile

root=Path(__file__).resolve().parents[1]
rx=root/"build"
desc=json.loads((rx/"project_description.json").read_text())
assert desc["git_revision"]=="v6.1.1"
phy=Path(desc["idf_path"])/"components/esp_phy"
source=(phy/"src/phy_init.c").read_text(encoding="utf-8")
header=(phy/"include/esp_phy_init.h").read_text(encoding="utf-8")
assert re.search(r"PHY_RF_CAL_NONE\s*=\s*0x00000001",header)
assert re.search(r"PHY_RF_CAL_FULL\s*=\s*0x00000002",header)
assert re.search(r"if \(err != ESP_OK\) \{[^}]+calibration_mode = PHY_RF_CAL_FULL;",source)
assert re.search(r"#else\s+register_chipv7_phy\(init_data, cal_data, PHY_RF_CAL_FULL\);",source)
assert not json.loads((rx/"config/sdkconfig.json").read_text())["ESP_PHY_CALIBRATION_AND_DATA_STORAGE"]
elf=rx/desc["app_elf"]
identity=hashlib.sha256(elf.read_bytes()).hexdigest()
print("ELF SHA256",identity)
assert identity=="e9f9529ded722681c78e5d6a810b8974c45f3074b883f914f62eb41dab016666"
asm=(root/"receiver-asm.txt").read_text()
instructions={}
with elf.open("rb") as stream:
    e=ELFFile(stream)
    text=e.get_section_by_name(".flash.text")
    raw=text.data()
    for line in asm.splitlines():
        m=re.match(r"^([0-9a-f]{8}):\s+([0-9a-f]{4,6})\s+(.+)$",line)
        if not m: continue
        address=int(m[1],16)
        p=address-text["sh_addr"]
        if not 0<=p<len(raw) or len(m[2])%2: continue
        instructions[m[1]]=(raw[p:p+len(m[2])//2], bytes.fromhex(m[2])[::-1],
                             " ".join(m[3].split()))


def check(addr, pattern):
    actual,listing,s=instructions[addr]
    assert actual==listing and re.fullmatch(pattern,s),(addr,s)
    print(addr,s)


# This path checks the vendor fallback independently of the SDK's NVS check.
check("400d9d17",r"movi.n a12, 2")
check("400d9d1b",r"call8 .* <register_chipv7_phy>")
check("400eed4e",r"extui a4, a4, 0, 8")
check("400eeda7",r"movi.n a10, 1")
check("400eeda9",r"call8 .* <phy_rfcal_data_check>")
check("4011ef5e",r"sub a4, a13, a4")
check("4011ef65",r"movnez a2, a3, a4")
check("400eedac",r"mov.n a6, a10")
check("400eedb0",r"bltui a4, 2, 400eedb5 .*")
check("400eedbe",r"movnez a9, a10, a6")
check("400eedc1",r"and a9, a7, a9")
check("400eedc7",r"beq a9, a8, 400eedcd .*")
check("400eedca",r"j 400eef78 .*")
check("400eef7a",r"movi.n a4, 2")
print("Cold path, calibration-data check mismatch promotes mode 0 or 1 to 2.")
check("400eee41",r"call8 .* <rf_cal_data_recovery>")
check("400eee74",r"call8 .* <rf_init>")
check("400eee77",r"call8 .* <bb_init>")
check("400ee06a",r"call8 .* <tx_pwctrl_init>")
check("400ee06d",r"call8 .* <txiq_cal_init>")
check("400ee0a5",r"call8 .* <force_txrxoff>")
check("400f1121",r"bnez a10, 400f1194 .*")
check("400ede7a",r"bnez a2, 400edf42 .*")
print("TX calibration helpers precede force_txrxoff. Both have state-dependent branches.")
print("Static evidence only. No path is approved for physical reception.")
