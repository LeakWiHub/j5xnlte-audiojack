#!/usr/bin/env bash
# adb root install. Backs up the audio policy XML, adds the "Wired Headphones" port and route, installs overlay + daemon.
# Usage: install.sh <overlay.apk> <j5x-audiojack binary>
set -euo pipefail
APK=$1; BIN=$2
X=/vendor/etc/primary_audio_policy_configuration.xml
adb root >/dev/null; adb wait-for-device
adb shell mount -o remount,rw /vendor
adb shell "[ -f $X.orig ] || cp -p $X $X.orig"
adb pull $X /tmp/pac.xml >/dev/null
python3 - <<'PY'
p='/tmp/pac.xml'; s=open(p).read()
if 'Wired Headphones' not in s:
    port='''    <devicePort tagName="Wired Headphones" type="AUDIO_DEVICE_OUT_WIRED_HEADPHONE" role="sink">
      <profile name="" format="AUDIO_FORMAT_PCM_16_BIT"
               samplingRates="48000" channelMasks="AUDIO_CHANNEL_OUT_STEREO"/>
    </devicePort>
'''
    route='    <route type="mix" sink="Wired Headphones" sources="primary output"/>\n'
    assert '  </devicePorts>' in s and '  </routes>' in s
    s=s.replace('  </devicePorts>', port+'  </devicePorts>',1).replace('  </routes>', route+'  </routes>',1)
    open(p,'w').write(s)
PY
[ "$(grep -c 'Wired Headphones' /tmp/pac.xml)" = 2 ] || { echo "XML edit failed, nothing pushed"; exit 1; }
adb push /tmp/pac.xml $X >/dev/null
adb shell mkdir -p /vendor/overlay
adb push "$APK" /vendor/overlay/j5xnlte-audiojack.apk >/dev/null
adb push "$BIN" /vendor/bin/j5x-audiojack >/dev/null
adb push etc/j5x-audiojack.rc /vendor/etc/init/j5x-audiojack.rc >/dev/null
adb shell 'chmod 0644 /vendor/etc/primary_audio_policy_configuration.xml /vendor/overlay/j5xnlte-audiojack.apk /vendor/etc/init/j5x-audiojack.rc
chmod 0755 /vendor/bin/j5x-audiojack
chown 0:0 /vendor/etc/primary_audio_policy_configuration.xml
chown 0:2000 /vendor/overlay/j5xnlte-audiojack.apk /vendor/bin/j5x-audiojack /vendor/etc/init/j5x-audiojack.rc'
echo "done, reboot: adb reboot"
