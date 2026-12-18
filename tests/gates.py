# SPDX-License-Identifier: AGPL-3.0-only
"""Exercise the synthetic-only admission guard using actual generated Kconfig."""
from pathlib import Path
import subprocess
root=Path(__file__).resolve().parents[1]
import sys
lib=root/"modules/aura_c6"
shared=root/"modules/dsp"
dirs=[Path(sys.argv[1])/"config",lib,lib/"include",shared,shared/"include",
      root/"modules/tuning",root/"modules/rx"]
def check(defines,expected=""):
    args=["gcc","-E","-x","c","-DESP_PLATFORM=1",*["-I"+str(d) for d in dirs],
          *["-D"+d+"=1" for d in defines],"-"]
    r=subprocess.run(args,input='#include "local.h"\n',text=True,stdout=subprocess.DEVNULL,
                     stderr=subprocess.PIPE,timeout=10)
    if (r.returncode!=0)!=bool(expected) or expected not in r.stderr:
        raise AssertionError((defines,r.returncode,r.stderr))
    print("PASS",expected or "manual synthetic combined profile",defines)
defs=["AURA_C6_SINGLE_BANK","AURA_C6_CP_LINK_TEST","AURA_C6_SYNTHETIC_ONLY"]
check(defs)
check(defs+["AURA_RX_QUALIFIED_C6"],"No physical C6 source")
check(defs[:-1],"No physical C6 source")
check(defs[1:],"Manual-start combined")
check(defs+["CONFIG_ESP_HOSTED_AUTO_CALL_INIT_BEFORE_APP_MAIN"],"Manual-start combined")
check(defs+["CONFIG_IEEE802154_ENABLED"],"Only synthetic C6 integration")
check([defs[0],defs[2]],"Isolated C6 processing profile")
