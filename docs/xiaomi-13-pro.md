# Xiaomi 13 Pro (nuwa) profile

This branch targets the Xiaomi 13 Pro: `nuwa`, Snapdragon 8 Gen 2 (`SM8550`, `kalama`),
Adreno 740, a 1440 × 3200 LTPO panel at up to 120 Hz, 12 GB of RAM, HyperOS.

It is an unofficial fork of [tiann/iDroid](https://github.com/tiann/iDroid). It is not
affiliated with or endorsed by the iDroid authors, Apple or Xiaomi. The app name, icon and
signing key are the upstream ones, so a build from this branch installs beside the official
app only if you change them first (`TRADEMARKS.md`, `docs/building.md`). Build it for your
own phone; do not publish it under the iDroid name.

## Why the Adreno 740 needs Turnip

Qualcomm's Vulkan driver for the Adreno 740 is below the runtime's floor: no `shaderInt64`,
which metal2vulkan's translated shaders need for buffer addresses. Mesa's Turnip has it, and
upstream `main` carries the Turnip path (`docs/gpu/adreno-740-turnip.md`). If the package carries Turnip
(`scripts/build-gpu.sh driver`), iOS draws on the GPU; without it the guide refuses the GPU
and iOS draws on the CPU.

This branch now tries Turnip **first** on every Adreno 740 instead of first spending the
probe and boot on a system driver that is known to be refused
(`DeviceTuning.isAdreno740`, `Gpu.drivers`).

## What this branch changes

| Change | Where | Why it helps on this phone |
| --- | --- | --- |
| Turnip first on Adreno 740 | `app/src/.../DeviceTuning.java`, `Gpu.java` | Takes the GPU path without a failed driver probe first; the guide's GPU check answers in one host start, not two. |
| Fastest refresh rate from the first frame | `DeviceTuning.applyMaxRefresh`, `MainActivity.java` | The app's boot animation and the first frames run at 120 Hz instead of the window's default 60 Hz until iOS reports a rate. |
| The GPU host's window asks for the panel rate | `Gpu.display`, `gpu/host/gpu-host.cpp` (`--refresh`), `display_out.hpp` | `ANativeWindow_setFrameRate` on the image reader's window keeps its buffer queue from being paced at 60 Hz on a 120 Hz panel. |
| A buffer's handle can be recovered | `kernel/display_link.h` (`need`), `app/jni/display.c`, `display_out.hpp` | Previously, when the app's 16 handle slots evicted a buffer, the host still thought the app had it and never sent the handle again: that buffer stopped being shown until a reconnect. Now the app asks for it and the next frame carries it. |
| Release fences off the transaction thread | `app/jni/display.c` | `on_complete` no longer blocks SurfaceFlinger's transaction thread for up to a second per frame waiting for the previous frame's release fence. At 120 Hz this removes a serialization point that showed up as stutter. |
| HyperOS background guidance | `SetupActivity.java`, strings | Autostart, no battery restrictions and locking the recents entry, which HyperOS needs before iOS's processes survive in the background. |
| Refresh rate chosen at the current resolution | `DeviceTuning.maxRefreshHz` | Some phones offer 120 Hz only at a lower resolution; asking iOS for 120 while the panel is at native 60 makes every frame late. |

Nothing about the display path copies pixels: the GPU draws into Vulkan swapchain images, the
images' `AHardwareBuffer`s go to the app, and the app sets them on its layer
(`gpu/host/display_out.hpp`, `app/jni/display.c`). The changes above are about pacing and
lifetime, not about adding a copy.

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

## Verify on the phone

After a boot, the host's log says which driver and rate it took:

```sh
adb shell run-as dev.idroid.panel cat files/gpu-host.log | head -20
# the GPU's host is up (Turnip)
# the display: the window asks the screen for 120 Hz
```

`files/gpu-host.log` also prints a line a second with frames sent, presents, releases and
drops while scrolling. `gpu/perf/drag.sh` measures the frame rate.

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
- No Apple firmware is in this repository; the app downloads it from Apple as upstream does.
