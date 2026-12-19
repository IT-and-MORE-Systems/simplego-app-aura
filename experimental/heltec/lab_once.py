# SPDX-License-Identifier: AGPL-3.0-only
"""Lab-board single-run controller. A spent grant permits recovery only."""
from lab_backup import PATH
from ch13_lab import ROOT, dpapi, require, View, measure, assess
from cryptography.hazmat.primitives import serialization as ser, hashes
from cryptography.hazmat.primitives.asymmetric import ec, utils
from esptool.reset import HardReset
import time, json, os

LAB = ROOT/"lab13"
BUILD = LAB/"build"
SPENT = LAB/"consumed"
LOG = PATH.with_suffix(".json")


def load_grant(diagnostic=False):
    require(not SPENT.exists() and not LOG.exists(), "Experiment already attempted")
    private = ser.load_der_private_key(dpapi((LAB/("diag.dpapi" if diagnostic else "one.dpapi")).read_bytes(),True),None)
    pub = private.public_key().public_bytes(ser.Encoding.X962,ser.PublicFormat.UncompressedPoint)
    require("{"+",".join(map(str,pub))+"}" in (LAB/("main/diag_pub.h" if diagnostic else "main/grant_pub.h")).read_text(),
            "Invalid lab credential")
    return private


def receive(stub, view, private, diagnostic=False):
    port = stub._port
    port.baudrate = 115200
    port.timeout = .3
    port.write_timeout = .25
    port.reset_input_buffer()
    HardReset(port)()
    deadline = time.monotonic()+6
    seen = b""
    while time.monotonic()<deadline and len(seen)<4096:
        seen += port.read(1)
        if seen.endswith(b"AURA13DE"):
            break
    require(seen.endswith(b"AURA13DE"), "Lab application did not request authorization")
    port.timeout = 2
    nonce = port.read(32)
    require(len(nonce)==32 and len(set(nonce))>8, "Invalid challenge")
    signed = private.sign(b"AURA13DE"+nonce,ec.ECDSA(hashes.SHA256()))
    r,s = utils.decode_dss_signature(signed)
    require(port.write(r.to_bytes(32,"big")+s.to_bytes(32,"big"))==64, "Grant interrupted")
    print("One challenge signed. Awaiting live data.",flush=True)
    if diagnostic:
        from begin13 import startup
        from live_ch13 import collect_frames
        with LOG.with_suffix(".startup").open("x", encoding="ascii") as log:
            log.write(repr(seen[:-8])+"\n")
            startup(port,log)
        rows=collect_frames(view,port)
    else:
        rows = measure(view,port)
    result = assess(rows)
    with LOG.open("x", encoding="utf-8") as out:
        json.dump(dict(rows_us_db_bins_q6=rows, emission="unverified",cleanup=True, **result),out)
    view.trial_waterfall.write(str(LOG.with_suffix(".png")),format="png")
    print("CLEAN13",result,flush=True)
    view.root.destroy()


def consume(digest):
    with SPENT.open("x") as f:
        f.write(digest)
        f.flush()
        os.fsync(f.fileno())
