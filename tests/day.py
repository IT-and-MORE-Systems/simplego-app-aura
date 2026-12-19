# SPDX-License-Identifier: AGPL-3.0-only
"""Run the actual C6 and production P4 code with synthetic hardware words."""
from pathlib import Path
import subprocess,sys,tempfile,time
root=Path(__file__).resolve().parents[1]
c6=root/"modules/aura_c6"
shared=root/"modules/dsp"
ports=root/"modules"
spec=root/"modules/simplego_spectrum"
includes=[c6,c6/"include",shared,shared/"include",ports/"rx",ports/"tuning",
          ports/"application",spec/"include",spec/"src"]
sources=[root/"tests/magnitude_day.c",c6/"module.c",c6/"model.c",shared/"spectrum.c",
         ports/"rx/aura_rx.c",ports/"tuning/aura_tuning.c",ports/"application/aura_live.c",
         ports/"application/aura_sealed.c",
         *[spec/"src"/name for name in ("simplego_spectrum.c","aura_hints.c","aura_block.c")]]
with tempfile.TemporaryDirectory(dir=root.parent) as tmp:
    exe=Path(tmp)/"magnitude.exe"
    subprocess.run(["gcc","-O3","-std=c11","-Wall","-Wextra","-Werror",
                    "-D__USE_MINGW_ANSI_STDIO=1","-DAURA_C6_SINGLE_BANK=1","-DAURA_MAGNITUDE_ONLY=1",
                    "-DAURA_C6_SYNTHETIC_ONLY=1",*["-I"+str(d) for d in includes],
                    *sources,"-lbcrypt","-lpsapi","-lm","-o",exe],check=True,cwd=tmp,timeout=120)
    start=time.monotonic()
    subprocess.run([exe,"24"],check=True,cwd=tmp,timeout=1800)
