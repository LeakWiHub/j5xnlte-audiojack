#!/usr/bin/env bash
# Builds the recovery zips from the CI outputs.
# Usage: scripts/make-recovery-zip.sh <overlay.apk> <j5x-audiojack binary> [outdir]
# Writes j5xnlte-audiojack-install.zip and j5xnlte-audiojack-uninstall.zip.
set -euo pipefail
APK=$1; BIN=$2; OUT=${3:-.}
HERE=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mk() { # $1 action, $2 zip
  local d=$T/$1; rm -rf "$d"; mkdir -p "$d/META-INF/com/google/android"
  cp "$HERE/recovery/update-binary" "$HERE/recovery/updater-script" "$d/META-INF/com/google/android/"
  printf '%s\n' "$1" > "$d/action"
  if [ "$1" = install ]; then
    mkdir -p "$d/files/overlay" "$d/files/bin" "$d/files/etc/init"
    cp "$APK" "$d/files/overlay/j5xnlte-audiojack.apk"
    cp "$BIN" "$d/files/bin/j5x-audiojack"
    cp "$HERE/etc/j5x-audiojack.rc" "$d/files/etc/init/j5x-audiojack.rc"
  fi
  (cd "$d" && rm -f "$2" && zip -qr -X "$2" .)
}
mk install   "$OUT/j5xnlte-audiojack-install.zip"
mk uninstall "$OUT/j5xnlte-audiojack-uninstall.zip"
ls -l "$OUT"/j5xnlte-audiojack-*.zip
