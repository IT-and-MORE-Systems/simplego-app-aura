# SPDX-License-Identifier: AGPL-3.0-only
"""Replay 1000 synthetic sweeps through the complete host runner. No serial device."""
import contextlib
import csv
import io
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
from unittest.mock import patch
import zlib

here=Path(__file__).resolve().parent
main=here.parent/"main"
sys.path.insert(0,str(here.parent))
import run_band_com16 as run
from port_setting import PORT, PORT_SET

nonce=b"01234567"


def rejected(fn):
    try:
        fn()
    except (ValueError,TimeoutError):
        return
    raise AssertionError("invalid input accepted")


class Port:
    def __init__(self,data):
        self.data=io.BytesIO(b"prefix\nAURA-DSP2\n"+data)
        self.writes=0
        self.offline_eof=False

    def read(self,n):
        b=self.data.read(min(n,37))
        self.offline_eof=not b
        return b

    def write(self,data):
        assert data==b"DSP2"+nonce and not self.writes
        self.writes+=1
        return len(data)


binary,image=run.preflight()
exe=run.build_host("p4_band_test.exe")
run.prepare()
with tempfile.TemporaryDirectory(dir=here) as tmp:
    wd=Path(tmp)
    for name in ("spectrum.c","benchmark.c","bench_uart.c"):
        for header in re.findall(r'^#include "([^"]+)"',(main/name).read_text(),re.M):
            if not (main/header).exists():
                p=wd/header
                p.parent.mkdir(parents=True,exist_ok=True)
                p.touch()
    subprocess.run(["gcc","-O2","-std=c11","-Wall","-Wextra","-Werror","-I.","-DAURA_BAND_RAM=1",
                    "-I"+str(main),"-I"+str(main/"include"),str(here/"dsp_fixture.c"),
                    "-lm","-o","fixture.exe"],cwd=wd,check=True)
    subprocess.run([wd/"fixture.exe"],cwd=wd,check=True,timeout=30)
    data=(wd/"records.dat").read_bytes()
assert len(data)==1000*1852
raw=data[:1852]
run.decode(raw,nonce,0,0)
rejected(lambda:run.decode(raw[:-1],nonce,0,0))
rejected(lambda:run.decode(raw,b"abcdefgh",0,0))
rejected(lambda:run.decode(raw,nonce,1,0))
rejected(lambda:run.decode(raw,nonce,0,2**60))
rejected(lambda:run.decode(raw[:33]+bytes([raw[33]^1])+raw[34:],nonce,0,0))
for key in ("status","checks","after","active","stack_free","dsp5_us","cycle_us","largest_after"):
    damaged=bytearray(raw)
    struct.pack_into("<I",damaged,12+4*run.KEYS.index(key),1 if key=="status" else 0)
    struct.pack_into("<I",damaged,1848,zlib.crc32(damaged[:1848]))
    rejected(lambda:run.decode(damaged,nonce,0,0))
for k in range(6):
    for pos in (4,16,24,32,286):
        off=96+k*292
        damaged=bytearray(raw)
        damaged[off+pos]^=128
        for repaired in (False,True):
            if repaired:
                struct.pack_into("<I",damaged,off+288,zlib.crc32(damaged[off:off+288]))
            struct.pack_into("<I",damaged,1848,zlib.crc32(damaged[:1848]))
            rejected(lambda:run.decode(damaged,nonce,0,0))
rejected(lambda:run.collect(Port(raw[:-1]),nonce,[],None,io.BytesIO()))
print("PASS malformed input, all six tiles, timestamps, challenge, CRC, memory and timing faults")

# Exercise the real esptool no-stub RAM loader with a non-serial double.
SafeROM=run.ram.fixed_rom()
class MockROM(SafeROM):
    def __init__(self,port,baud):
        assert port==PORT and baud==115200
        self._port=Port(data)
        self._port.port=port
        self.sync_stub_detected=False
        self.calls=[]
        self.rev=100
    def __enter__(self): return self
    def __exit__(self,*args): pass
    @property
    def serial_port(self): return self._port.port
    def flush_input(self): pass
    def sync(self): pass
    def read_reg(self,addr):
        if addr==self.CHIP_DETECT_MAGIC_REG_ADDR:
            return self.MAGIC_VALUE
        assert addr==self.UART_CLKDIV_REG
        return 355
    def get_crystal_freq(self): return 40
    def get_rom_cal_crystal_freq(self): return 40000000
    def get_secure_boot_enabled(self): return False
    def get_flash_encryption_enabled(self): return False
    def get_chip_revision(self): return self.rev
    def check_command(self,op_description,op,*args,**kwargs):
        assert self.ram_allowed and op in [self.ESP_CMDS[k] for k in ("MEM_BEGIN","MEM_DATA","MEM_END")]
        self.calls.append(op)


