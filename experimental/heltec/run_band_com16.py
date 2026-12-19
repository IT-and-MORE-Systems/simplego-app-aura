# SPDX-License-Identifier: AGPL-3.0-only
"""Offline by default. Synthetic RAM-only six-tile benchmark and live P4 host validation."""
import argparse
import contextlib
import csv
from hashlib import sha256
import json
import math
import queue
import secrets
import statistics
import struct
import subprocess
import threading
import time

import run_com16 as ram
from run_com16 import ROOT, require, check_crc, PORT, PORT_SET
from band_reference import CENTERS, Verify, prepare, reference

BUILD=ROOT/"build-band-ram"
P4=ROOT.parent/"step2e-work"
PIN="7002f19d9048e564dfcc797296532fa7a9ee5c03f14ccc3ec0ee8e477b746791"
N,SIZE,OFFSET=1000,1852,96
KEYS=("cycle start_us dsp0_us dsp1_us dsp2_us dsp3_us dsp4_us dsp5_us stop_us "
      "before largest_before active largest_active minimum after largest_after "
      "stack_free checks cycle_us generate_us status").split()


def preflight():
    cfg=json.loads((BUILD/"config/sdkconfig.json").read_text())
    require(ram.PORT_SET and cfg["ESP_MAIN_TASK_STACK_SIZE"]==8192 and
            cfg["FREERTOS_UNICORE"] and cfg["ESP_DEFAULT_CPU_FREQ_MHZ"]==240,"profile mismatch")
    data,image=ram.audit_ram(BUILD,"aura_band_ram",PIN,"spectrum_tile")
    require(b"AURA-DSP2\n" in data and b"AUB2" in data,"wrong protocol")
    print("Image bytes",len(data))
    return data,image


def build_host(output="p4_band_host.exe"):
    # Build from the same translation units as the regular host integration test.
    exe=BUILD/output
    src=P4/"components/simplego_spectrum"
    includes=[src/"include",src/"src",P4/"ports/application",ROOT/"main",ROOT/"main/include"]
    files=[P4/"tests/test_aur1.c",ROOT/"main/spectrum.c",P4/"ports/application/aura_live.c",
           *sorted((src/"src").glob("*.c"))]
    subprocess.run(["gcc","-O2","-std=c11","-Wall","-Wextra","-Wpedantic","-Werror",
                    "-D__USE_MINGW_ANSI_STDIO=1",*["-I"+str(p) for p in includes],
                    *files,"-lm","-o",exe],cwd=BUILD,check=True,timeout=90)
    return exe


@contextlib.contextmanager
def pipeline(exe):
    with subprocess.Popen([exe,"--band-stream"],stdin=subprocess.PIPE,stdout=subprocess.PIPE,
                          cwd=BUILD) as proc:
        lines=queue.Queue(maxsize=4)
        def reader():
            for _ in range(N+2):
                line=proc.stdout.readline(8192)
                lines.put(line,timeout=5)
                if not line:
                    break
        thread=threading.Thread(target=reader,daemon=True)
        thread.start()
        def get():
            try:
                line=lines.get(timeout=5)
            except queue.Empty as exc:
                raise TimeoutError("P4 worker stalled") from exc
            require(line.endswith(b"\n"),"P4 host stopped before acknowledgement")
            return line.decode("ascii").strip()
        try:
            hello=get().split()
            require(len(hello)==3 and hello[0]=="READY","invalid host greeting")
            grants=dict(internal=int(hello[1]),external=int(hello[2]))
            def feed(frames):
                require(len(frames)==1752 and proc.stdin.write(frames)==1752,"P4 short write")
                proc.stdin.flush()
                return get()
            yield feed,grants
            proc.stdin.close()
            require(get()=="DONE 1000 6000 0" and proc.wait(timeout=5)==0 and
                    not proc.stdout.read(1),"P4 cleanup or drop check failed")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=5)
            thread.join(timeout=1)


