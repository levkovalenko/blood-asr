#!/usr/bin/env bash
# Linux x86_64 -> Windows 10/11 x64. No SDK installation or downloads.
set -euo pipefail
cd "$(dirname "$0")"
export BLOOD_CPU=x86-64
blood --version | grep -F 'blood 0.0.26 '
blood check
blood test
mkdir -p out
dir=$(mktemp -d out/windows.XXXXXX)
trap 'rm -rf -- "$dir"' EXIT
blood build --emit ir --target x86_64-pc-windows-msvc -o "$dir/ir"
# The IR exporter supplies the compiler's own Windows identity. Embed the app's instead.
version=$(bash scripts/version.sh)
printf '#define APP_VERSION_NUMBERS %s,0\n#define APP_VERSION "%s.0"\n' "${version//./,}" "$version" > "$dir/version.h"
x86_64-w64-mingw32-windres -I "$dir" -i win/resources.rc -o "$dir/resources.o"
cc=x86_64-w64-mingw32-clang
x86_64-w64-mingw32-windres -c 65001 -i win/panel.rc -o "$dir/panel.o"
"$cc" -std=c17 -Wall -Wextra -Werror -fsyntax-only win/*.c
"$cc" -Oz -march=x86-64 -Wno-override-module -ffunction-sections -fdata-sections \
  "$dir/ir/"*.ll "$dir/resources.o" "$dir/panel.o" win/*.c \
  -mwindows -s -Wl,--stack,8388608,--gc-sections,--no-insert-timestamp \
  -lcrypt32 -lsynchronization -lbcrypt -lws2_32 -lwinhttp -lwinmm -lshell32 -lgdi32 -luser32 -ladvapi32 -lcomctl32 -lpsapi -lcomdlg32 -lole32 -lmfuuid -luuid \
  -o "$dir/BloodASR.exe"
if [[ "${BUILD_UI_TEST:-}" == 1 ]]; then
"$cc" -Oz -march=x86-64 -Wno-override-module -ffunction-sections -fdata-sections \
  tests/desktop.c "$dir/resources.o" "$dir/panel.o" win/*.c \
  -mconsole -s -Wl,--stack,8388608,--gc-sections,--no-insert-timestamp \
  -lcrypt32 -lsynchronization -lbcrypt -lws2_32 -lwinhttp -lwinmm -lshell32 -lgdi32 -luser32 -ladvapi32 -lcomctl32 -lpsapi -lcomdlg32 -lole32 -lmfuuid -luuid \
  -o out/desktop-test.exe
sources=(tests/test_audio.c tests/test_files.c)
for f in win/*.c; do
    if [[ $f != win/audio.c && $f != win/files.c ]]; then sources+=("$f"); fi
done
"$cc" -Oz -march=x86-64 -Wno-override-module -ffunction-sections -fdata-sections \
  "$dir/ir/"*.ll "$dir/resources.o" "$dir/panel.o" "${sources[@]}" \
  -mwindows -s -Wl,--stack,8388608,--gc-sections,--no-insert-timestamp \
  -lcrypt32 -lsynchronization -lbcrypt -lws2_32 -lwinhttp -lwinmm -lshell32 -lgdi32 -luser32 -ladvapi32 -lcomctl32 -lpsapi -lcomdlg32 -lole32 -lmfuuid -luuid \
  -o out/dictation-test.exe
fi
mv "$dir/BloodASR.exe" out/
sha256sum out/BloodASR.exe
