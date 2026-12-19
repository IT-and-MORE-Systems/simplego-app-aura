# SPDX-License-Identifier: AGPL-3.0-only
"""Check the local locked RX ELF against its Xtensa disassembly. No device I/O."""
import hashlib
import json
from pathlib import Path
import re
import struct
from elftools.elf.elffile import ELFFile

if not __debug__:
    raise SystemExit("PHY checks require Python assertions")

root=Path(__file__).resolve().parents[1]
rx=root/"build-rx40"
config=json.loads((rx/"config/sdkconfig.json").read_text())
assert config["IDF_TARGET"]=="esp32" and config["AURA_BENCH_APPROVED"] is False
assert not config["ESP_PHY_CALIBRATION_AND_DATA_STORAGE"]
assert config["XTAL_FREQ"]==40 and config["ESP_REV_MIN_FULL"]==100
elf=rx/"aura_heltec.elf"
print("Receiver ELF SHA256",hashlib.sha256(elf.read_bytes()).hexdigest())
with elf.open("rb") as f:
    e=ELFFile(f)
    segments=[(p["p_vaddr"],p.data()) for p in e.iter_segments() if p["p_type"]=="PT_LOAD"]
    defined={s.name:s for s in e.get_section_by_name(".symtab").iter_symbols()
             if isinstance(s["st_shndx"],int)}
    for key in ("s_is_phy_calibrated","re_entry","g_phyFuns"):
        symbol=defined[key]
        sec=e.get_section(symbol["st_shndx"])
        assert sec.name==".dram0.bss" and sec["sh_type"]=="SHT_NOBITS"
        assert symbol["st_size"]==(4 if key=="g_phyFuns" else 1)
        print("Zero-initialized storage at boot",key,hex(symbol["st_value"]))
    init=defined["phy_init_data"]
    assert init["st_value"] and e.get_section(init["st_shndx"]).name==".flash.rodata"
    symbols={s.name:s["st_value"] for s in e.get_section_by_name(".symtab").iter_symbols()
             if s["st_shndx"]!="SHN_UNDEF" and s["st_info"]["type"]=="STT_FUNC"}
asm=(rx/"receiver-asm.txt").read_text()
parts=re.split(r"(?m)^([a-f0-9]+) <([^>]+)>:\n",asm)
funcs={name:(int(addr,16),body) for addr,name,body in zip(parts[1::3],parts[2::3],parts[3::3])}
edges={
 "esp_wifi_init":["esp_wifi_init_internal","esp_phy_modem_init"],
 "esp_wifi_start":["ieee80211_ioctl"],
 "esp_wifi_set_promiscuous":["ieee80211_ioctl"],
 "esp_wifi_set_channel":["ieee80211_ioctl"],
 "esp_phy_enable_wrapper":["esp_phy_enable"],
 "esp_phy_enable":["esp_phy_load_cal_and_init","phy_wakeup_init"],
 "phy_wakeup_init":["phy_reg_init","set_chan_reg","phy_i2c_init"],
 "esp_phy_load_cal_and_init":["register_chipv7_phy"],
 "register_chipv7_phy":["rf_init","bb_init","register_chipv7_phy_init_param"],
 "bb_init":["tx_pwctrl_init","txiq_cal_init","force_txrxoff"],
 "tx_pwctrl_init":["tx_pwctrl_init_cal"],
 "tx_pwctrl_init_cal":["ram_rfcal_pwrctrl"],
 "txiq_cal_init":["rfcal_txiq"],
 "tx_pwctrl_background":["tx_pwctrl_cal","wifi_track_pll_cap"],
 "tx_pwctrl_cal":["tsens_code_read","tx_gain_table_set"],
 "wifi_track_pll_cap":["pll_correct_dcap"],
 "esp_phy_disable":["phy_close_rf"]
}
print("PASS locked profile. Selected direct call sites, not evidence of execution.")
for name,targets in edges.items():
    addr,body=funcs[name]
    assert addr==symbols[name],name
    calls=set(re.findall(r"call\d+\s+[a-f0-9]+ <([^>]+)>",body))
    assert set(targets)<=calls,(name,calls)
    print(hex(addr),name,"->",", ".join(targets))