def decode(data,token,index,last):
    require(len(data)==SIZE and data[:12]==b"AUB2"+token,"truncated or foreign sweep")
    check_crc(data)
    row=dict(zip(KEYS,struct.unpack_from("<21I",data,12)))
    require(row["cycle"]==index and row["status"]==0 and row["checks"]==511,
            f"failed or out-of-order sweep {index}: {row}")
    for k in ("before","active","after"):
        require(0<row["largest_"+k]<=row[k]<=520*1024,"heap bounds")
    require(0<row["minimum"]<=row["active"]<=row["before"]-16384 and
            row["after"]>=row["before"] and row["largest_after"]>=row["largest_before"]
            and 0<row["stack_free"]<=8192,"memory or stack")
    costs=[row[f"dsp{k}_us"] for k in range(6)]
    row["dsp_sweep_us"]=sum(costs)
    costs.extend(row[k] for k in ("start_us","generate_us","stop_us"))
    require(min(costs)>0 and sum(costs)<=row["cycle_us"]<2000000,"timing")
    tiles=[]
    for k,hz in enumerate(CENTERS):
        p=data[OFFSET+k*292:OFFSET+(k+1)*292]
        check_crc(p)
        tag,seq,ts,center,rate,elapsed,n,w,b=struct.unpack_from("<4sIQIIIHBB",p)
        require(tag==b"AUR1" and seq==6*index+k and ts>last and hz==center and
                (rate,elapsed,n,w,b)==(40000000,0,1024,4,128),"unexpected frame or timestamp")
        require(not last or ts-last<=2000000,"timestamp discontinuity")
        q=struct.unpack_from("<128H",p,32)
        error=max(abs(a-e) for a,e in zip(q,reference(index%8,k)))
        require(error<=1,f"synthetic spectrum sweep {index} tile {k}, error {error}")
        row["max_q6_error"]=max(row.get("max_q6_error",0),error)
        tiles.append(q)
        row[f"tile{k}_start_us"]=last=ts
    require(last-row["tile0_start_us"]+row["dsp5_us"]<=row["cycle_us"],"timestamp span")
    return row,last,tiles


def stats(x):
    return dict(min=min(x),median=statistics.median(x),mean=statistics.mean(x),
                p95=sorted(x)[math.ceil(.95*len(x))-1],max=max(x))


def summary(rows,elapsed):
    require(len(rows)==N and all(r["cycle"]==j for j,r in enumerate(rows)),"incomplete benchmark")
    for key in ("before","largest_before"):
        require(min(r[key] for r in rows)>=rows[0][key],"between-sweep memory loss")
    dsp=[r[f"dsp{k}_us"] for r in rows for k in range(6)]
    active=sum(r["cycle_us"] for r in rows)
    per_s=1e6*N/sum(dsp)
    return dict(sweeps=N,frames=N*6,fft_windows=N*24,q6_values=N*768,columns=N*535,markers=N*17,
                seams=N*5,partial_edge_cells=N*2,max_q6_error=max(r["max_q6_error"] for r in rows),
                dsp_tile_us=stats(dsp),dsp_sweeps_s=per_s,dsp_frames_s=6*per_s,
                dsp_windows_s=24*per_s,active_sweeps_s=1e6*N/active,
                elapsed_s=elapsed,validated_sweeps_s=N/elapsed,aur1_bytes_s=N*1752/elapsed,
                record_bytes_s=N*SIZE/elapsed,
                heap_min_bytes=min(r["minimum"] for r in rows),
                input_heap_max_bytes=max(r["before"]-r["active"] for r in rows),
                stack_peak_used_bytes=8192-min(r["stack_free"] for r in rows),
                heap_end_delta=rows[-1]["after"]-rows[0]["before"],
                largest_end_delta=rows[-1]["largest_after"]-rows[0]["largest_before"],
                exact_recoveries=sum(r["after"]==r["before"] and r["largest_after"]==r["largest_before"]
                                     for r in rows),
                **{k:stats([r[k] for r in rows]) for k in
                   ("start_us","generate_us","dsp_sweep_us","stop_us","cycle_us","stack_free",
                    "before","active","after","largest_before","largest_active","largest_after",
                    "p4_worker_us","host_validate_us","delivery_interval_us")})


def collect(port,token,rows,feed,raw):
    port.timeout=0.25
    deadline=time.monotonic()+12
    banner=bytearray()
    while len(banner)<2048 and time.monotonic()<deadline:
        banner.extend(port.read(1))
        if banner.endswith(b"AURA-DSP2\n"):
            break
    else:
        raise TimeoutError("No DSP2 ready banner")
    verify=Verify()
    started=prior=time.perf_counter_ns()
    require(port.write(b"DSP2"+token)==12,"short request")
    last=0
    for j in range(N):
        deadline=time.monotonic()+4
        data=bytearray()
        while len(data)<SIZE and time.monotonic()<deadline:
            chunk=port.read(SIZE-len(data))
            if not chunk and len(data)<SIZE and getattr(port,"offline_eof",False):
                break
            data.extend(chunk)
        arrived=time.perf_counter_ns()
        raw.write(data)
        row,last,tiles=decode(data,token,j,last)
        line=feed(data[OFFSET:-4])
        row["p4_worker_us"]=verify.compare(j,tiles,line)
        end=time.perf_counter_ns()
        row["host_validate_us"]=(end-arrived)/1000
        row["delivery_interval_us"]=(end-prior)/1000
        prior=end
        rows.append(row)
        if (j+1)%100==0:
            raw.flush()
            print(f"Validated {j+1}/{N} sweeps",flush=True)
    require(not port.read(1),"trailing output")
    require(verify.seams=={2417000000,2429500000,2444500000,2457000000,2467000000}
            and verify.edges=={0,534},"coverage incomplete")
    return summary(rows,(prior-started)/1e9)


