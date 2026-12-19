# SPDX-License-Identifier: AGPL-3.0-only
"""Read only. Compare clean ESP-IDF artifacts. No target execution."""
from pathlib import Path
import sys,struct,hashlib,json
from elftools.elf.elffile import ELFFile

if not __debug__:
    raise RuntimeError("Enable assertions")
root=Path(__file__).resolve().parents[1]
def inspect(folder,target,tls):
    cfg=json.loads((folder/"config/sdkconfig.json").read_text())
    project=json.loads((folder/"project_description.json").read_text())
    assert project["target"]==target and project["git_revision"]=="v6.1.1"
    assert Path(project["project_path"]).resolve()==root
    assert not cfg.get("ESP_BRINGUP_BYPASS_RANDOM_SETTING")
    assert not cfg.get("ESP_HOSTED_AUTO_CALL_INIT_BEFORE_APP_MAIN")
    assert all(bool(cfg.get(key))==tls for key in
               ["MBEDTLS_SSL_PROTO_TLS1_3","MBEDTLS_SSL_KEYING_MATERIAL_EXPORT",
                "MBEDTLS_SSL_TLS1_3_KEXM_EPHEMERAL"])
    assert not any(cfg.get(k) for k in ("MBEDTLS_SSL_EARLY_DATA","MBEDTLS_SSL_TLS1_3_KEXM_PSK",
                                        "MBEDTLS_SSL_TLS1_3_KEXM_PSK_EPHEMERAL"))
    assert [cfg["MBEDTLS_SSL_IN_CONTENT_LEN"],cfg["MBEDTLS_SSL_OUT_CONTENT_LEN"]]==[16384,4096]
    for name in ("app_bin","app_elf"):
        p=folder/project[name]
        print(folder.name,p.name,p.stat().st_size,hashlib.sha256(p.read_bytes()).hexdigest())
    with p.open("rb") as f:
        e=ELFFile(f)
        symbols={s.name:s for s in e.get_section_by_name(".symtab").iter_symbols()
                 if s["st_shndx"]!="SHN_UNDEF"}
        def address(name):return symbols[name]["st_value"]
        assert {"psa_generate_random","esp_random","esp_fill_random","mbedtls_psa_external_get_random",
                "psa_mac_compute","psa_mac_verify"}<=symbols.keys()
        assert "mbedtls_hardware_poll" not in symbols
        for k in ("aura_tls_open","aura_tls_step","aura_tls_close","aura_tls_export","aura_pipe_input",
                  "aura_pipe_take","aura_entropy_ok","mbedtls_ssl_export_keying_material","mbedtls_ssl_handshake"):
            assert (k in symbols)==tls,k
        sizes={s.name:s["sh_size"] for s in e.iter_sections() if s["sh_flags"]&2}
        metrics={"app":(folder/project["app_bin"]).stat().st_size,
                 "diram":sum(sizes.get(k,0) for k in (".iram0.text",".dram0.data",".dram0.bss")),
                 "iram_data":sizes.get(".iram0.data",0),"bss":sizes[".dram0.bss"]}
        print(metrics)
        if target=="esp32c6":
            assert {"aura_boot_decide","aura_boot_held","heap_caps_add_region","aura_lease_start",
                    "aura_cp_reap","aura_bank_lease","aura_dump_window"}<=symbols.keys()
            lo,hi=0x40840000,0x40860000
            def clear(a,n):return not n or a+n<=lo or a>=hi
            for sec in e.iter_sections():
                if sec["sh_flags"]&2:assert clear(sec["sh_addr"],sec["sh_size"]),sec.name
            for seg in e.iter_segments():
                if seg["p_type"]=="PT_LOAD":assert clear(seg["p_vaddr"],seg["p_memsz"])
            start=address("soc_reserved_memory_region_start")
            end=address("soc_reserved_memory_region_end")
            node=symbols["reserved_region_aura_level2"]
            section=e.get_section(node["st_shndx"])
            off=start-section["sh_addr"]
            raw=section.data()[off:off+end-start]
            entries=list(struct.iter_unpack("<II",raw))
            assert len(raw)==end-start and entries.count((lo,hi))==1
            assert address(node.name)==start+8*entries.index((lo,hi))
            assert all((a,b)==(lo,hi) or clear(a,b-a) for a,b in entries)
            print("PASS one exact common boot exclusion",hex(lo),hex(hi),"in IDF table. No ELF overlap")
        if tls:
            required={"aura_session_commit","aura_session_retire","aura_session_bound",
                      "aura_rng_seed","aura_rng_nonce","aura_rng_free",
                      "mbedtls_ctr_drbg_seed","mbedtls_ctr_drbg_reseed","mbedtls_ctr_drbg_random"}
            if target=="esp32p4":
                required.update("aura_app_install aura_app_startup aura_app_tick aura_app_scan aura_app_stop".split())
            assert required<=symbols.keys(),required-symbols.keys()
            types={}
            for cu in e.get_dwarf_info().iter_CUs():
                if not cu.get_top_DIE().attributes["DW_AT_name"].value.endswith((b"aura_tls.c",b"aura_session.c",b"aura_app.c")):continue
                for d in cu.iter_DIEs():
                    name=d.attributes.get("DW_AT_name")
                    if not name or name.value not in (b"at_session",b"aura_pipe_t",b"aura_rng",b"aura_grant",b"aura_app",
                         b"mbedtls_ssl_context",b"mbedtls_ssl_config"):continue
                    if d.tag=="DW_TAG_typedef":d=d.get_DIE_from_attribute("DW_AT_type")
                    if "DW_AT_byte_size" in d.attributes:
                        types[name.value.decode()]=d.attributes["DW_AT_byte_size"].value
            assert types["at_session"]>types["aura_pipe_t"]==508
            print("C6/P4 ABI",types)
            frames={}
            for su in (folder/"esp-idf").rglob("*.su"):
                if not {"mbedtls","secure","application"} & set(su.parts):continue
                for line in su.read_text().splitlines():
                    label,n,kind=line.split("\t")
                    name=label.split(":")[-1]
                    if name in symbols:frames[name]=(int(n),kind)
            print("Adapter frames",{k:v for k,v in frames.items() if k.startswith(("aura_tls","aura_rng","aura_app","aura_session"))})
            print("Largest linked crypto frames",sorted(frames.items(),key=lambda x:-x[1][0])[:6])
            assert "aura_tls_step" in frames
    return cfg,metrics

for target in ("esp32c6","esp32p4"):
    base,a=inspect(Path(sys.argv[1])/("mac_"+target),target,False)
    probe,b=inspect(Path(sys.argv[2])/("tls_"+target),target,True)
    diff={k for k in base.keys()|probe.keys() if base.get(k)!=probe.get(k)}
    assert diff and all(k.startswith("MBEDTLS_SSL_") for k in diff),diff
    print(target,"increment",{k:b[k]-a[k] for k in a})
print("PASS isolated comparison. No runtime RF or heap claim inferred.")
