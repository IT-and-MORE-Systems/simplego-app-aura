# SPDX-License-Identifier: AGPL-3.0-only
"""Serial port of the Heltec lab board: a user setting, never a built-in value.

Set the environment variable SIMPLEGO_AURA_PORT (for example COM3), or put the port name on the
first line of the git-ignored file aura_port.local next to this file. Only COM<1..255> is accepted.
Without a setting PORT is "COM0" and PORT_SET is False: offline tests still run, a real port is refused.
"""
import os
import re
from pathlib import Path

_NAME = re.compile(r"COM([0-9]{1,3})")


def _read():
    value = os.environ.get("SIMPLEGO_AURA_PORT", "").strip()
    if not value:
        path = Path(__file__).resolve().parent / "aura_port.local"
        if path.is_file():
            lines = path.read_text(encoding="ascii", errors="ignore").splitlines()
            value = lines[0].strip() if lines else ""
    m = _NAME.fullmatch(value)
    if m and 1 <= int(m.group(1)) <= 255:
        return value
    return None


_VALUE = _read()
PORT = _VALUE or "COM0"
PORT_SET = _VALUE is not None
