# Capsule OS

**English** · [简体中文](README.zh-CN.md)

Capsule OS is an experimental Linux 6.18 project for the LeEco Le Pro3. The goal is a phone you can operate by voice. The public code covers hardware bring-up from bootloader handoff to native touch input. Userspace runs from an initramfs without the Android framework.

**Supported hardware** · Le Pro3 X720 DVT1 only (ZL1, Snapdragon 821, board ID `<8 0xa2>`)

[Build guide](docs/bringup.md#基础探针构建) · [Boot logs](docs/bringup.md#首轮记录) · [Audio debugging](audio/README.md) · [Report an issue](https://github.com/lvyufeng/capsule-os/issues)

## Interface preview

![Six screens from the Chinese diagnostic UI, including the welcome page, progress indicators and test details](docs/capsule-ui.png)

These screens were rendered offline from the development UI code. The public boot probe does not include this interface or the DSH runtime.

## Hardware status

| Component | Results on the X720 DVT1 |
| --- | --- |
| [Boot and recovery](docs/watchdog.md) | Linux 6.18.68 brought all four cores online, ran `/init` from RAM and rebooted into Smartisan OS after the test. |
| [Display](docs/display.md) | The kernel drew 60 frames using the bootloader’s display configuration. The three dots lit up in sequence on the phone. A standalone DRM driver is still pending. |
| [Buttons and touch](probe/interaction/) | The probe registered 2 power, 5 volume-up and 4 volume-down presses, plus 16 touch contacts. In a separate test, the [dual-ring cursor](docs/display.md) followed the finger and disappeared on release. |
| [Storage](docs/gpt.md) | A separate read-only probe validated GPT metadata. Display and input tests ran with UFS disabled. |
| [Audio capture](audio/README.md) | Microphone capture is under investigation. End-to-end voice interaction remains unverified. |

## Getting started

> **Temporary boot only. Do not flash any partition.** The kernel can hang before the automatic reboot starts. Stay near the device and be prepared to restart it manually.

1. Check the model and board ID. Other ZL1 revisions remain untested.
2. Follow the [build guide in Chinese](docs/bringup.md#基础探针构建) to prepare the pinned kernel source, Clang 18, the AArch64 GNU toolchain, Python 3 and device tree tools.
3. Build and verify the image, then [check the USB serial output](docs/bringup.md#结果判读). The basic probe tests the boot path. Build the display, input and storage experiments separately.

## Repository layout

| Directory | Contents |
| --- | --- |
| [dts](dts/) · [config](config/) | Board device tree, kernel configuration and platform paths |
| [probe](probe/) | PID 1, display, touch and diagnostics |
| [audio](audio/) | DSP, codec and microphone experiments |
| [tools](tools/) · [tests](tests/) | Image packaging, offline checks and tests |
| [docs](docs/) | Boot logs, hardware notes and [Taku OS portability assessment](docs/taku-port.md) |

## Contributing

Issues and pull requests are welcome. Include the device model, board ID, commit, build options, steps to reproduce and expected behavior. Distinguish offline checks from device tests. For changes to the boot path, include recovery instructions. Remove device identifiers, network credentials and keys before posting.

## Licensing

Individual files retain their SPDX license identifiers. No repository-wide license covers unmarked files. Contact the maintainer before reusing those files.
