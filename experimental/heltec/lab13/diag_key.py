from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives import serialization as s
import sys
from pathlib import Path
here=Path(__file__).resolve().parent
sys.path.insert(0,str(here.parent))
from ch13_lab import dpapi
key=ec.generate_private_key(ec.SECP256R1())
with (here/"diag.dpapi").open("xb") as f:
    f.write(dpapi(key.private_bytes(s.Encoding.DER,s.PrivateFormat.PKCS8,s.NoEncryption())))
with (here/"main/diag_pub.h").open("x") as f:
    f.write("static const unsigned char pub[]={"+",".join(map(str,key.public_key().public_bytes(s.Encoding.X962,s.PublicFormat.UncompressedPoint)))+"};\n")

