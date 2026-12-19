# SPDX-License-Identifier: AGPL-3.0-only
"""Reject misleading disassembly annotations even with unchanged ELF bytes."""
import contextlib
import io
from pathlib import Path
import runpy
from unittest.mock import patch

audit=Path(__file__).with_name("phy_audit.py")
listing=audit.parents[1]/"build-rx40"/"receiver-asm.txt"
read=Path.read_text
original=read(listing)
with contextlib.redirect_stdout(io.StringIO()):
    runpy.run_path(str(audit))

for source,replacement in (
    ("400d08a8 <_stext+0x888> (3f406048 <phy_init_data>)",
     "400d08ac <_stext+0x888> (3f406048 <phy_init_data>)"),
    ("3ffc5f19 <re_entry>", "3ffc5f1a <re_entry>"),
    ("4012c300 <phy_wakeup_init>", "4012c304 <phy_wakeup_init>"),
    ("400d9f93:\t2c0c", "400d9f93:\t1c0c"),
):
    if source not in original:
        raise RuntimeError("Review updated disassembly before running mutation tests")
    mutated=original.replace(source,replacement)
    def altered(path,*args,**kwargs):
        return mutated if path.resolve()==listing.resolve() else read(path,*args,**kwargs)
    with patch.object(Path,"read_text",altered),contextlib.redirect_stdout(io.StringIO()):
        try:
            runpy.run_path(str(audit))
        except AssertionError:
            continue
        raise RuntimeError("Accepted inconsistent listing for "+source)
print("PASS clean ELF audit and four rejected in-memory listing mutations")
