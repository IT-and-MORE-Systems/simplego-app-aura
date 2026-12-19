# SPDX-License-Identifier: AGPL-3.0-only
"""Offline preflight by default. Only an expressly approved RAM-only session may open the lab port."""
import argparse
import cmath
import functools
from hashlib import sha256
from importlib.metadata import version
import json
import math
from pathlib import Path
import secrets
import statistics
import struct
import time
import zlib
from port_setting import PORT, PORT_SET

ROOT = Path(__file__).resolve().parent
BUILD = ROOT/"build-dsp"
PIN = "16eee3de1a584df893b084645f0b27c3773fc5207ae4bab3f7f64afd53ac2e71"
N = 40
SIZE = 964
KEYS = ("cycle start_us dsp0_us dsp1_us dsp2_us stop_us before largest_before "
        "active largest_active minimum after largest_after stack_free checks cycle_us generate_us status").split()


def require(ok, message):
    if not ok:
        raise ValueError(message)


def preflight():
    return audit_ram(BUILD,"aura_dsp",PIN,"spectrum_process")


def audit_ram(build,project,pin,dsp):
    from elftools.elf.elffile import ELFFile
    require(version("esptool")=="5.7.0", "unreviewed loader version")
    from esptool.bin_image import LoadFirmwareImage
    cfg = json.loads((build/"config/sdkconfig.json").read_text())
    desc = json.loads((build/"project_description.json").read_text())
    require(desc["git_revision"]=="v6.1.1" and desc["project_name"]==project, "wrong project")
    require(cfg["IDF_TARGET"]=="esp32" and cfg["XTAL_FREQ"]==40 and cfg["APP_BUILD_TYPE_RAM"]
            and cfg["APP_BUILD_TYPE_PURE_RAM_APP"] and cfg["APP_NO_BLOBS"]
            and cfg["APP_REPRODUCIBLE_BUILD"] and cfg["AURA_BENCH_APPROVED"] is False,
            "wrong profile")
    require(not set(desc["build_components"]).intersection(
        {"bt","esp_wifi","esp_phy","esp_coex","ieee802154","esp_radio","esp_hosted"}), "radio component")
    data = (build/(project+".bin")).read_bytes()
    require(sha256(data).hexdigest()==pin, "unreviewed RAM image")
    image = LoadFirmwareImage("esp32",data)
    regions = [(0x3ffb0000,0x3ffe0000),(0x40080000,0x400a0000),(0x50000000,0x50002000)]
    require(image.chip_id==0 and 0x40080000<=image.entrypoint<0x400a0000, "wrong target")
    require(len(image.segments)==4 and all(any(a<=s.addr<s.addr+len(s.data)<=b for a,b in regions)
            for s in image.segments), "unexpected load addresses")
    with (build/(project+".elf")).open("rb") as file:
        elf=ELFFile(file)
        names={s.name for s in elf.get_section_by_name(".symtab").iter_symbols()
               if s["st_shndx"]!="SHN_UNDEF"}
        require({"app_main","bench_cycle",dsp,"spectrum_shutdown","aura_crc32"}<=names,
                "missing DSP implementation")
        require(not any(n.startswith(("esp_wifi_", "esp_bt_", "esp_phy_", "rom_pbus_", "esp_coex_",
                    "ieee80211_", "register_chipv7_phy", "aura_start","aura_next","burst","phy_wakeup_init"))
                    for n in names), "unexpected receiver symbol")
        require(elf.header.e_entry==image.entrypoint, "ELF mismatch")
        for seg in image.segments:
            for sec in elf.iter_sections():
                if not sec["sh_flags"]&2 or sec["sh_type"]=="SHT_NOBITS": continue
                pos=sec["sh_addr"]-seg.addr
                if 0<=pos<len(seg.data):
                    require(seg.data[pos:pos+sec.data_size]==sec.data(), "ELF payload mismatch")
    print("PASS audited RAM-only image, classic ESP32, no radio components, SHA256",pin)
    return data,image


