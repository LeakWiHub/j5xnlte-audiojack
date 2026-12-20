#!/usr/bin/env bash
set -euo pipefail
X=/vendor/etc/primary_audio_policy_configuration.xml
adb root >/dev/null; adb wait-for-device
adb shell mount -o remount,rw /vendor
adb shell "[ -f $X.orig ] && cp -p $X.orig $X"
adb shell 'rm -f /vendor/overlay/j5xnlte-audiojack.apk /vendor/bin/j5x-audiojack /vendor/etc/init/j5x-audiojack.rc'
echo "removed, reboot: adb reboot"