body=funcs["esp_phy_load_cal_and_init"][1]
assert re.search(r"movi(?:\.n)?\s+a12,\s*2\n[^\n]*\n[^\n]*call8\s+\w+ <register_chipv7_phy>",body)
print("PASS third argument = 2 (PHY_RF_CAL_FULL)")
for name,target in [("phy_get_romfunc_addr","ram_restart_cal"),("phy_get_romfunc_addr","ram_start_tx_tone"),
                    ("lmacProcessTxComplete","tx_pwctrl_background")]:
    hits=[k for k,(_,s) in funcs.items() if re.search(r"l32r.*\("+format(symbols[target],"x")+" <"+target+r">\)",s)]
    assert name in hits,target
    print("Literal reference",",".join(hits),"->",target)
def trace(name, patterns):
    """Match ordered instruction sites and check the listing bytes against this ELF."""
    address,body=funcs[name]
    assert symbols[name]==address
    cursor=0
    for pattern in patterns:
        found=re.search(r"^([0-9a-f]{8}):\s+([0-9a-f]{4,6})\s+("+pattern+r".*)$",body[cursor:],re.M)
        assert found,(name,pattern)
        pc=int(found[1],16)
        instruction=bytes.fromhex(found[2])[::-1]
        assert address<=pc and pc+len(instruction)<=address+defined[name]["st_size"],name
        assert any(base<=pc and image[pc-base:pc-base+len(instruction)]==instruction
                   for base,image in segments)
        # Check the literal itself as well as the instruction that fetches it.
        literal=re.match(r"l32r\s+\w+, ([0-9a-f]+).* \(([0-9a-f]+) <(\w+)>\)",found[3])
        if literal:
            at,value=int(literal[1],16),int(literal[2],16)
            # Xtensa L32R with PC-relative negative displacement on this image.
            word=int(found[2],16)
            assert (word&15)==1 and at==((pc+3)&~3)+4*((word>>8)-65536),literal[3]
            assert value==defined[literal[3]]["st_value"],literal[3]
            assert any(base<=at and image[at-base:at-base+4]==struct.pack("<I",value)
                       for base,image in segments),literal[3]
        direct=re.match(r"call8\s+([0-9a-f]+) <(\w+)>",found[3])
        if direct:
            word=int(found[2],16)
            displacement=(word>>6)-(262144 if word&0x800000 else 0)
            assert (word&63)==0x25
            assert (pc&~3)+4+4*displacement==int(direct[1],16)==symbols[direct[2]],direct[2]
        print(name,hex(pc)," ".join(found[3].split()))
        cursor+=found.end()

trace("board_authorized",[r"entry\s",r"movi.n\s+a2, 0",r"retw.n"])
trace("esp_phy_load_cal_and_init",[r"l32r\s+a10,.*<phy_init_data>",r"movi.n\s+a12, 2$",
                                  r"call8.*<register_chipv7_phy>"])
trace("register_chipv7_phy",[r"beqz.n\s+a2, .*<register_chipv7_phy\+0x19>",
                              r"l32r\s+a5,.*<re_entry>",r"l8ui\s+a6, a5, 0",
                              r"bnei\s+a6, 1, .*<register_chipv7_phy\+0x20>",
                              r"call8.*<phy_wakeup_init>",r"retw.n",
                              r"call8.*<phy_get_romfunc_addr>",r"call8.*<reset_rf_dig>",
                              r"call8.*<phy_rfcal_data_check>",r"call8.*<rf_init>",r"call8.*<bb_init>",
                              r"movi.n\s+a3, 1$",r"s8i\s+a3, a5, 0$",r"call8.*<phy_en_hw_set_freq>"])
vendor=funcs["register_chipv7_phy"][1]
between=vendor.split("<re_entry>)",1)[1].split("s8i\ta3, a5, 0",1)[0]
assert not re.search(r":\s+[a-f0-9]+\s+\S+\s+a5,",between)
print("PASS separate vendor wake shortcut and IDF calibrated flag. BSS is not evidence of live state.")
assert not re.search(r"\bcall",funcs["board_authorized"][1])
trace("esp_phy_enable",[r"call8.*<phy_get_modem_flag>",r"bnez\s+a10, .*<esp_phy_enable\+0x86>",
                        r"l32r.*<s_is_phy_calibrated>",r"bnez\s+a8, .*<esp_phy_enable\+0x6c>",
                        r"call8.*<esp_phy_load_cal_and_init>",r"l32r.*<s_is_phy_calibrated>",
                        r"movi.n\s+a8, 1",r"s8i\s+a8, a9, 0",r"j\s+.*<esp_phy_enable\+0x6f>",
                        r"call8.*<phy_wakeup_init>",r"call8.*<phy_set_modem_flag>"])
