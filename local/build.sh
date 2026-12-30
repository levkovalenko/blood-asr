#!/usr/bin/env bash
# Run from the repository root. Fetch only pinned sources, never the upstream models/ tree.
set -euo pipefail
export CARGO_TARGET_DIR="$PWD/out/cargo"
src=out/tinyasr
mkdir -p "$src"
revision=c2e03f26442ab2e4b9e14c3919a85eede2f86d84
while read -r hash file; do
    if [[ ! -f "$src/$file" ]]; then
        mkdir -p "$src/$(dirname "$file")"
        curl -fsSL --retry 3 --proto '=https' "https://raw.githubusercontent.com/dkaraush/tinyasr/$revision/$file" -o "$src/$file.tmp"
        echo "$hash  $src/$file.tmp" | sha256sum -c -
        mv "$src/$file.tmp" "$src/$file"
    fi
done < local/tinyasr.sha256
(cd "$src" && sha256sum -c - < ../../local/tinyasr.sha256)
cargo test --locked --manifest-path local/Cargo.toml
cargo build --locked --release --target x86_64-pc-windows-gnu --manifest-path local/Cargo.toml
python3 - <<'PY'
import json, pathlib, subprocess
packages = json.loads(subprocess.check_output([
    "cargo", "metadata", "--locked", "--format-version=1", "--manifest-path", "local/Cargo.toml",
    "--filter-platform", "x86_64-pc-windows-gnu"
]))["packages"]
with open("out/LocalASR.txt","w",encoding="utf-8") as notes:
    print("Telegram TinyASR / https://github.com/dkaraush/tinyasr (unmodified library)", file=notes)
    print("Optional models / https://huggingface.co/TelegramMessenger/TinyASR",file=notes)
    print("Silero VAD / https://github.com/snakers4/silero-vad",file=notes)
    print(pathlib.Path("local/Silero.txt").read_text(), file=notes)
    for p in packages:
        if p["name"] == "blood_local": continue
        print(p["name"], p["version"], p.get("repository"), file=notes)
        licenses = sorted(pathlib.Path(p["manifest_path"]).parent.glob("LICENSE*"))
        if not licenses: raise SystemExit("Missing license for " + p["name"])
        for f in licenses: print(f.read_text(), file=notes)
PY
