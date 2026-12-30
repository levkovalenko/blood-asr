"""Package exactly the reviewed files after the build or the signing step."""
from hashlib import sha256
from pathlib import Path
import re
import struct
import sys
import zipfile

root = Path(__file__).resolve().parents[1]
stage = root / "out" / "bundle"
if len(sys.argv) != 2 or sys.argv[1] not in {"unsigned", "signed"}:
    raise SystemExit("Expected signed or unsigned")
mode = sys.argv[1]
version = (root / "out/version.txt").read_text().strip()
if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
    raise SystemExit("Invalid version")
files = (
    "BloodASR.exe", "README.md", "README.ru.md", "PRIVACY.md", "LICENSE",
    "licenses/LocalASR.txt", "licenses/WebRTC.txt", "licenses/Blood-MIT.txt", "licenses/LLVM-MinGW.txt",
    "licenses/THIRD-PARTY-NOTICES.md", "licenses/UNICODE-LICENSE.txt",
)
pe = (stage / files[0]).read_bytes()
offset, = struct.unpack_from("<I", pe, 60)
if pe[:2] != b"MZ" or pe[offset:offset+6] != b"PE\0\0\x64\x86":
    raise SystemExit("Expected AMD64 PE")
# Windows checks Authenticode trust separately. Here we only inspect the certificate table.
cert, length = struct.unpack_from("<II", pe, offset + 24 + 112 + 8*4)
if mode == "unsigned" and (cert or length):
    raise SystemExit("Unexpected certificate table")
if mode == "signed" and (not cert or length < 8 or cert + length > len(pe)):
    raise SystemExit("Missing or invalid certificate table")
for field in ("BloodASR", "BloodASR.exe", version + ".0"):
    if (field + "\0").encode("utf-16le") not in pe:
        raise SystemExit(f"Missing PE metadata {field}")
dest = root / "dist"
dest.mkdir(exist_ok=True)
name = f"BloodASR-{version}-win-x64-{mode}"
path = dest / (name + ".zip")
with zipfile.ZipFile(path, "w") as archive:
    for file in files:
        entry = zipfile.ZipInfo(f"{name}/{file}", (2026, 1, 1, 0, 0, 0))
        entry.create_system = 3
        entry.external_attr = (0o100755 if file.endswith(".exe") else 0o100644) << 16
        archive.writestr(entry, (stage / file).read_bytes(), compress_type=zipfile.ZIP_DEFLATED)
with zipfile.ZipFile(path) as archive:
    if archive.testzip() is not None or archive.read(name + "/" + files[0]) != pe:
        raise SystemExit("ZIP integrity check failed")
digest = sha256(path.read_bytes()).hexdigest()
path.with_suffix(".zip.sha256").write_bytes(f"{digest}  {path.name}\n".encode())
print(f"{digest}  {path.name}")