trace("esp_phy_disable",[r"call8.*<phy_get_modem_flag>",r"call8.*<phy_clr_modem_flag>",
                         r"bne\s+a7, a2, .*<esp_phy_disable\+0x27>",r"call8.*<phy_close_rf>",
                         r"call8.*<phy_wait_freq_hw_hop_done>",r"call8.*<wifi_bt_common_module_disable>"])
assert "s_is_phy_calibrated" not in funcs["esp_phy_disable"][1]
print("PASS last owner closes RF. No direct calibration flag reference in esp_phy_disable.")
trace("bb_init",[r"call8.*<tx_pwctrl_init>",r"call8.*<txiq_cal_init>",r"call8.*<force_txrxoff>"])
trace("txiq_cal_init",[r"bnez.*<txiq_cal_init",r"call8.*<rfcal_txiq>"])
for caller in ("rfcal_txiq","tx_cap_init","tx_pwctrl_init"):
    trace(caller,[r"call8.*<txcal_debuge_mode>"])
trace("txcal_debuge_mode",[r"l32r.*<g_phyFuns>",r"l32i\s+a4, a4, 192",r"callx8\s+a4",
                            r"l32i\s+a2, a8, 216",r"callx8\s+a2"])
trace("ram_pbus_xpd_tx_on",[r"l32r.*<g_phyFuns>",r"l32i\s+a8, a5, 184",r"callx8\s+a8"])
trace("phy_close_rf",[r"call8.*<disable_wifi_agc>",r"l32r.*<g_phyFuns>",
                      r"l32i\s+a3, a3, 192",r"callx8\s+a3",r"l32i\s+a3, a3, 184",
                      r"callx8\s+a3",r"l32i\s+a2, a2, 196",r"callx8\s+a2"])
trace("ram_pbus_debugmode",[r"l32r.*<g_phyFuns>",r"l32i\s+a8, a8, 172",r"callx8\s+a8"])
trace("rfcal_txiq",[r"l32r.*<g_phyFuns>",r"l32i\s+a4, a8, 40",r"callx8\s+a4",
                    r"l32i\s+a8, a8, 68",r"callx8\s+a8",
                    r"l32i\s+a8, a8, 0x134",r"callx8\s+a8"])
# Check factory table defaults separately from the mutable RAM dispatch table.
# Neither ROM reference is a runtime dump from the revision 1.0 board.
romdir=Path("D:/SimpleGo/espressif/tools/esp-rom-elfs/20260528")
for revision in ("0","300"):
    with (romdir/f"esp32_rev{revision}_rom.elf").open("rb") as stream:
        rom=ELFFile(stream)
        table=rom.get_section_by_name(".data_phyrom")
        raw=table.data()
        offset=struct.unpack_from("<I",raw)[0]-table["sh_addr"]
        assert offset==4
        names={s["st_value"]:s.name for s in rom.get_section_by_name(".symtab").iter_symbols()}
        for slot,expected in [(40,"rom_loopback_mode_en"), (68,"rom_start_tx_tone_step"),
                              (308,"rom_txtone_linear_pwr"), (196,"rom_pbus_workmode"),
                              (152,"rom_i2c_readReg"), (120,"rom_noise_floor_auto_set"),
                              (160,"rom_i2c_writeReg"), (168,"rom_i2c_writeReg_Mask"),
                              (244,"rom_set_channel_freq")]:
            addr=struct.unpack_from("<I",raw,offset+slot)[0]
            assert names[addr]==expected
            print("ROM reference",revision,"slot",slot,hex(addr),expected)
            if slot==68:
                # Reviewed 0x400035d0..0x400036ad including both branches.
                # Direct stores and a return, no call into the slot 72 helper.
                text=rom.get_section_by_name(".text")
                start=addr-text["sh_addr"]
                code=text.data()[start:start+222]
                digest=hashlib.sha256(code).hexdigest()
                assert addr==0x400035d0 and digest=="391db61b691e7fb490c0ae049796ad6013c5ec1604edb921c48386e8d3a4fe00"
                print("PASS reviewed slot 68 body",digest,"no inference of radiated power")
            assert not re.search(fr"s32i(?:\.n)?\s+\w+, a10, (?:{slot}|{hex(slot)})$",
                                 funcs["phy_get_romfunc_addr"][1],re.M)
