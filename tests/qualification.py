# SPDX-License-Identifier: AGPL-3.0-only
"""Cross-check the local service manifest, SDK assumptions and evidence validator."""
from pathlib import Path
import hashlib
import json
import runpy
import sys
import copy

if not __debug__:
    raise RuntimeError("Enable assertions")
root = Path(__file__).resolve().parents[1]
desc = json.loads((root/"service.json").read_text(encoding="utf-8"))
assert desc["id"]=="simplego.aura" and desc["synthetic_only"] is True
assert not any(desc[k] for k in ("physical_reception","raw_iq_export","production_ready",
                                 "persistent_c6_secret","network_access","autostart"))
for name in ("integration","security","qualification"):
    assert (root/desc[name]).is_file()
for target in ("p4","c6"):
    part=desc[target]
    header=(root/part["header"]).read_text(encoding="utf-8")
    if target=="c6":
        header+=(root/"modules/cp_endpoint/aura_boot.h").read_text(encoding="utf-8")
        header+=(root/"modules/cp_endpoint/aura_cp_endpoint.h").read_text(encoding="utf-8")
    if target=="p4":header+=(root/"modules/application/aura_app.h").read_text(encoding="utf-8")
    for value in part.values():
        if isinstance(value,str) and value.startswith("aura_"):
            assert value+"(" in header,value
assert desc["c6"]["bank"]==dict(base="0x40840000",end_exclusive="0x40860000",bytes=131072,padding=0)
assert int(desc["route"],16)==0x41555331
print("PASS service descriptor, lifecycle entry points, synthetic-only constraints")

if len(sys.argv)>1:
    bt=Path(sys.argv[1])/"components/bt/controller/esp32c6/bt.c"
    vendor=root/"dependencies/esp_hosted/coprocessor/features/eh_cp_feat_bt/src/eh_cp_feat_bt_core.c"
    for path in (bt,vendor):
        print(path.name,hashlib.sha256(path.read_bytes()).hexdigest())
    code=bt.read_text(encoding="utf-8")
    disable=code.split("esp_err_t esp_bt_controller_disable(void)\n{")[1].split("\n}")[0]
    enable=code.split("esp_err_t esp_bt_controller_enable(esp_bt_mode_t mode)\n{")[1].split("\n}")[0]
    assert "r_ble_controller_disable()" in disable and "ble_controller_status = ESP_BT_CONTROLLER_STATUS_INITED" in disable
    assert "esp_phy_enable(PHY_MODEM_BT)" in enable and "ESP_BT_CONTROLLER_STATUS_ENABLED" in enable
    assert "not implemented, return OK" in code.split("esp_err_t esp_bt_controller_mem_release(")[1].split("\n}")[0]
    assert "ESP_BT_CONTROLLER_STATUS_IDLE" in code.split("esp_err_t esp_bt_mem_release(")[1].split("\n}")[0]
    hosted=vendor.read_text(encoding="utf-8")
    assert "esp_vhci_host_register_callback(&null_cb)" in hosted and "esp_vhci_host_register_callback(&vhci_host_cb)" in hosted
    print("PASS C6 controller status transitions, PHY call, release behavior, VHCI source anchors")
    for folder in sys.argv[2:]:
        cfg=(Path(folder)/"sdkconfig").read_text(encoding="utf-8")
        for key in ("MBEDTLS_SSL_PROTO_TLS1_3","MBEDTLS_SSL_KEYING_MATERIAL_EXPORT"):
            print(folder,key,"enabled" if "CONFIG_"+key+"=y" in cfg else "not enabled")

# In-memory dummy records exercise validation only. Never write measurement data.
bench=runpy.run_path(str(root/"bench/check.py"))
check=bench["check"]
def denied(record):
    try:
        check(record)
    except ValueError:
        return
    raise AssertionError("invalid evidence accepted")
d=json.loads(bench["TEMPLATE"].read_text(encoding="utf-8"))
denied(d)
for k,v in d.items():
    if v=="":d[k]=k
d.update(scenario="cold",policy="DEACTIVATED",span_low_mhz=2390,span_high_mhz=2495,
         gaps=0,overload=False,timing_uncertainty_us=.1,fast_resolution_us=.05,
         event_count=0,unresolved=0,policy_violation=False,controls_before_after=True,
         ownership_verified=True,outcome_verified=True)
for k in d["sha256"]:d["sha256"][k]="a"*64
for k,v in d["detectors"].items():
    v.update(floor_dbm=bench["LIMITS"][k]-8,uncertainty_db=2,min_trials_per_point=100,misses=0)
check(d)
for k,v in (("gaps",1),("overload",True),("unresolved",1),("span_high_mhz",2494),
            ("timing_uncertainty_us",.11),("event_count",1),("ownership_verified",False),
            ("outcome_verified",False),("policy_violation",True),("fast_resolution_us",float("nan"))):
    denied({**d,k:v})
for det in d["detectors"]:
    for k,v in (("misses",1),("floor_dbm",-50),("min_trials_per_point",99)):
        bad=copy.deepcopy(d)
        bad["detectors"][det][k]=v
        denied(bad)
print("PASS blank template, boundary case and 19 negative checks in memory. No RF evidence created.")
