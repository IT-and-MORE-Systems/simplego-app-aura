# SPDX-License-Identifier: AGPL-3.0-only
from lab_once import PATH, BUILD, receive, consume, load_grant, SPENT, View
from ch13_lab import require, loader, open_backup, read_all, APP, SIZE, sha256, esp
import sys
import json

PIN = "LOCAL_REVIEW_REQUIRED"
DONE = PATH.with_suffix(".restored")
DIAG = False
LENGTH = 531424


def select_diag():
    global PIN, BUILD, PATH, SPENT, DONE, DIAG, LENGTH
    import lab_once
    DIAG=True
    PIN="LOCAL_REVIEW_REQUIRED"
    LENGTH=534992
    BUILD=lab_once.LAB/"build-diag"
    PATH=PATH.with_name("ch13_diagnostic.dpapi")
    SPENT=lab_once.SPENT=lab_once.LAB/"diagnostic.consumed"
    lab_once.LOG=PATH.with_suffix(".json")
    DONE=PATH.with_suffix(".restored")


def preflight():
    require(PATH.is_file() and not DONE.exists(), "Missing recovery material or already restored")
    image = (BUILD/"aura_once.bin").read_bytes()
    require(sha256(image).hexdigest()==PIN and len(image)==LENGTH, "Unreviewed lab app")
    cfg = json.loads((BUILD/"config/sdkconfig.json").read_text())
    require(cfg["IDF_TARGET"]=="esp32" and cfg["ESP_REV_MIN_FULL"]==100 and
            cfg["XTAL_FREQ"]==40 and not cfg["ESP_PHY_CALIBRATION_AND_DATA_STORAGE"]
            and not cfg.get("AURA_BENCH_APPROVED"), "Wrong configuration")
    return image


def layout(original, image):
    # Exact lab-board resident profile. The v5.5.2 loader supports newer IDF apps.
    # Lab build output includes an unused bootloader; never install it.
    from esptool.bin_image import LoadFirmwareImage
    boot = original[4096:32768]
    table = original[32768:36864]
    require(len(original)==SIZE and sha256(boot).hexdigest()==
            "LOCAL_REVIEW_REQUIRED"
            and b"v5.5.2" in boot, "Unknown bootloader")
    stock=(BUILD.parent/"stock.bin").read_bytes()
    require(len(stock)==3072 and table[:3072]==stock and sha256(table).hexdigest()==
            "LOCAL_REVIEW_REQUIRED"
            and table[64:76]==bytes.fromhex("aa5000000000010000001000"), "Not the approved factory layout")
    end=APP+((len(image)+4095)//4096)*4096
    require(end<=APP+0x100000 and sha256(image).hexdigest()==PIN, "Image extent")
    for data in (boot,original[APP:APP+0x100000],image):
        fw=LoadFirmwareImage("esp32",data)
        require(fw.chip_id==0 and fw.min_rev_full<=100<=fw.max_rev_full and
                fw.flash_mode==2 and fw.flash_size_freq==32 and fw.append_digest and
                fw.calc_digest==fw.stored_digest and fw.checksum==fw.calculate_checksum(),
                "Flash header, revision or image integrity mismatch")
    return original[:APP]+image+original[APP+len(image):],end


def write(stub, address, data):
    require(address%4096==0 and len(data)%4096==0 and address+len(data)<=SIZE,"Bad extent")
    esp.write_flash(stub,[(address,data)],no_progress=True)


def recovery():
    require(SPENT.read_text()==PIN and not DONE.exists(), "No pending recovery")
    image=preflight()
    print("Recovery only. No further receiver boots.",flush=True)
    with loader(purpose="recovery") as (stub, identity):
        original = open_backup(PATH,identity)
        _, end = layout(original,image)
        current=read_all(stub)
        require(current[:APP]==original[:APP] and current[end:]==original[end:],
                "Unexpected change outside application")
        if current!=original:
            write(stub,APP,original[APP:end])
        require(read_all(stub)==original,"Recovery verification failed")
        with DONE.open("x") as f:
            f.write("Original flash restored. All 8388608 bytes equal to decrypted lab-board backup.\n")
        print(DONE.read_text(),flush=True)


def execute():
    image=preflight()
    key=load_grant(DIAG)
    dirty=False
    try:
        with loader(purpose="single-ch13") as (stub,identity):
            original=open_backup(PATH,identity)
            candidate,end=layout(original,image)
            require(read_all(stub)==original, "Flash changed since verified backup")
            consume(PIN)
            dirty=True
            write(stub,APP,candidate[APP:end])
            require(read_all(stub)==candidate,"Temporary image verification failed")
            print("Temporary installation verified.",flush=True)
            view=View()
            receive(stub,view,key,DIAG)
    finally:
        if dirty:
            recovery()


if __name__=="__main__":
    if sys.argv[1:]==["--restore-diagnostic-only"]:
        select_diag()
        recovery()
    elif sys.argv[1:]==["--renewed-approval-single-diagnostic"]:
        from ch13_lab import backup
        select_diag()
        require(not SPENT.exists() and not PATH.exists() and not DONE.exists()
                and not PATH.with_suffix(".startup").exists(),"Not a fresh attempt")
        load_grant(True)
        with loader(purpose="verified-backup") as (stub, identity):
            backup(stub, identity, PATH)
        execute()
    elif sys.argv[1:]==["--restore-only"]:
        recovery()
    elif sys.argv[1:]==["--single-ch13"]:
        execute()
    else:
        raise SystemExit("No action")
