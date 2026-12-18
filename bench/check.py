# SPDX-License-Identifier: AGPL-3.0-only
"""Offline review aid. Does not authorize a device, profile or campaign."""
import json
import math
import re
import sys
from pathlib import Path

TEMPLATE = Path(__file__).with_name("evidence.json")
LIMITS = {"pulse_1MHz": -80, "line_100kHz": -90, "wideband": -65}


def require(ok, label):
    if not ok:
        raise ValueError(label)


def number(n):
    return type(n) in (float, int) and math.isfinite(n)


def count(n):
    return type(n) is int and n >= 0


def check(r):
    template = json.loads(TEMPLATE.read_text(encoding="utf-8"))
    require(type(r) is dict and r.keys() == template.keys(), "run fields")
    for k, v in template.items():
        if isinstance(v, str):
            require(isinstance(r[k], str) and r[k].strip(), k)
    require(r["scenario"] in ("cold","warm","tune","continuous","cancel","recover"), "scenario")
    require(r["policy"] in ("NORMAL","TOR_STRICT","DEACTIVATED"), "policy")
    require(r["operator"] != r["reviewer"], "independent review")
    for k in ("gaps","event_count","unresolved"):
        require(count(r[k]) and r[k] == 0, k)
    for k in ("overload","policy_violation"):
        require(r[k] is False, k)
    for k in ("controls_before_after","ownership_verified","outcome_verified"):
        require(r[k] is True, k)
    for k, bound in (("fast_resolution_us",0.05),("timing_uncertainty_us",0.1)):
        require(number(r[k]) and 0 < r[k] <= bound, k)
    lo, hi = r["span_low_mhz"], r["span_high_mhz"]
    require(number(lo) and number(hi) and 0 <= lo <= 2390 and hi >= 2495, "span")
    require(r["detectors"].keys() == LIMITS.keys(), "detectors")
    for name, limit in LIMITS.items():
        d = r["detectors"][name]
        n, m = d["min_trials_per_point"], d["misses"]
        require(count(n) and n >= 100 and count(m) and not m, name+" controls")
        f, u = d["floor_dbm"], d["uncertainty_db"]
        require(number(f) and number(u) and u > 0 and f+u <= limit-6, name+" sensitivity")
    require(r["sha256"].keys() == template["sha256"].keys(), "artifact list")
    for name, digest in r["sha256"].items():
        require(re.fullmatch("[0-9a-f]{64}", digest), name+" digest")


if __name__ == "__main__":
    try:
        check(json.loads(Path(sys.argv[1]).read_text(encoding="utf-8")))
    except (ValueError, KeyError, TypeError, IndexError, AttributeError, OSError, OverflowError) as err:
        sys.exit("HOLD for manual review: "+str(err))
    print("Record fields within proposed bounds. No RF approval or campaign decision.")