def upload(rom,data,image,record):
    from esptool.cmds import load_ram
    from esptool.reset import ClassicReset, DEFAULT_RESET_DELAY
    require(ram.PORT==rom.serial_port and ram.PORT_SET and sha256(data).hexdigest()==PIN,"port or image")
    record["stage"]="auto boot"
    # Use esptool's alternate classic bootloader hold after short-reset sync failures.
    # Record only a count of pending bytes, never the contents of a boot banner.
    record["boot_hold_s"]=DEFAULT_RESET_DELAY+0.5
    ClassicReset(rom._port,record["boot_hold_s"])()
    record["boot_bytes_pending"]=getattr(rom._port,"in_waiting",None)
    record["stage"]="verify"
    chip=ram.verify_rom(rom,image,record["chip"])
    require(chip["revision"]==100 and chip["crystal_mhz"]==40,"expected ESP32 rev 1.0 at 40 MHz")
    record["chip"]=chip
    record["stage"]="RAM upload"
    rom.ram_allowed=True
    try:
        load_ram(rom,data)
    finally:
        rom.ram_allowed=False


def replay(session,exe):
    """Revalidate a completed local archive without any serial or loader API."""
    require(len(session)==16 and all(c in "0123456789abcdef" for c in session),"session ID")
    base=ROOT/"results"/("com16-band-"+session)
    record=json.loads(base.with_suffix(".json").read_text())
    require(record["session"]==session and record["passed"] and record["image"]==PIN and
            record["stage"]=="complete" and len(record["rows"])==N,"incomplete archive")
    verify=Verify()
    last=0
    with base.with_suffix(".aub2").open("rb") as stream, pipeline(exe) as (feed,_):
        require(sha256(stream.read()).hexdigest()==record["stream_sha256"],"archive hash")
        stream.seek(0)
        for j in range(N):
            data=stream.read(SIZE)
            row,last,tiles=decode(data,bytes.fromhex(session),j,last)
            require(all(record["rows"][j][k]==v for k,v in row.items()),"archive metric mismatch")
            verify.compare(j,tiles,feed(data[OFFSET:-4]))
        require(not stream.read(1),"archive length")
    print("PASS offline archive replay",session)


def require_unused_session():
    # This qualification is a single run. Do not retry an uncertain upload,
    # a partial run, or a completed run, even if the host died before JSON.
    for path in (ROOT/"results").glob("com16-band-*.aub2"):
        require(path.stat().st_size==0 and path.with_suffix(".json").is_file(),
                "existing stream or unfinished run, review offline")
    for path in (ROOT/"results").glob("com16-band-*.json"):
        previous=json.loads(path.read_text())
        require(previous.get("stage") in ("P4 host","open","auto boot","verify")
                and previous.get("rows")==[] and previous.get("passed") is False,
                "prior hardware session, use offline replay only")


def approved(data,image,exe):
    require(ram.PORT_SET and sha256(data).hexdigest()==PIN,"port or image")
    require_unused_session()
    token=secrets.token_bytes(8)
    base=ROOT/"results"/("com16-band-"+token.hex())
    record=dict(port=ram.PORT,image=PIN,session=token.hex(),rows=[],passed=False,chip={},
                stage="P4 host",host_sha256=sha256(exe.read_bytes()).hexdigest())
    try:
        with base.with_suffix(".aub2").open("xb") as raw, pipeline(exe) as (feed,grants):
            record["host_grants"]=grants
            record["stage"]="open"
            with ram.fixed_rom()(ram.PORT,115200) as rom:
                upload(rom,data,image,record)
                record["stage"]="benchmark"
                record["summary"]=collect(rom._port,token,record["rows"],feed,raw)
            record["stage"]="P4 teardown"
        record["stream_sha256"]=sha256(base.with_suffix(".aub2").read_bytes()).hexdigest()
        record.update(stage="complete",passed=True)
        print(json.dumps(record["summary"],indent=2))
    except BaseException as exc:
        record["failure"]=repr(exc)
        raise
    finally:
        with base.with_suffix(".json").open("x",encoding="utf-8") as file:
            json.dump(record,file,indent=2)
        if record["rows"]:
            with base.with_suffix(".csv").open("x",newline="",encoding="utf-8") as file:
                writer=csv.DictWriter(file,fieldnames=list(record["rows"][0]))
                writer.writeheader()
                writer.writerows(record["rows"])
        print("Session files",base)


if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__,allow_abbrev=False)
    mode=cli.add_mutually_exclusive_group()
    mode.add_argument("--approved-com16-band-ram-only",action="store_true")
    mode.add_argument("--replay",metavar="SESSION_ID")
    args=cli.parse_args()
    binary,parsed=preflight()
    if args.approved_com16_band_ram_only:
        require_unused_session()
    host=build_host("p4_band_host.exe" if args.approved_com16_band_ram_only else "p4_band_offline.exe")
    prepare()
    if args.approved_com16_band_ram_only:
        approved(binary,parsed,host)
    elif args.replay is not None:
        replay(args.replay,host)
    else:
        print("Offline preflight passed. No device opened.")
