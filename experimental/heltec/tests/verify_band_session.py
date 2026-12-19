# SPDX-License-Identifier: AGPL-3.0-only
"""Reconcile a recorded six-tile session without importing a serial driver."""
import csv
import hashlib
import json
import math
import re
import sys
from pathlib import Path

root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root))
import run_band_com16 as band


def verify(session):
    check=band.require
    check(re.fullmatch("[0-9a-f]{16}",session),"invalid session")
    base=root/"results"/("com16-band-"+session)
    record=json.loads(base.with_suffix(".json").read_text())
    check(record["session"]==session and record["passed"] and record["stage"]=="complete"
          and record["port"]==band.PORT and record["image"]==band.PIN,"session mismatch")
    chip=record["chip"]
    check(chip["verified"] and chip["revision"]==100 and chip["crystal_mhz"]==40
          and chip["target"]=="esp32" and chip["magic"]=="0xf01d83","chip mismatch")
    stream=base.with_suffix(".aub2").read_bytes()
    check(len(stream)==band.N*band.SIZE and hashlib.sha256(stream).hexdigest()==record["stream_sha256"],
          "stream length/hash")
    rows=record["rows"]
    with base.with_suffix(".csv").open(newline="") as fp:
        table=list(csv.DictReader(fp))
    check(len(table)==len(rows)==band.N,"row count")
    last=0
    band.prepare()
    for j,(row,stored) in enumerate(zip(rows,table)):
        check(stored=={k:str(v) for k,v in row.items()},f"CSV row {j}")
        frame=stream[j*band.SIZE:(j+1)*band.SIZE]
        measured,last,_=band.decode(frame,bytes.fromhex(session),j,last)
        check(all(row[k]==v for k,v in measured.items()),f"wire metrics {j}")
        for key in ("before","largest_before"):
            end=key.replace("before","after")
            check(row[key]==row[end]==rows[0][key],f"heap drift {j}")
    elapsed=math.fsum(r["delivery_interval_us"] for r in rows)/1e6
    check(abs(elapsed-record["summary"]["elapsed_s"])<1e-8,"time accounting")
    check(band.summary(rows,record["summary"]["elapsed_s"])==record["summary"],"summary")
    print("PASS matching stream, CSV, JSON, device counters and timing summary",session)
    print("Exact heap and largest block recovery",len(rows))
    print("DSP total us",sum(r["dsp_sweep_us"] for r in rows),
          "active total us",sum(r["cycle_us"] for r in rows))
    for suffix in (".json",".csv",".aub2"):
        path=base.with_suffix(suffix)
        print(hashlib.sha256(path.read_bytes()).hexdigest(),path.name)


if __name__=="__main__":
    verify(sys.argv[1])
