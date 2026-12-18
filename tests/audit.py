# SPDX-License-Identifier: AGPL-3.0-only
"""Compare the release ELFs and, when provided, equal-config prior C6 builds."""
import argparse,hashlib,json
from pathlib import Path
from elftools.elf.elffile import ELFFile

if not __debug__:
    raise RuntimeError("Enable assertions")
root=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser()
parser.add_argument("c6",type=Path)
parser.add_argument("p4",type=Path)
parser.add_argument("--base",type=Path)
parser.add_argument("--previous",type=Path)
args=parser.parse_args()
def inspect(folder,target,current=True):
    print(folder.name)
    meta=json.loads((folder/"project_description.json").read_text())
    cfg=json.loads((folder/"config/sdkconfig.json").read_text())
    assert meta["target"]==target and meta["git_revision"]=="v6.1.1"
    assert not cfg.get("ESP_HOSTED_AUTO_CALL_INIT_BEFORE_APP_MAIN")
    loc=dict(zip(meta["build_components"],meta["build_component_paths"]))
    vendor=Path(loc["esp_hosted"]).resolve()
    assert "version: 3.1.0" in (vendor/"idf_component.yml").read_text().splitlines()
    if current:
        assert vendor==root/"dependencies/esp_hosted"
        assert Path(loc["secure"]).resolve()==root/"modules/secure"
        commands=json.loads((folder/"compile_commands.json").read_text())
        if target=="esp32c6":
            module=[c for c in commands if Path(c["file"]).resolve()==root/"modules/aura_c6/module.c"]
            assert len(module)==1
            for flag in ("AURA_C6_SINGLE_BANK","AURA_C6_CP_LINK_TEST","AURA_C6_SYNTHETIC_ONLY"):
                assert "-D"+flag+"=1" in module[0]["command"]
            assert "AURA_RX_QUALIFIED_C6" not in module[0]["command"]
            assert not any(Path(c["file"]).name=="aura_rx_c6.c" for c in commands)
    for name in ("app_bin","app_elf"):
        f=folder/meta[name]
        print(f.name,f.stat().st_size,hashlib.sha256(f.read_bytes()).hexdigest())
    with f.open("rb") as h:
        elf=ELFFile(h)
        assert elf.elfclass==32 and elf.header["e_machine"]=="EM_RISCV"
        syms={s.name:s["st_size"] for s in elf.get_section_by_name(".symtab").iter_symbols()
              if s["st_shndx"]!="SHN_UNDEF"}
        def require(names):
            for name in names.split():
                assert syms.get(name),name
        if target=="esp32p4":
            require("""aura_live_start_secure aura_live_tick aura_live_stop aus_receive
                eh_host_peer_data_register eh_host_peer_data_send eh_host_feat_rpc_ext_v2_pack
                eh_host_feat_rpc_ext_v2_decode eh_host_port_sdio_init sgsa_feed_aur1
                psa_mac_verify psa_mac_compute psa_aead_encrypt psa_aead_decrypt""")
            assert not {"sgsa_feed","aura_live_peer_receive_block","aura_fft_tile"} & syms.keys()
            print("PASS authenticated P4 Hosted consumer, no legacy raw path")
            return
        for key in """FREERTOS_UNICORE ESP_HOSTED_CP_RPC_V2 ESP_HOSTED_CP_FEAT_PEER_DATA_READY
              ESP_HOSTED_CP_FEAT_PEER_DATA_AUTO_INIT ESP_HOSTED_CP_FEAT_WIFI_READY
              ESP_HOSTED_CP_FEAT_BT_READY ESP_WIFI_ENABLED BT_CONTROLLER_ENABLED
              ESP_HOSTED_CP_FEAT_BT_HCI_VHCI EH_TRANSPORT_CP_SDIO""".split():
            assert cfg.get(key),key
        assert not cfg.get("IEEE802154_ENABLED") and not cfg.get("ESP_HOSTED_CP_AUTO_START_BT_ON_HOSTED_INIT")
        require("""eh_cp_init eh_cp_feat_wifi_init eh_cp_feat_bt_init process_hci_rx_pkt
            eh_cp_feat_rpc_ext_v2_init req_custom_rpc_handler eh_cp_feat_peer_data_dispatch
            eh_cp_feat_peer_data_register_send_fn peer_data_rpc_send rpc_evt_custom_rpc""")
        reserved=0x40840000
        assert reserved+131072==0x40860000
        sections={}
        end=0
        for sec in elf.iter_sections():
            a,n=sec["sh_addr"],sec["sh_size"]
            if sec["sh_flags"]&2 and n:
                sections[sec.name]=n
                assert a+n<=reserved or a>=reserved+131072,(sec.name,hex(a),n)
                if 0x40800000<=a<reserved:end=max(end,a+n)
        for seg in elf.iter_segments():
            if seg["p_type"]=="PT_LOAD":
                a,n=seg["p_vaddr"],seg["p_memsz"]
                assert a+n<=reserved or a>=reserved+131072,(hex(a),n)
        sizes={"binary":(folder/meta["app_bin"]).stat().st_size,
               "DIRAM":sum(sections.get(i,0) for i in [".iram0.text",".dram0.data",".dram0.bss"]),
               "IRAM_data":sections.get(".iram0.data",0),"BSS":sections[".dram0.bss"]}
        print(sizes,"static end",hex(end),"distance to bank",reserved-end)
        if not current:return cfg,sizes
        require("""aura_cp_install aura_cp_begin aura_cp_cancel aura_cp_reap aura_cp_metrics
             aura_lease_start aura_lease_run aura_lease_tick aura_lease_service aura_lease_cancel
             aura_lease_budget aura_cp_trip
             aura_cp_task_bytes ingress control_loop sender_loop xTaskCreateStaticPinnedToCore
             vTaskDelete eTaskGetState aura_bank_init aura_bank_lease aura_bank_access aura_bank_release
             eh_cp_feat_peer_data_register_callback eh_cp_feat_peer_data_send
             aus_respond aus_source_start aus_source_stop aura_c6_start_checked aura_c6_synthetic
             spectrum_tile psa_mac_verify psa_mac_compute""")
        assert not {"aura_rx_capture","aura_c6_start_owned","aura_c6_start"} & syms.keys()
        dt={}
        for cu in elf.get_dwarf_info().iter_CUs():
            if not cu.get_top_DIE().attributes["DW_AT_name"].value.endswith(b"aura_cp_endpoint.c"):continue
            for die in cu.iter_DIEs():
                attr=die.attributes.get("DW_AT_name")
                if not attr or attr.value not in (b"task_block_t",b"StaticTask_t"):continue
                if die.tag=="DW_TAG_typedef":die=die.get_DIE_from_attribute("DW_AT_type")
                size=die.attributes.get("DW_AT_byte_size")
                if size:dt[attr.value.decode()]=size.value
        print("DWARF",dt)
        tasks=dt["task_block_t"]
        assert tasks>=6144+4096+2*dt["StaticTask_t"]+64+356
        print("C6 grants idle=0 active=",tasks+131072+10756,"draining=",tasks,"reaped=0")
    objs=list((folder/"esp-idf/cp_endpoint").rglob("aura_cp_endpoint.c.obj"))
    assert len(objs)==1
    with objs[0].open("rb") as h:
        rows=list(ELFFile(h).get_section_by_name(".symtab").iter_symbols())
        imports={s.name for s in rows if s["st_shndx"]=="SHN_UNDEF"}
        assert not imports & {"malloc","free","calloc","eh_cp_feat_peer_data_deinit","esp_wifi_start"}
        assert {"vTaskDelete","eTaskGetState","eh_cp_feat_peer_data_register_callback"}<=imports
        data={s.name:s["st_size"] for s in rows if s["st_info"]["type"]=="STT_OBJECT" and s["st_size"]}
        print("permanent endpoint objects",data)
        assert sum(data.values())<1500
    frames={}
    lease_objects=list((folder/"esp-idf/cp_endpoint").rglob("aura_lease.c.obj"))
    assert len(lease_objects)==1
    with lease_objects[0].open("rb") as h:
        rows=list(ELFFile(h).get_section_by_name(".symtab").iter_symbols())
        refs={s.name for s in rows if s["st_shndx"]=="SHN_UNDEF"}
        assert not any(name.startswith(("esp_bt","esp_wifi","eh_cp","sdio","esp_restart")) for name in refs)
        assert {"aura_cp_trip","aura_cp_reap","vTaskDelay"}<=refs
        print("lease objects",{s.name:s["st_size"] for s in rows if s["st_info"]["type"]=="STT_OBJECT" and s["st_size"]})
        print("PASS independent watchdog without direct radio or SDIO calls")
    for comp in ("cp_endpoint","aura_c6","secure"):
        for su in (folder/"esp-idf"/comp).rglob("*.su"):
            for line in su.read_text().splitlines():
                loc,n,kind=line.split("\t")
                assert kind=="static",line
                frames[loc.split(":")[-1]]=int(n)
    print("GCC frames",{k:v for k,v in frames.items() if k.startswith(("aura_cp_","aura_lease_")) or k in (
        "control_loop","sender_loop","ingress","aus_respond","aura_c6_result","spectrum_tile")})
    return cfg,sizes

inspect(args.p4,"esp32p4")
config,sizes=inspect(args.c6,"esp32c6")
for old in [args.base,args.previous]:
    if old:
        cfg,prior=inspect(old,"esp32c6",False)
        changed={k for k in cfg.keys()|config.keys() if cfg.get(k)!=config.get(k)}
        print("configuration differences",changed)
        assert not changed
        delta={k:sizes[k]-prior[k] for k in sizes}
        print("new minus",old.name,delta)
        if old==args.base:assert delta["DIRAM"]+delta["IRAM_data"]<1500
print("PASS static clearance and link audit. Runtime ownership still requires the broker.")
