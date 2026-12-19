# SPDX-License-Identifier: AGPL-3.0-only
"""Run the linked source logic against local SDK doubles and a direct DFT."""
from pathlib import Path
import argparse
from functools import lru_cache
import math
import re
import struct
import subprocess
import tempfile
import zlib

here = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument("--emit-tiles", type=Path, help="Create a new file of DFT-verified synthetic AUR1 frames")
parser.add_argument("--emit-overlap", type=Path, help="Create a new file of two synthetic five-tile sweeps")
parser.add_argument("--emit-band", type=Path, help="Export synthetic full and restricted sweeps")
args = parser.parse_args()
main = here.parent / "main"
tones = [42, -67, 254, -256, 368, 2]


@lru_cache(maxsize=None)
def oracle(tone,shift=0):
    # Independent double-precision DFT, with all four different amplitudes.
    n = 1024
    roots = [complex(math.cos(2*math.pi*j/n), -math.sin(2*math.pi*j/n)) for j in range(n)]
    power = [0.] * 128
    for amp in [40, 80, 120, 160]:
        samples = [complex(round(amp*roots[j*tone % n].real), -round(amp*roots[j*tone % n].imag))
                   for j in range(n)]
        mean = sum(samples)/n
        x = [(z-mean)*(.5-.5*roots[j].real) for j,z in enumerate(samples)]
        for k in range(-256+shift, 256+shift):
            v = sum(z*roots[j*k % n] for j,z in enumerate(x))
            power[(k+256-shift)//4] += abs(v)**2
    return [round(64*math.sqrt(p/(4*n*n*3/8))) for p in power]


with tempfile.TemporaryDirectory(dir=here) as tmp:
    wd = Path(tmp)
    # Only replace the physical bank address and SDK headers. No test provider
    # or alternative sample source is compiled into the firmware.
    source = ['#include "board.h"']
    for name in ["receiver.c", "capture.c", "spectrum.c", "main.c"]:
        code = (main/name).read_text()
        for header in re.findall(r'^#include "([^"]+)"', code, re.M):
            if header != 'internal.h':
                path = wd/header
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
        if name == 'capture.c':
            address = "(volatile uint32_t *)(uintptr_t)BANK_START"
            assert code.count(address) == 1
            code = code.replace(address, "mock_bank")
        source.append(code)
    source.append('#include "check.c"')
    (wd/"host.c").write_text("\n".join(source))
    for flags in ([], ["-DCONFIG_AURA_BENCH_APPROVED=1"]):
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", *flags,
                        "-I.", "-I"+str(here), "-I"+str(main), "-I"+str(main/"include"),
                        "host.c", "-lm", "-o", "host.exe"], cwd=wd, check=True)
        subprocess.run([wd/"host.exe"], cwd=wd, check=True, timeout=15)
    data = (wd/"tiles.bin").read_bytes()
    assert len(data) == 292*len(tones)
    last = 2**32
    worst = 0
    for j,tone in enumerate(tones):
        frame = data[292*j:292*(j+1)]
        magic, seq, ts, center, rate, dt, fft, count, bins = struct.unpack_from("<4sIQIIIHBB",frame)
        assert magic == b"AUR1" and seq == j and ts > last
        last = ts
        assert center == (2412 + 25*(j%3))*10**6
        assert (rate,dt,fft,count,bins) == (40000000,103,1024,4,128)
        assert zlib.crc32(frame[:288]) == int.from_bytes(frame[288:], "little")
        actual = struct.unpack_from("<128H",frame,32)
        worst = max(worst, max(abs(a-b) for a,b in zip(actual,oracle(tone))))
        assert worst <= 1, (j, worst)
    print(f"PASS 6 frames, CRC32, 64-bit time, 768 bins vs direct DFT, max Q6 difference {worst}")
    if args.emit_tiles:
        with args.emit_tiles.open("xb") as output:
            output.write(data)
    overlap=(wd/"overlap.bin").read_bytes()
    assert len(overlap)==292*10
    centers=[2462,2412,2437,2422,2452, 2452,2422,2437,2412,2462]
    columns=[352,95,176,96,272, 351,175,271,0,447]
    last=2**32
    worst=0
    for j,(mhz,global_bin) in enumerate(zip(centers,columns)):
        frame=overlap[j*292:(j+1)*292]
        magic,seq,ts,hz,rate,dt,n,count,bins=struct.unpack_from("<4sIQIIIHBB",frame)
        assert (magic,seq,hz,rate,dt,n,count,bins)==(b"AUR1",j,mhz*10**6,40000000,103,1024,4,128)
        assert ts>last and zlib.crc32(frame[:288])==int.from_bytes(frame[288:],"little")
        last=ts
        # Derive the signed FFT index from the absolute column, independently
        # of the C stimulus and of the P4 ownership table.
        local=global_bin-(mhz-2412)*10**6//156250
        k=local*4+1-256
        actual=struct.unpack_from("<128H",frame,32)
        assert max(range(128),key=actual.__getitem__)==local
        worst=max(worst,max(abs(a-b) for a,b in zip(actual,oracle(k))))
        # The Hann main lobe fits inside the chosen four-bin group.
        rms=math.sqrt(sum(a*a for a in (40,80,120,160))/4)
        assert abs(actual[local]/64-rms)<0.2
    assert worst<=1,worst
    print(f"PASS 10 overlap frames, 1280 DFT bins, both signs, 8 seam sides, 2 edges, max Q6 difference {worst}")
    if args.emit_overlap:
        with args.emit_overlap.open("xb") as output:
            output.write(overlap)
    data=(wd/"band.bin").read_bytes()
    assert len(data)==24*292
    worst=0
    for j in range(24):
        i=j%6
        frame=data[j*292:(j+1)*292]
        magic,seq,ts,hz,rate,dt,n,count,bins=struct.unpack_from("<4sIQIIIHBB",frame)
        lo=[2412,2422,2437,2452,2462,2472][i]*1000000
        center=[2409500000,2422000000,2437000000,2452000000,2462000000,2474500000][i]
        tone=[-255,102,-35,42,45,205,-306,-125,61,125,-125,293][j%12]
        if j>=12 and i==5:
            lo,center,tone=2462000000,2471375000,461 if j==17 else 493
        assert (magic,seq,hz,rate,dt,n,count,bins)==(b"AUR1",j%12,center,40000000,103,1024,4,128)
        assert zlib.crc32(frame[:288])==int.from_bytes(frame[288:],"little")
        shift=(center-lo)*1024//rate
        assert shift*rate==(center-lo)*1024
        actual=struct.unpack_from("<128H",frame,32)
        worst=max(worst,max(abs(a-b) for a,b in zip(actual,oracle(tone,shift))))
        assert max(range(128),key=actual.__getitem__)==(tone-shift+256)//4
    assert worst<=1,worst
    print(f"PASS band profiles 24 frames, 3072 DFT bins, max Q6 difference {worst}")
    if args.emit_band:
        with args.emit_band.open("xb") as output:
            output.write(data)
