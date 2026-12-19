# SPDX-License-Identifier: AGPL-3.0-only
"""Configured lab port only. No loader, reset command, recording of serial input or replay."""
import argparse
import json
import math
from pathlib import Path
import struct
import time
import tkinter as tk
import zlib

import serial
from port_setting import PORT, PORT_SET


def decode(data, seq, first):
    if len(data) != 292 or zlib.crc32(data[:288]) != int.from_bytes(data[288:], "little"):
        raise ValueError("Missing or corrupt frame")
    magic, n, stamp, hz, rate, duration, fft, windows, bins = struct.unpack_from("<4sIQIIIHBB", data)
    if (magic, n, hz, rate, fft, windows, bins) != (b"AUR1", seq, 2472000000, 40000000, 1024, 4, 128):
        raise ValueError("Unexpected frame")
    if not stamp or not duration or (seq and abs(stamp - first - seq*100000) > 40000):
        raise ValueError("Invalid acquisition timing")
    values = struct.unpack_from("<128H", data, 32)
    power = sum((values[i]/64)**2 for i in range(4, 124) if i not in (63, 64))
    if not power or 65535 in values:
        raise ValueError("Empty or saturated magnitude frame")
    return stamp, values, 10*math.log10(power)


def assess(records):
    if len(records) != 1350:
        raise ValueError("Incomplete trial")
    p90 = []
    for start in range(0, 1350, 150):
        kept = sorted(row[1] for row in records[start+20:start+130])
        p90.append(kept[98])
    delta = [p90[i+1]-max(p90[i], p90[i+2]) for i in (0, 3, 6)]
    drift = [abs(p90[i]-p90[i+2]) for i in (0, 3, 6)]
    return dict(p90_db=p90, increase_db=delta, drift_db=drift,
                repeatable=min(delta) >= 3 and max(drift) <= 2)


class View:
    def __init__(self):
        self.root = tk.Tk()
        self.root.title("Aura   |   CH 13   ·   relative magnitude   ·   provisional")
        self.status = tk.Label(self.root, font=("Segoe UI", 16), text="Waiting for locked trial interface")
        self.status.pack()
        self.canvas = tk.Canvas(self.root, width=800, height=540, bg="#081324")
        self.canvas.pack()
        for i in range(5):
            self.canvas.create_text(16+192*i, 209, text=str(2462+i*5), fill="white")
        self.canvas.create_text(400, 232, text="MHz    |    waterfall newest first    |    −36 … +60 dB rel.", fill="white")
        self.water = tk.PhotoImage(width=768, height=280)
        self.trial_waterfall = None
        self.canvas.create_image(16, 250, image=self.water, anchor="nw")
        self.trace = self.canvas.create_line(0, 0, 0, 0, fill="#51ecdb", width=2)
        self.root.update()

    def draw(self, seq, values, score):
        phase = ("IDLE", "ACTIVE", "IDLE")[(seq//150) % 3]
        self.status.config(text=f"{1+seq//450}/3   {phase}   {(150-seq%150)/10:.1f} s     {score:.1f} dB rel.")
        points, colors = [], []
        for i, v in enumerate(values):
            t = max(0, min(1, (20*math.log10(max(1, v)/64)+36)/96))
            points.extend((19+i*6, 198-190*t))
            colors.extend([f"#{int(255*t*t):02x}{int(245*t):02x}{int(64+180*math.sin(math.pi*t)):02x}"]*6)
        self.canvas.coords(self.trace, *points)
        self.water.tk.call(str(self.water), "copy", str(self.water), "-from", 0, 0, 768, 278, "-to", 0, 2)
        self.water.put("{"+" ".join(colors)+"}", to=(0, 0, 768, 2))
        # Snapshot the rendered waterfall during the final active phase.
        # Keep it in memory until all frames and the cleanup token are verified.
        if seq == 1179:
            self.trial_waterfall = self.water.copy()
        self.root.update()


def check_failure(data, port):
    if data[:8] in (b"REFUSED\n", b"FAILED!\n"):
        status = data[8:60]
        if len(status)<52:
            status += port.read(52-len(status))
        if len(status)==52 and status.startswith(b"DAG1"):
            fields = ("cause","frames","setup_us","tune_us","capture_us","analysis_us",
                      "cleanup","wifi_off","ble_idle","phy_free","largest","free")
            print("Device failure", dict(zip(fields,struct.unpack("<12I",status[4:]))),flush=True)
        raise ValueError("Receiver stopped")


def measure(view, port):
    # No command until the exact ready record is present.
    deadline = time.monotonic()+5
    while time.monotonic() < deadline:
        line = port.read_until(b"\n", 256)
        if line == b"LOCKED\n":
            raise ValueError("Locked receiver")
        if line == b"READY13\n":
            break
    else:
        raise ValueError("Missing receiver")
    port.write(b"AURA13!\n")
    start = port.read(8)
    check_failure(start,port)
    if start != b"BEGIN13\n":
        raise ValueError("Receiver refused startup or timed out")
    return collect_frames(view, port)


def collect_frames(view, port):
    records = []
    first = None
    for i in range(1350):
        data = port.read(292)
        check_failure(data,port)
        stamp, values, score = decode(data, i, first)
        if not i:
            first = stamp
        view.draw(i, values, score)
        records.append((stamp-first, score, values))
        port.write(struct.pack("<I", 0x41310000+i))
        if i%150==0:
            print("Validated frame",i,"phase",("Idle","Active","Idle")[(i//150)%3],flush=True)
    end = port.read(8)
    check_failure(end,port)
    if end != b"CLEAN13\n":
        raise ValueError("No confirmed cleanup")
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--approved-lab-ch13", action="store_true", required=True)
    parser.parse_args()
    view = View()
    try:
        port = serial.Serial(None, 115200, timeout=2, write_timeout=0.25)
        port.dtr = port.rts = False
        if not PORT_SET:
            raise SystemExit("Set SIMPLEGO_AURA_PORT or aura_port.local first")
        port.port = PORT
        with port:
            records = measure(view, port)
        result = assess(records)
        path = Path(__file__).parent / f"ch13_{time.time_ns()}.json"
        with path.open("x", encoding="utf-8") as out:
            json.dump(dict(center_hz=2472000000, cleanup=True, emission="unverified",
                           rows_us_db_bins_q6=records, **result), out)
        print(result, path)
        view.status.config(text="Repeatable contrast" if result["repeatable"] else "Inconclusive contrast")
        view.root.title("Aura | Completed · traffic timing and channel require independent confirmation")
    except (ValueError, OSError, tk.TclError) as error:
        raise SystemExit(f"INVALID trial, verify receiver shutdown. {error}") from None
    view.root.mainloop()


if __name__ == "__main__":
    main()
