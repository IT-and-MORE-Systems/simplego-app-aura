# SPDX-License-Identifier: AGPL-3.0-only
"""In-memory protocol tests only. No serial device is opened or discovered."""
from pathlib import Path
import contextlib
import io
import re
import struct
import subprocess
import sys
import tempfile
import zlib

here=Path(__file__).resolve().parent
main=here.parent/"main"
sys.path.insert(0,str(here.parent))
import run_com16 as run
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
        self.data=io.BytesIO(b"prefix\nAURA-DSP1\n"+data)
        self.writes=0

    def read(self,n):
        return self.data.read(min(n,37))

    def write(self,data):
        assert data==b"DSP1"+nonce
        self.writes+=1
        return len(data)


with tempfile.TemporaryDirectory(dir=here) as tmp:
    wd=Path(tmp)
    for name in ("spectrum.c","benchmark.c","bench_uart.c"):
        for header in re.findall(r'^#include "([^"]+)"',(main/name).read_text(),re.M):
            if not (main/header).exists():
                p=wd/header
                p.parent.mkdir(parents=True,exist_ok=True)
                p.touch()
    subprocess.run(["gcc","-O2","-std=c11","-Wall","-Wextra","-Werror","-I.",
                    "-I"+str(main),"-I"+str(main/"include"),str(here/"dsp_fixture.c"),
                    "-lm","-o","fixture.exe"],cwd=wd,check=True)
    subprocess.run([wd/"fixture.exe"],cwd=wd,check=True,timeout=10)
    data=(wd/"records.dat").read_bytes()
assert len(data)==40*run.SIZE
port=Port(data)
rows=[]
summary=run.collect(port,nonce,rows)
assert port.writes==1 and summary["cycles"]==40 and summary["frames"]==120
assert summary["input_heap_max_bytes"]==16384 and summary["dsp_us"]["median"]==11
assert abs(summary["dsp_frames_s"]-1e6/11)<0.001
assert summary["dsp_fft_windows_s"]==4*summary["dsp_frames_s"]
assert summary["stack_peak_used_bytes"]==8192-6000 and summary["heap_end_delta_bytes"]==0
assert summary["largest_end_delta_bytes"]==0 and rows[-1]["tile2_start_us"]>2**32
from unittest.mock import patch
from types import SimpleNamespace
with patch("esptool.reset.ClassicReset") as reset:
    rejected(lambda:run.enter_rom(SimpleNamespace(serial_port="wrong")))
    reset.assert_not_called()
    run.enter_rom(SimpleNamespace(serial_port=PORT,_port=port))
    reset.assert_called_once_with(port)
    reset.return_value.assert_called_once_with()
raw=data[:run.SIZE]
rejected(lambda:run.decode(raw[:-1],nonce,0,0))
rejected(lambda:run.decode(raw,b"abcdefgh",0,0))
rejected(lambda:run.decode(raw,nonce,1,0))
rejected(lambda:run.decode(raw,nonce,0,2**60))
rejected(lambda:run.collect(Port(data+b"x"),nonce,[]))
rejected(lambda:run.summarize(rows[:-1]))
rejected(lambda:run.decode(raw[:33]+bytes([raw[33]^1])+raw[34:],nonce,0,0))
for key in ["status","checks","after","active","stack_free","dsp1_us","cycle_us"]:
    damaged=bytearray(raw)
    struct.pack_into("<I",damaged,12+4*run.KEYS.index(key),1 if key=="status" else 0)
    struct.pack_into("<I",damaged,960,zlib.crc32(damaged[:960]))
    rejected(lambda:run.decode(damaged,nonce,0,0))
for fix_inner in (False,True):
    damaged=bytearray(raw)
    damaged[120]^=128
    if fix_inner:
        struct.pack_into("<I",damaged,372,zlib.crc32(damaged[84:372]))
    struct.pack_into("<I",damaged,960,zlib.crc32(damaged[:960]))
    rejected(lambda:run.decode(damaged,nonce,0,0))
print("PASS 120 frames, 15360 spectral bins, short reads, challenge, CRCs, sequence, timing and memory faults")

from esptool.cmds import load_ram
from esptool.targets.esp32 import ESP32ROM


class FakeROM(ESP32ROM):
    # No serial constructor. Intercept every loader command.
    def __init__(self):
        self.sync_stub_detected=False
        self.calls=[]
        self.untrusted=False
        self.divider=355
        self.xtal=40000000
        self.protected=False
    def flush_input(self): pass
    def sync(self): pass
    def read_reg(self,addr):
        if addr==self.CHIP_DETECT_MAGIC_REG_ADDR:
            return 0 if self.untrusted else self.MAGIC_VALUE
        assert addr==self.UART_CLKDIV_REG
        return self.divider
    def get_crystal_freq(self): return 40
    def get_rom_cal_crystal_freq(self): return self.xtal
    def get_secure_boot_enabled(self): return self.protected
    def get_flash_encryption_enabled(self): return False
    def get_chip_revision(self): return 100
    def check_command(self,op_description,op,*args,**kwargs):
        assert op in (self.ESP_CMDS["MEM_BEGIN"],self.ESP_CMDS["MEM_DATA"],self.ESP_CMDS["MEM_END"])
        self.calls.append(op)


binary,image=run.preflight()
for k,v in [("untrusted",True),("divider",226),("xtal",26000000),
            ("protected",True),("sync_stub_detected",True)]:
    rom=FakeROM()
    setattr(rom,k,v)
    rejected(lambda:run.verify_rom(rom,image))
    assert not rom.calls
rom=FakeROM()
assert run.verify_rom(rom,image)["revision"]==100
with contextlib.redirect_stdout(io.StringIO()):
    load_ram(rom,binary)
assert rom.calls.count(rom.ESP_CMDS["MEM_BEGIN"])==4
assert rom.calls[-1]==rom.ESP_CMDS["MEM_END"]
print("PASS ROM preconditions and esptool RAM command replay, no hardware")
