#!/usr/bin/env bash
# Usage: build-daemon.sh <ndk dir> <out dir>
set -euo pipefail
NDK=$1; OUT=$2
CC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android34-clang
mkdir -p "$OUT"
"$CC" -O2 -Wall -Wextra -fPIE -pie -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wl,-z,relro,-z,now \
    -o "$OUT/j5x-audiojack" daemon/j5x-audiojack.c -llog
