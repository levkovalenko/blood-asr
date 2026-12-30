#!/usr/bin/env bash
# Linux x86_64 -> Windows 10/11 x64. Set VAD_ARCHIVE to use a local WebRTC archive.
set -euo pipefail
cd "$(dirname "$0")"
export BLOOD_CPU=x86-64
blood --version | grep -F 'blood 0.0.26 '
blood check
blood test
bash local/build.sh
local_lib=out/cargo/x86_64-pc-windows-gnu/release/libblood_local.a
mkdir -p out
dir=$(mktemp -d out/windows.XXXXXX)
trap 'rm -rf -- "$dir"' EXIT
blood build --emit ir --target x86_64-pc-windows-msvc -o "$dir/ir"
# The IR exporter supplies the compiler's own Windows identity. Embed the app's instead.
version=$(bash scripts/version.sh)
printf '#define APP_VERSION_NUMBERS %s,0\n#define APP_VERSION "%s.0"\n#define APP_USER_AGENT L"BloodASR/%s"\n' "${version//./,}" "$version" "$version" > "$dir/version.h"
x86_64-w64-mingw32-windres -I "$dir" -i win/resources.rc -o "$dir/resources.o"
cc=x86_64-w64-mingw32-clang
# Static WebRTC VAD, no Python runtime in the shipped application.
vad="$dir/vad"
mkdir -p "$vad"
if [[ -f "${VAD_ARCHIVE:-}" ]]; then
    cp "$VAD_ARCHIVE" "$dir/vad.tgz"
else
    curl -fsSL --retry 3 --proto '=https' https://files.pythonhosted.org/packages/source/w/webrtcvad/webrtcvad-2.0.10.tar.gz -o "$dir/vad.tgz"
fi
echo "f1bed2fb25b63fb7b1a55d64090c993c9c9167b28485ae0bcdd81cf6ede96aea  $dir/vad.tgz" | sha256sum -c -
tar -xzf "$dir/vad.tgz" -C "$vad" --strip-components=1
cp "$vad/LICENSE" out/WebRTC.txt
mkdir "$dir/obj"
(
    cd "$dir/obj"
    x86_64-w64-mingw32-clang -std=c11 -Oz -fwrapv -DWEBRTC_WIN -I../vad/cbits -c ../vad/cbits/webrtc/common_audio/{vad,signal_processing}/*.c
)
x86_64-w64-mingw32-windres -c 65001 -i win/panel.rc -o "$dir/panel.o"
x86_64-w64-mingw32-clang++ -std=c++17 -Oz -fno-exceptions -fno-rtti -c win/paint.cpp -o "$dir/obj/paint.o"
"$cc" -I"$vad/cbits" -I"$dir" -std=c17 -Wall -Wextra -Werror -fsyntax-only win/*.c
"$cc" -I"$vad/cbits" -I"$dir" "$dir/obj/"*.o -Oz -march=x86-64 -Wno-override-module -ffunction-sections -fdata-sections \
  "$dir/ir/"*.ll "$dir/resources.o" "$dir/panel.o" win/*.c \
  -mwindows -s -Wl,--stack,8388608,--gc-sections,--no-insert-timestamp \
  -static "$local_lib" -luserenv -lntdll -lbcryptprimitives -lgdiplus -lshcore -lcrypt32 -lsynchronization -lbcrypt -lws2_32 -lwinhttp -lwinmm -lshell32 -lgdi32 -luser32 -ladvapi32 -lcomctl32 -lpsapi -lcomdlg32 -lole32 -lmfuuid -luuid \
  -o "$dir/BloodASR.exe"
if [[ "${BUILD_UI_TEST:-}" == 1 ]]; then
"$cc" -I"$vad/cbits" -I"$dir" "$dir/obj/"*.o -Oz -march=x86-64 -Wno-override-module -ffunction-sections -fdata-sections \
  -DBLOOD_NETWORK_FIXTURE tests/desktop.c "$dir/resources.o" "$dir/panel.o" win/*.c \
  -mconsole -s -Wl,--stack,8388608,--gc-sections,--no-insert-timestamp \
  -static "$local_lib" -luserenv -lntdll -lbcryptprimitives -lgdiplus -lshcore -lcrypt32 -lsynchronization -lbcrypt -lws2_32 -lwinhttp -lwinmm -lshell32 -lgdi32 -luser32 -ladvapi32 -lcomctl32 -lpsapi -lcomdlg32 -lole32 -lmfuuid -luuid \
  -o out/desktop-test.exe
sources=(tests/local_fixture.c tests/test_audio.c tests/test_files.c tests/test_meeting.c)
for f in win/*.c; do
    if [[ $f != win/audio.c && $f != win/files.c && $f != win/meeting.c ]]; then sources+=("$f"); fi
done
"$cc" -I"$vad/cbits" -I"$dir" "$dir/obj/"*.o -Oz -march=x86-64 -Wno-override-module -ffunction-sections -fdata-sections \
  "$dir/ir/"*.ll "$dir/resources.o" "$dir/panel.o" -DBLOOD_LOCAL_FIXTURE "${sources[@]}" \
  -mwindows -s -Wl,--stack,8388608,--gc-sections,--no-insert-timestamp \
  -static "$local_lib" -luserenv -lntdll -lbcryptprimitives -lgdiplus -lshcore -lcrypt32 -lsynchronization -lbcrypt -lws2_32 -lwinhttp -lwinmm -lshell32 -lgdi32 -luser32 -ladvapi32 -lcomctl32 -lpsapi -lcomdlg32 -lole32 -lmfuuid -luuid \
  -o out/dictation-test.exe
fi
mv "$dir/BloodASR.exe" out/
sha256sum out/BloodASR.exe