@functools.lru_cache(maxsize=3)
def expected(tile):
    # A 16-sample integer period produces spectral lines 64 FFT bins apart.
    # A periodic Hann distributes line power in the ratio 1:4:1.
    step=(1,-2,3)[tile]
    x=[complex(round(128*math.cos(2*math.pi*j*step/16)),
               round(128*math.sin(2*math.pi*j*step/16))) for j in range(16)]
    powers=[0.0]*128
    for m in range(-8,8):
        if not m: continue
        line=sum(v*cmath.exp(-2j*math.pi*j*m/16) for j,v in enumerate(x))/16
        for offset,weight in [(-1,1),(0,4),(1,1)]:
            k=64*m+offset
            if -256<=k<256: powers[(k+256)//4]+=abs(line)**2*weight/6
    return [round(64*math.sqrt(v)) for v in powers]


def check_crc(data):
    require(zlib.crc32(data[:-4])==int.from_bytes(data[-4:],"little"),"CRC mismatch")


def decode(data,challenge,index,last):
    require(len(data)==SIZE and data[:12]==b"AUB1"+challenge,"truncated or foreign record")
    check_crc(data)
    row=dict(zip(KEYS,struct.unpack_from("<18I",data,12)))
    require(row["cycle"]==index and row["status"]==0 and row["checks"]==63,
            f"cycle {index} failed, incomplete or out of sequence: {row}")
    require(0<row["minimum"]<=row["active"]<=row["before"]-16384 and
            row["after"]>=row["before"] and row["largest_after"]>=row["largest_before"] and
            0<row["stack_free"]<=8192, "memory/cleanup mismatch")
    for key in ["before","active","after"]:
        require(0<row["largest_"+key]<=row[key]<= 520*1024,"invalid heap sample")
    costs=[row[k] for k in ("start_us","dsp0_us","dsp1_us","dsp2_us","stop_us","generate_us")]
    require(min(costs)>0 and sum(costs)<=row["cycle_us"]<5_000_000,"invalid timing")
    for k in range(3):
        frame=data[84+292*k:84+292*(k+1)]
        check_crc(frame)
        magic,seq,ts,hz,rate,elapsed,n,w,b=struct.unpack_from("<4sIQIIIHBB",frame)
        require(magic==b"AUR1" and seq==k and ts>last and hz==(2412+25*k)*10**6 and
                (rate,elapsed,n,w,b)==(40000000,0,1024,4,128),"unexpected frame or timestamp")
        actual=struct.unpack_from("<128H",frame,32)
        require(all(abs(a-e)<=1 for a,e in zip(actual,expected(k))),"unexpected synthetic spectrum")
        row[f"tile{k}_start_us"]=ts
        last=ts
    return row,last


def summarize(rows):
    require(len(rows)==N and [r["cycle"] for r in rows]==list(range(N)),"incomplete run")
    require(min(r["after"] for r in rows)>=rows[0]["before"] and
            min(r["largest_after"] for r in rows)>=rows[0]["largest_before"],"between-cycle memory loss")
    def stats(x):
        return dict(min=min(x),median=statistics.median(x),p95=sorted(x)[math.ceil(.95*len(x))-1],max=max(x))
    dsp=[r[f"dsp{k}_us"] for r in rows for k in range(3)]
    rate=1e6*len(dsp)/sum(dsp)
    return dict(cycles=N, frames=N*3, dsp_us=stats(dsp), dsp_frames_s=rate,
                dsp_fft_windows_s=rate*4, dsp_complex_pairs_s=rate*4096,
                cycle_frames_s=1e6*len(dsp)/sum(r["cycle_us"] for r in rows),
                heap_end_delta_bytes=rows[-1]["after"]-rows[0]["before"],
                largest_end_delta_bytes=rows[-1]["largest_after"]-rows[0]["largest_before"],
                stack_peak_used_bytes=8192-min(r["stack_free"] for r in rows),
                **{f:stats([r[f] for r in rows]) for f in ("start_us","stop_us","cycle_us","generate_us")},
                heap_min_bytes=min(r["minimum"] for r in rows),
                largest_active_min_bytes=min(r["largest_active"] for r in rows),
                stack_min_bytes=min(r["stack_free"] for r in rows),
                input_heap_max_bytes=max(r["before"]-r["active"] for r in rows))


def collect(port,challenge,rows,session=None):
    port.timeout=0.25
    deadline=time.monotonic()+12
    buf=bytearray()
    while time.monotonic()<deadline and len(buf)<2048:
        buf.extend(port.read(1))
        if buf.endswith(b"AURA-DSP1\n"): break
    else:
        # Keep only startup banner diagnostics. Never solicit other device data.
        if session is not None:
            session["startup_bytes"]=len(buf)
            session["startup_banner"]=buf[:512].decode("ascii","backslashreplace")
        raise TimeoutError(f"no benchmark ready marker ({len(buf)} startup bytes)")
    started=time.perf_counter_ns()
    require(port.write(b"DSP1"+challenge)==12,"short request")
    last=0
    for j in range(N):
        deadline=time.monotonic()+4
        data=bytearray()
        while len(data)<SIZE and time.monotonic()<deadline:
            data.extend(port.read(SIZE-len(data)))
        try:
            row,last=decode(data,challenge,j,last)
        except ValueError:
            if session is not None:
                session["failed_record_bytes"]=len(data)
                if len(data)==SIZE and data[:12]==b"AUB1"+challenge:
                    check_crc(data)
                    session["failed_metrics"]=dict(zip(KEYS,struct.unpack_from("<18I",data,12)))
            raise
        rows.append(row)
    elapsed=(time.perf_counter_ns()-started)/1e9
    require(not port.read(1),"unexpected trailing data")
    return dict(summarize(rows),host_elapsed_s=elapsed,host_frames_s=N*3/elapsed)


def verify_rom(rom,image,observed=None):
    from esptool.cmds import _get_image_incompatibility
    # Retry only the ROM sync phase, never the download or the benchmark.
    from esptool.util import FatalError
    for attempt in range(5):
        time.sleep(0.25)
        rom.flush_input()
        try:
            rom.sync()
            break
        except FatalError:
            if attempt==4:
                raise
    require(not rom.sync_stub_detected, "unexpected stub")
    magic=rom.read_reg(rom.CHIP_DETECT_MAGIC_REG_ADDR)
    require(magic==0x00F01D83 and magic==rom.MAGIC_VALUE, "expected classic ESP32 ROM")
    divider=rom.read_reg(rom.UART_CLKDIV_REG)&rom.UART_CLKDIV_MASK
    mhz=115200*divider/1e6/rom.XTAL_CLK_DIVIDER
    calibrated=rom.get_rom_cal_crystal_freq()/1e6
    chip=dict(target="esp32",magic=hex(magic),revision=rom.get_chip_revision(),
              uart_estimate_mhz=mhz,rom_estimate_mhz=calibrated,crystal_mhz=rom.get_crystal_freq())
    if observed is not None:
        observed.update(chip)
    print("ROM identification",chip,flush=True)
    require(abs(mhz-40)<=2 and chip["crystal_mhz"]==40 and 33<calibrated<47,
            "unexpected crystal or conflicting ROM readings")
    require(not rom.get_secure_boot_enabled() and not rom.get_flash_encryption_enabled(),
            "protected device, aborting")
    require(_get_image_incompatibility(rom,image,None) is None,"incompatible chip revision")
    chip.update(secure_boot=False,flash_encryption=False,verified=True)
    return chip


def enter_rom(rom):
    from esptool.reset import ClassicReset
    require(rom.serial_port==PORT and PORT_SET,"unexpected serial device")
    ClassicReset(rom._port)()


def fixed_rom():
    from esptool.targets.esp32 import ESP32ROM

    class FixedROM(ESP32ROM):
        def get_usb_vid_pid(self):
            raise RuntimeError("port discovery prohibited")

        def command(self,op=None,*args,**kwargs):
            allowed={"SYNC","READ_REG"}
            if getattr(self,"ram_allowed",False):
                allowed.update(("MEM_BEGIN","MEM_DATA","MEM_END"))
            require(op is None or op in {self.ESP_CMDS[k] for k in allowed},"prohibited loader operation")
            return super().command(op,*args,**kwargs)

    return FixedROM


def run_approved(data,image):
    from esptool.cmds import load_ram
    FixedROM=fixed_rom()
    require(PORT_SET and sha256(data).hexdigest()==PIN,"unexpected port or image")
    token=secrets.token_bytes(8)
    out=ROOT/"results"/("lab-ram-"+token.hex()+".json")
    out.parent.mkdir(exist_ok=True)
    record=dict(port=PORT,image=PIN,session=token.hex(),rows=[],passed=False,chip={},stage="open")
    try:
        with FixedROM(PORT,115200) as rom:
            record["stage"]="auto boot"
            enter_rom(rom)
            record["stage"]="verify"
            record["chip"]=verify_rom(rom,image,record["chip"])
            print("PASS classic ESP32 ROM, revision and protection checks",flush=True)
            record["stage"]="RAM upload"
            rom.ram_allowed=True
            load_ram(rom,data)
            rom.ram_allowed=False
            record["stage"]="benchmark"
            record["summary"]=collect(rom._port,token,record["rows"],record)
        record["stage"]="complete"
        record["passed"]=True
        print(json.dumps(record["summary"],indent=2))
    except Exception as exc:
        record["failure"]=str(exc)
        raise
    finally:
        out.write_text(json.dumps(record,indent=2),encoding="utf-8")
        print("Session report",out)


if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__,allow_abbrev=False)
    cli.add_argument("--approved-lab-ram-only",action="store_true")
    args=cli.parse_args()
    binary,parsed=preflight()
    if args.approved_lab_ram_only:
        run_approved(binary,parsed)
    else:
        print("Offline only. No port opened.")