with patch("esptool.reset.ClassicReset") as reset, patch.object(run.ram,"fixed_rom",return_value=MockROM):
    rom=MockROM(PORT,115200)
    rejected(lambda:rom.command(rom.ESP_CMDS["MEM_BEGIN"]))
    rom.ram_allowed=True
    rejected(lambda:rom.command(rom.ESP_CMDS["FLASH_BEGIN"]))
    rom.ram_allowed=False
    rom._port.port="wrong"
    rejected(lambda:run.upload(rom,binary,image,{"chip":{}}))
    rom._port.port=PORT
    rejected(lambda:run.upload(rom,binary[:-1],image,{"chip":{}}))
    reset.assert_not_called()
    rom.rev=300
    rejected(lambda:run.upload(rom,binary,image,{"chip":{}}))
    assert not rom.calls
    rom.rev=100
    with contextlib.redirect_stdout(io.StringIO()):
        run.upload(rom,binary,image,{"chip":{}})
    assert not rom.ram_allowed and rom.calls.count(rom.ESP_CMDS["MEM_BEGIN"])==4
    assert rom.calls[-1]==rom.ESP_CMDS["MEM_END"]
    print("PASS port lock, image pin, revision gate, RAM loader replay, no hardware")
    with tempfile.TemporaryDirectory(dir=here) as tmp, patch.object(run,"ROOT",Path(tmp)), \
         patch.object(run.secrets,"token_bytes",return_value=nonce):
        (Path(tmp)/"results").mkdir()
        with contextlib.redirect_stdout(io.StringIO()):
            run.approved(binary,image,exe)
        path=next((Path(tmp)/"results").glob("*.json"))
        record=json.loads(path.read_text())
        assert record["passed"] and record["stage"]=="complete"
        assert record["boot_hold_s"]==0.55
        # A fresh session ID must not permit a second device run.
        with patch.object(run.secrets,"token_bytes",return_value=b"abcdefgh"), \
                patch.object(run.ram,"fixed_rom",side_effect=AssertionError("device access")):
            rejected(lambda:run.approved(binary,image,exe))
            with path.with_name("com16-band-ffffffffffffffff.aub2").open("xb"):
                rejected(lambda:run.approved(binary,image,exe))
        print("PASS repeat and incomplete-session guard before device access")
        assert path.with_suffix(".aub2").read_bytes()==data
        with path.with_suffix(".csv").open() as fp:
            assert len(list(csv.DictReader(fp)))==1000
        summary=record["summary"]
        assert summary["frames"]==6000 and summary["columns"]==535000 and summary["markers"]==17000
        assert summary["seams"]==5000 and summary["partial_edge_cells"]==2000
        assert summary["exact_recoveries"]==1000 and not summary["heap_end_delta"]
        assert summary["stack_peak_used_bytes"]==2192 and summary["dsp_sweep_us"]["mean"]==66
        assert summary["input_heap_max_bytes"]==16384 and summary["largest_end_delta"]==0
        rejected(lambda:run.summary(record["rows"][:-1],1))
        print("PASS 1000 sweeps 6000 frames 768000 Q6 values 535000 columns 17000 markers 5000 seams 2000 edges")
        print("Max Q6 error",summary["max_q6_error"],"host grants",record["host_grants"])
        print("Windows P4 worker us",summary["p4_worker_us"])
        print("Host validation including pipe us",summary["host_validate_us"])
        print("PASS host cleanup, CSV, JSON, magnitude replay stream. Device timers and memory are simulated.")
        run.replay(nonce.hex(),exe)
        path.with_suffix(".aub2").write_bytes(data[:-1])
        rejected(lambda:run.replay(nonce.hex(),exe))
        rejected(lambda:run.replay("../other",exe))

with run.pipeline(exe) as (feed,_):
    # Do not let a valid wire CRC conceal a faulty consumer mapping.
    row,last,tiles=run.decode(raw,nonce,0,0)
    result=feed(raw[96:-4]).split()
    for offset in (3,4,*(5+3*k for k in range(17)),
                   *(56+j for j in (0,108,109,188,189,284,285,364,365,428,429,534))):
        wrong=result.copy()
        wrong[offset]=str(int(wrong[offset])+10)
        rejected(lambda:run.Verify().compare(0,tiles," ".join(wrong)))
    for j in range(1,1000):
        assert feed(data[1852*j+96:1852*(j+1)-4]).startswith(f"ROW {j} ")
print("PASS corrupted archive and P4 marker, floor, seam and edge responses rejected")
