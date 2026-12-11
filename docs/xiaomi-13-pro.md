# Xiaomi 13 Pro (nuwa) profile

This branch targets the Xiaomi 13 Pro: `nuwa`, Snapdragon 8 Gen 2 (`SM8550`, `kalama`),
Adreno 740, a 1440 × 3200 LTPO panel at up to 120 Hz, 12 GB of RAM, HyperOS.

It is an unofficial fork of [tiann/iDroid](https://github.com/tiann/iDroid), rebased on its
`main` at the v0.5 release (`45d4d35`). It is not affiliated with or endorsed by the iDroid
authors, Apple or Xiaomi. The app name and package are upstream's; these releases are signed with
a fork key, not the official one, so installing one over official iDroid requires uninstalling it
first (which deletes its app data and firmware). Later builds from this fork install over each
other and keep the firmware. `TRADEMARKS.md` and `docs/building.md` cover distribution. Build
it for your own phone; do not publish it under the iDroid name.

## Upstream since v0.4

The base is upstream v0.5 (`45d4d35`), so the fixes main had after v0.4 are here too:

- the panel's shape from the pictures the host draws (#375): a 1440 × 3200 phone is laid out
  at its own aspect instead of the iPhone's, with no black bands at the ends;
- the two-plane blends drawn in the shader (#152), which is what left Safari's page black or
  frozen in v0.4 (#113, #294);
- two-plane YCbCr textures sampled as textures (#365);
- motion sensors, device motion and screen rotation from Android's sensors (#205);
- Turnip built without Mesa's Android extension filter (#396);
- local (AF_UNIX) sockets for the guest and `lockdownd` keeping the device's name (#357);
- the disk sized to the phone's storage (#384), `"."`/`".."` lookups in a directory (#399),
  counter reads at EL0 for games timing frames (#332), a boot that says why it ended (#325,
  #347) and the audio period timestamp fix (#407).

v0.5 (`45d4d35`) is the base now, so its own release work is here as well: haptics on the
phone's motor (#448), the ring/silent switch following Android's ringer mode (#492), Home from
Android's Back gesture (#281) and AssistiveTouch (#104), the refresh-rate request surviving
surface changes (#71), the GPU fixes (#238, #121, #435, #434, #480), a buffer the host sends
again keeping its handle (#483), `st_rdev` as Darwin's device number (#457), Mach deadlines on
the emulated timebase (#158), the audio clock at the guest's rate (#447), xz-compressed AEA
segments (#473), and the DNS answer fix (#485).

v0.4's own work is present as well: the Camera app using the phone's cameras, the battery level
and volume shared with Android, Android's time zone, the Weather and Calendar widgets and the
wallpaper fix, and the built-in framebuffer reported as the main display (#313). v0.4 also
carries the Turnip path for the Adreno 740; this fork's changes sit on top of it and make that
path the first one tried.

The fork's display changes were rebased onto main's `app/jni/display.c` and
`gpu/host/display_out.hpp` after #375 changed both: the buffer-handle recovery, the release-fence
worker and the window's frame rate still apply on top of the size snapshot #375 added.

## Why the Adreno 740 needs Turnip

Qualcomm's Vulkan driver for the Adreno 740 is below the runtime's floor: no `shaderInt64`,
which metal2vulkan's translated shaders need for buffer addresses. Mesa's Turnip has it, and
upstream v0.4 carries the Turnip path (`docs/gpu/adreno-740-turnip.md`). If the package carries Turnip
(`scripts/build-gpu.sh driver`), iOS draws on the GPU; without it the guide refuses the GPU
and iOS draws on the CPU.

This branch now tries Turnip **first** on every Adreno 740 instead of first spending the
probe and boot on a system driver that is known to be refused
(`DeviceTuning.isAdreno740`, `Gpu.drivers`).

## What this branch changes

| Change | Where | Why it helps on this phone |
| --- | --- | --- |
| Turnip first on Adreno 740 | `app/src/.../DeviceTuning.java`, `Gpu.java` | Takes the GPU path without a failed driver probe first; the guide's GPU check answers in one host start, not two. |
| Fastest refresh rate from the first frame | `DeviceTuning.applyMaxRefresh`, `FrameRate`, `MainActivity.java` | The app's boot animation and the first frames run at 120 Hz instead of the window's default 60 Hz until iOS reports a rate. |
| A frame rate cap in Settings | `SettingsActivity.java` (Display › Frame rate), `FrameRate.java` | Holds iOS's own rate at 60, 90 or 120 Hz (or the panel's fastest). A cap costs frames, not correctness: the window and the guest are both held to it. Useful when the phone heats up or the battery matters more than 120 Hz. |
| The GPU host's window asks for the panel rate | `Gpu.display`, `gpu/host/gpu-host.cpp` (`--refresh`), `display_out.hpp` | `ANativeWindow_setFrameRate` on the image reader's window keeps its buffer queue from being paced at 60 Hz on a 120 Hz panel. |
| A buffer's handle can be recovered | `kernel/display_link.h` (`need`), `app/jni/display.c`, `display_out.hpp` | Previously, when the app's 16 handle slots evicted a buffer, the host still thought the app had it and never sent the handle again: that buffer stopped being shown until a reconnect. Now the app asks for it and the next frame carries it. |
| Release fences off the transaction thread | `app/jni/display.c` | `on_complete` no longer blocks SurfaceFlinger's transaction thread for up to a second per frame waiting for the previous frame's release fence. At 120 Hz this removes a serialization point that showed up as stutter. |
| HyperOS background guidance | `SetupActivity.java`, strings | Autostart, no battery restrictions and locking the recents entry, which HyperOS needs before iOS's processes survive in the background. |
| The camera daemon stays off the GPU | `Gpu.java` (`--gpu-not cameracaptured`) | v0.4's camera provider starts `cameracaptured` at boot, before SpringBoard; with the GPU it compiles hundreds of video pipelines a second and the host stops taking touch (upstream #370). The developer boot script has always kept it off; the app now does too. |
| Refresh rate chosen at the current resolution | `FrameRate.modes` | Some phones offer 120 Hz only at a lower resolution; asking iOS for 120 while the panel is at native 60 makes every frame late. The cap is one of the display's own modes at its current size for the same reason. |
| `getaddrinfo` resolves through Android | `guest/dns/idroid-dns.c`, `tools/fwprep/launchd.go` | libc's resolver talks to mDNSResponder's `/var/run/mDNSResponder` socket, not to the XPC service `Network.framework` uses, and the guest gives mDNSResponder no DNS servers: app lookups failed with `EAI_NONAME` while `NSURLSession` worked (upstream #210). The DNS daemon now also serves that socket (as root, at boot) and answers A queries from Android's resolver; DNS-SD browse/register are refused. |

Nothing about the display path copies pixels: the GPU draws into Vulkan swapchain images, the
images' `AHardwareBuffer`s go to the app, and the app sets them on its layer
(`gpu/host/display_out.hpp`, `app/jni/display.c`). The changes above are about pacing and
lifetime, not about adding a copy.

## v0.4's camera daemon and the frozen Home Screen

v0.4 adds a camera provider, and the provider makes `cameracaptured` start at boot, before
SpringBoard, even when Camera is never opened. With access to the GPU it creates hundreds of
compute pipelines a second (`RGFX_CMD_COMPUTE_PIPELINE_CREATE`, submit type 526) and spends
more host time than real time (upstream issue #370: 4,655 pipeline creations, 1.49× real time
on one core). On SM8550 / Adreno 740 through Turnip the Home Screen then stops taking touch.

This branch always passes `--gpu-not cameracaptured`, exactly as `scripts/boot-gpu.sh` always
has, so the daemon finds no accelerator. That restores the pre-v0.4 behaviour (the camera
provider is still installed; its GPU work is not). Camera preview may be slower, fall back to
the processor, or not draw; a responsive Home Screen is the priority for this device profile.

## The SIM and calls

iOS here has no baseband: the firmware's preparation drops the `baseband` node
(`tools/fwprep/registry.go`) and disables `CommCenter` and the telephony daemons
(`tools/fwprep/launchd.go`), so the guest boots as a Wi-Fi-only device. That is by design, not a
setting. Calls, SMS and network registration need a modem iOS can talk to over Apple's baseband
channel — USIM APDUs, registration, a two-way call audio path — and iDroid emulates none of it;
Android does not expose its own modem or SIM to an app either. A "bridge" would have to be a
virtual baseband with the real SIM behind it, which is a project of its own, not a patch.

Data does work: the guest's sockets are Android's (`kernel/bsd_net.cpp`), so apps and Safari use
whatever connection the phone has, Wi-Fi or mobile data. That is why the network can work while
iOS still shows Wi-Fi off and no carrier (upstream #96, #235).

How to live with it: keep the SIM in Android's Phone app for calls and SMS, and use iDroid for
the rest. iOS cannot take over the SIM, and a UI stub that pretended otherwise would only
report "No SIM" in a nicer font.

## Build

The full build needs a Mac with Xcode for the guest components and the Metal bundle, plus the
Android SDK/NDK 29 and Rust for the GPU stack; see `docs/building.md` and `gpu/README.md`.
The short version:

```sh
scripts/gpu-sources.sh
scripts/build-gpu.sh driver lib host     # lib+host+bundle, and Turnip for the 740
scripts/build.sh
scripts/build-audio.sh
scripts/build-dns.sh
scripts/build-installer.sh
scripts/build-apk.sh
adb install -r build/apk/idroid.apk
```

The repository's `APK` workflow (`.github/workflows/apk.yml`) builds all of it on a macOS
runner, Turnip included, and keeps the APK as the run's artifact.

## Firmware, kept on the phone

The app does not bundle Apple's firmware. The guide either downloads about 11 GB from Apple
(resumable) or takes an IPSW you already have. To avoid downloading it again after an
uninstall or a signature change, keep a copy outside the app's data and choose it in the
guide ("Choose an IPSW"):

```
/sdcard/Download/OpenCode/iDroid/iPhone14,7_27.2.1_24B156_Restore.ipsw
```

The file is 11,435,790,353 bytes and its SHA-256 is
`ebff2c5b5f11cf3d77fae9e1e3d245548e46b741cfc39d121ba1f1e87f56f854` (the digest Apple's
CDN reports for the object); a `.sha256` file sits beside it. The guide reads the members it
needs from the file in place; with a local IPSW it asks for about 39 GB free instead of the
50 GB a download needs. The unpacked firmware lives in the app's `files/firmware/` and is kept
across app updates; only uninstalling the app removes it.

## Verify on the phone

After a boot, the host's log says which driver and rate it took:

```sh
adb shell run-as dev.idroid.panel cat files/gpu-host.log | head -20
# the GPU's host is up (Turnip)
# the display: the window asks the screen for 120 Hz
```

`files/gpu-host.log` also prints a line a second with frames sent, presents, releases and
drops while scrolling. `gpu/perf/drag.sh` measures the frame rate. With a cap chosen in
Settings (Display › Frame rate), the host's line and iOS both follow it: 60, 90 or 120 Hz is
what the window asks the panel for and what iOS is told.

If scrolling shows diamond-shaped black dots, the firmware's system driver and Turnip
disagree about `TP_UBWC_FLAG_HINT`; this fork keeps `TU_DEBUG=noubwc` (uncompressed), as
upstream does. Where the firmware is known to set the hint, `files/gpu-host.args` can turn
compression back on (`docs/gpu/adreno-740-turnip.md`):

```
-v
--env
TU_DEBUG=
--env
FD_DEV_FEATURES=enable_tp_ubwc_flag_hint=1
```

## Limits

- "Smooth" is bounded by the phone, the firmware and what iOS draws; there is no 100× switch.
  What this branch can do is make sure the GPU path is taken, the panel runs at its real rate,
  and frames are not lost or held behind a blocked callback. Measure it with `gpu/perf/` rather
  than trusting a claim.
- The system driver remains below the floor on this SoC. Turnip is required for GPU rendering;
  a package built without `build/gpu/driver` falls back to CPU rendering on purpose.
- HyperOS may still clear background processes after a reboot even with Autostart on; check
  `Setup.phantom` in the guide again after a restart.
- No Apple firmware is in this repository; the app downloads it from Apple or reads your
  local IPSW (see above).
