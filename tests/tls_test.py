# SPDX-License-Identifier: AGPL-3.0-only
"""Build native SDK libraries outside the tree. RAM-only test identities via stdin."""
import datetime as dt
import os,sys,struct,subprocess
from pathlib import Path
from cryptography import x509
from cryptography.hazmat.primitives import hashes,serialization as ser
from cryptography.hazmat.primitives.asymmetric import ec

root=Path(__file__).resolve().parents[1]
sdk=Path(os.environ["IDF_PATH"])/"components/mbedtls/mbedtls"
build=Path(sys.argv[1]).resolve()
if root in build.parents or build==root:
    raise ValueError("Use an external build directory")
os.environ["PYTHONDONTWRITEBYTECODE"]="1"
def run(*args,**kw):
    subprocess.run(args,check=True,**kw)
native=root/"tests/native"
secure=root/"modules/secure"
vendor=root/"dependencies/esp_hosted/coprocessor/features/eh_cp_feat_peer_data"
buffers="-DMBEDTLS_SSL_IN_CONTENT_LEN=16384 -DMBEDTLS_SSL_OUT_CONTENT_LEN=4096"
run("cmake","-G","Ninja","-S",sdk,"-B",build,"-DCMAKE_C_COMPILER=gcc",
    "-DCMAKE_BUILD_TYPE=Release","-DENABLE_TESTING=OFF","-DENABLE_PROGRAMS=OFF",
    "-DGEN_FILES=OFF","-DMBEDTLS_FATAL_WARNINGS=OFF",
    '-DCMAKE_C_FLAGS=-I"'+native.as_posix()+'" -fstack-usage -finstrument-functions '+buffers)
run("cmake","--build",build,"--parallel","5")
exe=build/"probe.exe"
run("gcc","-O2","-std=c11","-D__USE_MINGW_ANSI_STDIO=1","-Wall","-Wextra","-Werror","-fstack-usage","-finstrument-functions",
    "-I",sdk/"include","-I",sdk/"tf-psa-crypto/include",
    "-I",sdk/"tf-psa-crypto/drivers/builtin/include","-I",secure,
    *buffers.split(),"-I",root/"tests/cp_sdk","-I",root/"tests/sdk","-I",vendor/"include",
    vendor/"src/eh_cp_feat_peer_data.c",native/"probe.c",secure/"aura_tls.c",secure/"aura_pipe.c",secure/"aura_session.c","-DAURA_NATIVE_PSA",
    "-L",build/"library","-lmbedtls","-lmbedx509","-ltfpsacrypto",
    "-Wl,--wrap=calloc,--wrap=free,--wrap=psa_crypto_init,--wrap=psa_generate_random","-lbcrypt","-ladvapi32","-lws2_32","-o",exe,cwd=build)
def name(label):
    return x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME,label)])
ca=ec.generate_private_key(ec.SECP256R1())
key=ec.generate_private_key(ec.SECP256R1())
now=dt.datetime.now(dt.timezone.utc)
def issue(subject,k,root_cert):
    b=x509.CertificateBuilder().issuer_name(name("Test P4 authority")).subject_name(name(subject))
    b=b.public_key(k.public_key()).serial_number(x509.random_serial_number())
    b=b.not_valid_before(now-dt.timedelta(days=1)).not_valid_after(now+dt.timedelta(days=1))
    b=b.add_extension(x509.BasicConstraints(ca=root_cert,path_length=None),critical=True)
    if not root_cert:
        b=b.add_extension(x509.SubjectAlternativeName([x509.DNSName(subject)]),critical=False)
    return b.sign(ca,hashes.SHA256()).public_bytes(ser.Encoding.DER)
items=[issue("Test P4 authority",ca,True),issue("aura-p4.invalid",key,False),
       key.private_bytes(ser.Encoding.DER,ser.PrivateFormat.PKCS8,ser.NoEncryption())]
ca=ec.generate_private_key(ec.SECP256R1())
items.append(issue("Test P4 authority",ca,True))
run(exe,input=b"".join(struct.pack("<I",len(data))+data for data in items),timeout=45,cwd=build)
