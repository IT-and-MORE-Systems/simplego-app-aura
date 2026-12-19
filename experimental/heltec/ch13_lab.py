# SPDX-License-Identifier: AGPL-3.0-only
"""Lab-board laboratory helpers. The original locked application remains ineligible."""
import ctypes as c
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path
import time
import esptool as esp
from esptool.reset import ClassicReset, HardReset
from esptool.targets.esp32 import ESP32ROM
from esptool.util import FatalError
from live_ch13 import View, measure, assess
from port_setting import PORT, PORT_SET

ROOT = Path(__file__).resolve().parent
BUILD = ROOT / "build-physical-plan"
APP = 0x10000
SIZE = 8 << 20


def require(ok, reason):
    if not ok:
        raise RuntimeError(reason)


class Blob(c.Structure):
    _fields_ = [("length", c.c_uint32), ("data", c.c_void_p)]


def dpapi(data, decrypt=False):
    """Authenticated Windows current-user protection. Never persist plaintext."""
    lib = c.WinDLL("crypt32", use_last_error=True)
    fn = lib.CryptUnprotectData if decrypt else lib.CryptProtectData
    buf = c.create_string_buffer(data)
    source = Blob(len(data), c.addressof(buf))
    out = Blob()
    try:
        if not fn(c.byref(source), None, None, None, None, 1, c.byref(out)):
            raise c.WinError(c.get_last_error())
        return c.string_at(out.data, out.length)
    finally:
        c.memset(c.addressof(buf), 0, len(buf))
        if out.data:
            c.memset(out.data, 0, out.length)
            c.windll.kernel32.LocalFree(c.c_void_p(out.data))


class Fixed(ESP32ROM):
    def get_usb_vid_pid(self):
        return None, None


@contextmanager
def loader(*, purpose):
    require(purpose in ("verified-backup", "single-ch13", "recovery"), "Unknown scope")
    require(esp.__version__ == "5.7.0", "Use the reviewed IDF Python")
    with Fixed(PORT, 115200) as rom:
        require(rom.serial_port == PORT and PORT_SET, "Wrong port or no port setting")
        # Retry only ROM synchronization, never the application or its grant.
        for attempt in range(10):
            if attempt % 2 == 0:
                ClassicReset(rom._port,reset_delay=.1 if attempt%4 else .05)()
            time.sleep(.25)
            rom.flush_input()
            try:
                rom.sync()
                break
            except FatalError:
                if attempt == 9:
                    raise
        require(not rom.sync_stub_detected and
                rom.read_reg(rom.CHIP_DETECT_MAGIC_REG_ADDR) == 0x00F01D83 and
                rom.get_chip_revision() == 100 and rom.get_crystal_freq() == 40 and
                not rom.get_secure_boot_enabled() and not rom.get_flash_encryption_enabled(),
                "Board or protection mismatch")
        identity = sha256(bytes(rom.read_mac())).digest()
        stub = rom.run_stub()
        stub.WRITE_FLASH_ATTEMPTS = 1
        stub.get_usb_vid_pid = lambda: (None, None)
        stub.change_baud(460800)
        esp.attach_flash(stub)
        geometry = esp.detect_flash_size(stub)
        print("ESP32 rev 1.0, 40 MHz, flash", geometry, flush=True)
        require(geometry == "8MB" and esp.flash_size_bytes(geometry)==SIZE, "Unknown flash geometry")
        yield stub, identity


def read_all(stub):
    data = esp.read_flash(stub, 0, SIZE, no_progress=True)
    require(data and len(data) == SIZE, "Incomplete flash")
    return data


def open_backup(path, identity):
    data = dpapi(path.read_bytes(), True)
    require(len(data) == SIZE+64 and data[:32] == identity and
            data[32:64] == sha256(data[64:]).digest(), "Invalid recovery data")
    return data[64:]


def backup(stub, identity, path):
    original = read_all(stub)
    require(original == read_all(stub), "Unstable device read")
    encrypted = dpapi(identity + sha256(original).digest() + original)
    with path.open("xb") as f:
        f.write(encrypted)
        f.flush()
        os.fsync(f.fileno())
    require(open_backup(path, identity) == original, "Backup verification failed")
    return original


def replacement(original, image):
    # No bootloader, partition table, NVS or OTA modifications.
    for offset, name in [(4096, "bootloader/bootloader.bin"),
                         (32768, "partition_table/partition-table.bin")]:
        expected = (BUILD/name).read_bytes()
        require(expected and original[offset:offset+len(expected)] == expected,
                "Incompatible boot or partition layout")
    entry = original[32768:36864]
    require(any(entry[i:i+4] == b"\xaa\x50\x00\x00" and
                int.from_bytes(entry[i+4:i+8], "little") == APP and
                int.from_bytes(entry[i+8:i+12], "little") >= len(image)
                for i in range(0, 4096, 32)), "No matching factory slot")
    end = APP + ((len(image)+4095)//4096)*4096
    require(image and end <= SIZE, "Bad image size")
    return original[:APP] + image + original[APP+len(image):end] + original[end:], end


def restore(path, image):
    with loader(purpose="recovery") as (stub, identity):
        original = open_backup(path, identity)
        candidate, end = replacement(original, image)
        current = read_all(stub)
        require(current[:APP] == original[:APP] and current[end:] == original[end:],
                "Unexpected changes outside the authorized region")
        if current != original:
            esp.write_flash(stub, [(APP, original[APP:end])])
        require(read_all(stub) == original, "Recovery incomplete")
        # Leave in loader. Never auto-boot the previous application.


def run():
    raise RuntimeError("HOLD: no independently qualified image and no physical authorization")


def _planned_session():
    # Deliberately unreachable pending independent qualification and a new review.
    image = (BUILD/"aura_heltec.bin").read_bytes()
    require(False, "No approved image digest or lab authorization")
    view = View()
    path = ROOT / f"ch13_{time.time_ns()}.dpapi"
    dirty = False
    try:
        with loader() as (stub, identity):
            original = backup(stub, identity, path)
            candidate, end = replacement(original, image)
            dirty = True
            esp.write_flash(stub, [(APP, candidate[APP:end])])
            require(read_all(stub) == candidate, "Install mismatch")
            port = stub._port
            port.baudrate = 115200
            port.timeout = 2
            port.write_timeout = .25
            port.reset_input_buffer()
            HardReset(port)()
            rows = measure(view, port)
            result = assess(rows)
            with path.with_suffix(".json").open("x", encoding="utf-8") as out:
                json.dump(dict(rows_us_db_bins_q6=rows, emission="unverified", **result), out)
            view.trial_waterfall.write(str(path.with_suffix(".png")), format="png")
    finally:
        if dirty:
            restore(path, image)
    view.status.config(text=f"Restored and verified. Contrast {result['repeatable']}")
    view.root.mainloop()


if __name__ == "__main__":
    run()
