#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p out
dir=$(mktemp -d out/replay.XXXXXX)
trap 'rm -rf -- "$dir"' EXIT
clang -std=c17 -Wall -Wextra -Werror tests/routes.c -o "$dir/routes"
"$dir/routes"
clang -std=c17 -Wall -Wextra -Werror tests/voices.c -lm -o "$dir/voices"
"$dir/voices"
BLOOD_CPU=x86-64 blood build --emit ir --target x86_64-unknown-linux-gnu -o "$dir/ir"
clang -O1 -Wno-override-module "$dir/ir/"*.ll tests/replay.c -o out/replay -lcurl -lm -pthread -ldl
python3 tests/server.py
