# SPDX-License-Identifier: AGPL-3.0-only
"""Cross-check a completed session against its pinned image and export per-cycle data."""
import csv
import hashlib
import json
from pathlib import Path
import statistics
import sys

project=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(project))
import run_com16 as runner

session=project/"results"/"com16-ram-ab6a7fd4e1a31e0c.json"
record=json.loads(session.read_text())
assert record["port"]==runner.PORT=="COM16" and record["passed"] and record["stage"]=="complete"
assert record["image"]==runner.PIN==hashlib.sha256((project/"build-dsp/aura_dsp.bin").read_bytes()).hexdigest()
chip=record["chip"]
assert chip["verified"] and chip["target"]=="esp32" and int(chip["magic"],16)==0xf01d83
assert chip["crystal_mhz"]==40 and chip["revision"]==100
rows=record["rows"]
assert len(rows)==40
times=[]
last=0
for i,r in enumerate(rows):
    assert i==r["cycle"] and r["status"]==0 and r["checks"]==63
    assert r["before"]==r["after"]==rows[0]["before"]
    assert r["largest_before"]==r["largest_after"]==rows[0]["largest_before"]
    assert r["minimum"]<=r["active"]<=r["before"]-16384
    d=[r[f"dsp{k}_us"] for k in range(3)]
    assert sum(d)+r["start_us"]+r["generate_us"]+r["stop_us"]<=r["cycle_us"]
    times.extend(d)
    for k in range(3):
        t=r[f"tile{k}_start_us"]
        assert t>=last
        last=t+d[k]
s=record["summary"]
assert s["frames"]==len(times)==120 and s["cycles"]==40
assert s["dsp_us"]["median"]==statistics.median(times)
assert s["dsp_us"]["p95"]==sorted(times)[113]
assert s["dsp_frames_s"]==120000000/sum(times)
assert s["cycle_frames_s"]==120000000/sum(r["cycle_us"] for r in rows)
assert s["host_frames_s"]==120/s["host_elapsed_s"]
assert s["stack_peak_used_bytes"]==8192-min(r["stack_free"] for r in rows)
with session.with_suffix(".csv").open("w",encoding="utf-8",newline="") as out:
    table=csv.DictWriter(out,fieldnames=rows[0].keys())
    table.writeheader()
    table.writerows(rows)
print("PASS",session.name,"SHA-256",hashlib.sha256(session.read_bytes()).hexdigest())
print("40 cycles, 120 frames, 480 FFT windows, 491520 complex pairs, 15360 checked bins")
print("Device DSP time, us",sum(times),"cycle time, us",sum(r["cycle_us"] for r in rows))
print("Restored heap and largest block in all 40 cycles. No additional device access.")