print("No direct installer overwrite found for these slots. Runtime dispatch and antenna state unknown.")
trace("phy_wakeup_init",[r"call8.*<phy_reg_init>",r"call8.*<set_chan_reg>",
                         r"l32r.*<g_phyFuns>",r"l32i\s+a2, a2, 152",r"callx8\s+a2",
                         r"l32r.*<enable_wifi_agc>",r"callx8\s+a8"])
for target,slot in [("ram_start_tx_tone","72"),("ram_restart_cal","228"),
                    ("ram_pbus_force_mode","172"),("ram_pbus_force_test","184"),
                    ("ram_pbus_debugmode","192"),("ram_pbus_xpd_tx_on","216"),
                    ("ram_tx_pwctrl_bg_init","0x1a4"),("ram_en_pwdet","0x11c"),
                    ("ram_set_txcap_reg","0x16c")]:
    trace("phy_get_romfunc_addr",[fr"l32r\s+a8,.*<{target}>",fr"s32i\s+a8, a10, {slot}\b"])
trace("phy_get_romfunc_addr",[r"l32r\s+a8,.*<ram_spur_coef_cfg>",r"s32i\s+a8, a10, 100$",
                              r"l32r\s+a11,.*<ram_set_noise_floor>",r"s32i\s+a11, a10, 132$"])
trace("phy_reg_init",[r"call8.*<tx_paon_set>",r"call8.*<mac_enable_bb>",r"l32r.*<g_phyFuns>",
                       r"l32i\s+a8, a8, 0x1a4",r"callx8\s+a8",r"l32i\s+a2, a2, 120",r"callx8\s+a2"])
trace("tx_paon_set",[r"call8.*<tx_delay_cfg>"])
trace("bb_init",[r"call8.*<force_txrxoff>",r"call8.*<chip_v7_set_chan>"])
trace("chip_v7_set_chan",[r"call8.*<chip_v7_set_chan_nomac>"])
trace("chip_v7_set_chan_nomac",[r"call8.*<disable_wifi_agc>",r"call8.*<phy_enter_critical>",
        r"call8.*<set_channel_rfpll_freq>",r"l32r.*<g_phyFuns>",r"l32i\s+a3, a3, 100",
        r"callx8\s+a3",r"call8.*<chip_v7_set_chan_misc>",r"call8.*<phy_exit_critical>",
        r"call8.*<enable_wifi_agc>"])
trace("set_channel_rfpll_freq",[r"l32r.*<g_phyFuns>",r"l32i\s+a2, a2, 244",r"callx8\s+a2"])
trace("chip_v7_set_chan_misc",[r"l32r.*<g_phyFuns>",r"l32i\s+a4, a4, 132",r"callx8\s+a4",
        r"call8.*<set_chan_rxcomp>",r"l32i\s+a3, a3, 0x16c",r"callx8\s+a3"])
trace("wifi_track_pll_cap",[r"call8.*<pll_correct_dcap>",r"l32r.*<g_phyFuns>",
                            r"l32i\s+a3, a3, 160",r"callx8\s+a3"])
trace("ram_tx_pwctrl_bg_init",[r"l32r.*<g_phyFuns>",r"l32i\s+a2, a2, 0x11c",r"callx8\s+a2"])
trace("set_chan_reg",[r"l32r.*<g_phyFuns>",r"l32i\s+a3, a3, 0x16c",r"callx8\s+a3"])
trace("lmacProcessTxComplete",[r"call8.*<pm_is_sleeping>",r"bnez",r"l32r.*<g_pp_tx_pkt_num>",
                              r"bgeui",r"l32r.*<tx_pwctrl_background>",r"callx8\s+a8"])
print("PASS linked instructions verified. Table assignments and conditional calls do not prove emissions.")
print("RF-relevant name inventory, heuristic. Includes dormant symbols. Indirect and ROM paths remain opaque.")
for name in sorted(symbols):
    if re.search(r"(?i)(tx|send_|beacon|probe|_ack|pwctrl|rfcal|calib|gain_cal|_cal$|^phy_|^esp_(wifi|phy|bt)_|pll_track|track_pll|tsens|_tone|^rom_pbus|ble_adv|nan_|wakeup_init|chanfreq|_set_chan|^coex_)",name):
        print(hex(symbols[name]),name)
