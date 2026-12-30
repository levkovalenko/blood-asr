#!/usr/bin/env bash
# Build on x86-64 Linux. Optional argument points to previously downloaded archives.
set -euo pipefail
cd "$(dirname "$0")/.."
version=$(bash scripts/version.sh)
if [[ "${GITHUB_REF_TYPE:-}" == tag && "${GITHUB_REF_NAME:-}" != "v$version" ]]; then
    echo "Tag does not match package.blood (expected v$version)" >&2
    exit 1
fi
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
downloads=${1:-$work}
fetch() {
    local url=$1 checksum=$2 file="$downloads/$3"
    if [[ ! -f "$file" ]]; then
        curl --fail --location --silent --show-error --retry 3 --proto '=https' "$url" -o "$file"
    fi
    printf '%s  %s\n' "$checksum" "$file" | sha256sum -c -
}
fetch https://github.com/anomalyco/blood/releases/download/v0.0.26/blood-0.0.26-linux-x86_64.tar.gz \
    48d8559540831112ae35d5699db990eec5176566eee8e3ac29505fd34e62c1e6 blood.tgz
fetch https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz \
    7f4e94c4c3a22644d55d161c15c3c0cb4aae2373a83af87e460bb8c0af7058be llvm.tar.xz
mkdir "$work/blood" "$work/mingw"
tar -xzf "$downloads/blood.tgz" -C "$work/blood"
tar -xJf "$downloads/llvm.tar.xz" -C "$work/mingw" --strip-components=1
# Native tests need host clang, not the MinGW clang in the cross compiler folder.
export PATH="$work/blood:/usr/lib/llvm-19/bin:$PATH:$work/mingw/bin"
export BLOOD_STD_STORE="$work/blood/std-store" BLOOD_CPU=x86-64
clang --version
rustup toolchain install 1.94.0 --profile minimal --target x86_64-pc-windows-gnu
export RUSTUP_TOOLCHAIN=1.94.0
bash build.sh
blood lint
blood test --engine native
cc -std=c17 -Wall -Wextra -Werror tests/chord.c -o out/chord
out/chord
bash tests/replay.sh
mkdir -p "$work/bundle/licenses"
cp out/WebRTC.txt out/LocalASR.txt "$work/bundle/licenses/"
cp out/BloodASR.exe PRIVACY.md LICENSE "$work/bundle"
# The portable EXE already embeds the artwork. Omit the repository-only image.
for guide in README.md README.ru.md; do
    sed '/^<img src="assets\/[^"]*\.png"/d' "$guide" > "$work/bundle/$guide"
done
cp "$work/blood"/{THIRD-PARTY-NOTICES.md,UNICODE-LICENSE.txt} "$work/bundle/licenses/"
cp "$work/blood/LICENSE" "$work/bundle/licenses/Blood-MIT.txt"
cp "$work/mingw/LICENSE.TXT" "$work/bundle/licenses/LLVM-MinGW.txt"
rm -rf -- out/bundle
mv "$work/bundle" out/bundle
printf '%s\n' "$version" > out/version.txt
python3 scripts/package.py unsigned
