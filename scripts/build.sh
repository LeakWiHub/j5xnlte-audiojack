#!/usr/bin/env bash
# Builds overlay into j5xnlte-audiojack.apk (static RRO for package "android").
# Usage: build-overlay.sh <build-tools dir> <android.jar> <out dir>
set -euo pipefail
BT=$1; JAR=$2; OUT=$3
mkdir -p "$OUT"
"$BT/aapt2" compile --dir overlay/res -o "$OUT/res.zip"
"$BT/aapt2" link -o "$OUT/unsigned.apk" -I "$JAR" --manifest overlay/AndroidManifest.xml \
    --min-sdk-version 34 --target-sdk-version 35 "$OUT/res.zip"
"$BT/zipalign" -f 4 "$OUT/unsigned.apk" "$OUT/aligned.apk"
rm -f "$OUT/k.jks"
keytool -genkeypair -keystore "$OUT/k.jks" -storepass j5xnlte -keypass j5xnlte -alias k -keyalg RSA -keysize 2048 \
    -validity 10000 -dname "CN=j5xnlte overlay" >/dev/null
"$BT/apksigner" sign --ks "$OUT/k.jks" --ks-pass pass:j5xnlte --out "$OUT/j5xnlte-audiojack.apk" "$OUT/aligned.apk"
"$BT/aapt2" dump badging "$OUT/j5xnlte-audiojack.apk" | head -5
