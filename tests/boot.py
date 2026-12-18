# SPDX-License-Identifier: AGPL-3.0-only
import subprocess,tempfile
from pathlib import Path
r=Path(__file__).resolve().parents[1]
cp=r/"modules/cp_endpoint"
with tempfile.TemporaryDirectory(dir=r.parent) as tmp:
    app=Path(tmp)/"boot.exe"
    subprocess.run(["gcc","-O2","-std=c11","-Wall","-Wextra","-Werror",
        "-I",cp,"-I",r/"modules/rx",cp/"aura_boot.c",r/"tests/native/boot.c","-o",app],
        cwd=tmp,check=True)
    for mode in range(5):
        subprocess.run([app,str(mode)],cwd=tmp,check=True,timeout=5)
