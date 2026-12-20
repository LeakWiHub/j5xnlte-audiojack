# j5xnlte-audiojack

Headset jack detection for Samsung Galaxy J5 2016 (j5xnlte) on an Android 15 GSI.

The kernel reports the jack as an input device (`msm8916-1mic Headset Jack`, `SW_HEADPHONE_INSERT`) and has no `switch/h2w`
class. `WiredAccessoryManager` only reads input jacks when `config_useDevInputEventForAudioJack` is true, which it is not on a
plain GSI. This is a static resource overlay (RRO) for package `android` that sets it.

Status: implemented; built by CI (not yet run); not verified on the device. Audio routing to the headphones (codec mixer) is a
separate step and is not part of this project yet.

## What it does
1. `overlay/`: static RRO, `config_useDevInputEventForAudioJack=true`, so Android reads the jack from the input device.
2. `scripts/install.sh` adds a "Wired Headphones" device port and route to `/vendor/etc/primary_audio_policy_configuration.xml`
   (backup `.orig`), because the AIDL example audio HAL takes its ports from that file. Without it the policy has no headphone output.
3. `daemon/j5x-audiojack.c`: the example HAL only writes PCM to card0 and never touches the mixer. The daemon follows
   `msm8916-1mic Headset Jack` and switches the codec path (speaker: `SPK DAC Switch` on, `HPHL/HPHR` ZERO; headphones:
   `RX2 MIX1 INP1`=RX2, `RDAC2 MUX`=RX2, `HPHL/HPHR` Switch, `SPK DAC Switch` off). It also follows the device Android routes the
   output stream to (the audio HAL logs `updateStreamsConnectedState ... connected to: [... OUT_SPEAKER ...]`), so choosing
   "this phone" in the output switcher with a plugged jack gives the speaker path. Only log lines from the audio HAL pid count.
4. Restart watchdog (workaround): the strace of the audio HAL shows that after a seek the PCM underruns (`EPIPE`), the HAL calls
   `PREPARE` and keeps the PCM open; sometimes the sound stays hoarse until the PCM is closed. The daemon watches
   `/proc/asound/card0/pcm0p/sub0/status`; when `trigger_time` changes while the same pid keeps the PCM open it toggles
   `PRI_MI2S_RX Audio Mixer MultiMedia1` 0 -> 1 (500 ms apart). Each seek therefore costs a short silence. Off:
   `setprop vendor.j5x.audiojack.xrunfix 0`; pause length: `vendor.j5x.audiojack.reset_ms` (100..2000). The cause is not found
   (the route is `q6routing`, the Q6 DSP path, not `lpass-cpu`); this only hides it.
5. Coexistence with the modem HAL (`j5xnlte-qmi-ril`): during a call the modem HAL owns the codec, so the daemon writes nothing
   while `PRI_MI2S_RX Voice Mixer CS-Voice` is on. After a call the modem HAL runs `j5x-audio-routing.sh` (speaker amp on,
   `HPHL/HPHR` untouched); the daemon reads `SPK DAC Switch`, `HPHL`, `HPHR` back once a second outside calls and re-applies its
   route when they differ (log: `codec route changed by someone else`). Call audio with a plugged headset is still chosen by the
   modem HAL from its own `voice_route` file (`earpiece|speaker|headset`), it does not follow the jack. Not verified on the device.

Verified on the device (user reports/dumpsys): jack events, overlay active, Android selects "Wired headphones", the headphone path
by hand with tinymix (speaker goes silent). Verified by hand: toggling that mixer control while the sound was hoarse made it clean. Not verified: the daemon itself and its restart detection on the device (including the headphone variant of that log line, assumed `OUT_HEADPHONE`), the CI build, microphone of a 4-pole headset,
headset buttons, behaviour during and after a call (the modem project restores the speaker path when a call ends).

## Install (root adb, device on /vendor writable)
```sh
gh run download -n j5xnlte-audiojack
bash scripts/install.sh j5xnlte-audiojack.apk j5x-audiojack && adb reboot
```
## Check
```sh
adb shell 'cmd overlay list android | grep -i audiojack; logcat -d -s j5x-audiojack | tail'
adb shell 'dumpsys audio | grep -E "Devices:" | sort | uniq -c'
```
## Remove
```sh
bash scripts/uninstall.sh && adb reboot
```
If the device does not boot after the XML change, restore `/vendor/etc/primary_audio_policy_configuration.xml.orig` over the file from recovery.
