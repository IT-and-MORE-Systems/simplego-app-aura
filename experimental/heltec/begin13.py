"""Bounded COM16 startup protocol. No port open or retry here."""
import time
import re

EVENT = re.compile(rb"D13 (in|out|ack|reject|boot) (\w+) (-?\d+) (\d+) (\d+)\n")


def startup(port, log, timeout=9):
    def record(line):
        log.write(f"{time.monotonic():.6f} {line}\n")
        log.flush()

    sent = acknowledged = complete = False
    old = port.timeout
    pending = bytearray()
    last = "waiting for READY13"
    deadline = time.monotonic()+timeout
    try:
        port.timeout = .1
        while time.monotonic() < deadline:
            byte = port.read(1)
            if not byte:
                continue
            pending.extend(byte)
            if pending.endswith(b"AURA13DE"):
                raise RuntimeError("New boot challenge during startup")
            if len(pending)>256:
                raise RuntimeError("Overlong startup message")
            if byte!=b"\n":
                continue
            line = bytes(pending)
            pending.clear()
            record(repr(line))
            if line==b"READY13\n" and not sent:
                written = port.write(b"AURA13!\n")
                record(f"command bytes {written}")
                if written!=8:
                    raise RuntimeError("Short command write")
                sent=True
                last="awaiting command acceptance"
                continue
            if line==b"BEGIN13\n" and complete:
                return
            if line in (b"LOCKED\n",b"REFUSED\n",b"FAILED!\n",b"READY13\n",b"BEGIN13\n"):
                raise RuntimeError(f"Invalid startup transition after {last}")
            # ROM boot text can precede a reset report or join a truncated record.
            m=EVENT.search(line)
            if not m:
                continue
            kind, name, result, _, _=m.groups()
            last=f"{kind.decode()} {name.decode()} {int(result)}"
            if kind in (b"reject",b"boot"):
                raise RuntimeError(last)
            if not sent:
                raise RuntimeError("Unexpected event before command")
            if kind==b"ack":
                if acknowledged or name!=b"AURA13" or result!=b"8":
                    raise RuntimeError("Bad command ACK")
                acknowledged=True
            elif not acknowledged:
                raise RuntimeError("Missing command ACK")
            if name==b"aura_start" and kind==b"out":
                complete=result==b"0"
        raise TimeoutError(f"Startup timeout after {last}")
    except Exception as exc:
        record(f"{exc!s}, partial={bytes(pending)!r}")
        raise
    finally:
        port.timeout=old
