# SPDX-License-Identifier: AGPL-3.0-only
"""Windows native fault and lifecycle regression. No bus or hardware entry."""
import subprocess,tempfile,sys
from pathlib import Path
here=Path(__file__).resolve().parent
m=here.parent/"modules"
cp=here.parent/"dependencies/esp_hosted/coprocessor/features/eh_cp_feat_peer_data"
a=m/"simplego_spectrum"
includes=[here/"cp_sdk",here/"sdk",cp/"include",a/"include",a/"src",
          m/"aura_c6/include",m/"dsp/include",
          *[m/n for n in ("aura_c6","dsp","rx","tuning","bank","secure","hosted","owner","application","cp_endpoint")],
          here.parent/"dependencies/esp_hosted/host/features/eh_host_feat_peer_data/include"]
sources=[here/"secure_rate.c",cp/"src/eh_cp_feat_peer_data.c",
         *(m/n for n in """aura_c6/module.c aura_c6/model.c dsp/spectrum.c rx/aura_rx.c
            tuning/aura_tuning.c bank/aura_bank.c secure/aura_secure.c secure/aura_source.c
            hosted/aura_hosted_transport.c owner/aura_route.c cp_endpoint/aura_cp_endpoint.c cp_endpoint/aura_lease.c
            application/aura_app.c application/aura_live.c application/aura_sealed.c simplego_spectrum/src/aura_block.c
            simplego_spectrum/src/aura_hints.c simplego_spectrum/src/simplego_spectrum.c""".split())]
with tempfile.TemporaryDirectory(dir=here) as tmp:
    exe=Path(tmp)/"test.exe"
    subprocess.run(["gcc","-O3","-std=c11","-Wall","-Wextra","-Werror",
        "-D__USE_MINGW_ANSI_STDIO=1","-D_WIN32_WINNT=0x0602","-DAURA_CP_NATIVE=1",
        "-DAURA_SECURE=1","-DAURA_C6_SINGLE_BANK=1","-DAURA_MAGNITUDE_ONLY=1","-DAURA_C6_TEST=1",
        "-DAURA_C6_SYNTHETIC_ONLY=1",*["-I"+str(d) for d in includes],
        *sources,"-lbcrypt","-lpsapi","-lm","-o",exe],cwd=tmp,check=True,timeout=240)
    for suite in (sys.argv[1:] or ("lease","barriers","0")):
        assert suite in {"0","cycles","barriers","wall","lease","app"}
        subprocess.run([exe,suite],cwd=tmp,check=True,timeout=120)
