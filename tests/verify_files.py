# SPDX-License-Identifier: AGPL-3.0-only
"""Check all distributed files against the release manifest."""
from hashlib import sha256
from pathlib import Path
root=Path(__file__).resolve().parents[1]
manifest=root/"SHA256SUMS"
expected={}
for line in manifest.read_text(encoding="utf-8").splitlines():
    digest,name=line.split("  ",1)
    if name in expected:
        raise SystemExit("Duplicate manifest entry")
    expected[name]=digest
files={p.relative_to(root).as_posix():p for p in root.rglob("*")
       if p.relative_to(root).parts[0]!=".git" and p.is_file() and p!=manifest}
if files.keys()!=expected.keys():
    raise SystemExit("File inventory changed: "+str(files.keys()^expected.keys()))
for name,path in files.items():
    if path.is_symlink() or sha256(path.read_bytes()).hexdigest()!=expected[name]:
        raise SystemExit("Integrity mismatch: "+name)
print("PASS",len(files),"files verified")
