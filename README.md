# Capsule OS · ZL1

乐视 Le Pro3 X720 DVT1 的 Linux 6.18 启动实验。仅针对板号 `<8 0xa2>` 的骁龙 821 版本。镜像只包含 Linux、一个设备树和内存中的诊断程序，没有 Android 用户空间。

目标是让这台手机通过纯语音交互运行智能助手。当前工作集中在内核和硬件适配，尚未实现语音交互。

## 真机进展

| 模块 | 验证结果 |
| --- | --- |
| [启动与恢复](docs/watchdog.md) | Linux 6.18.68 四核在线，进入内存中的 `/init`，测试结束后自动返回锤子系统 |
| [显示](docs/display.md) | 沿用引导程序的显示配置，实机确认三个圆点轮流亮起，内核累计绘制 60 帧。独立 DRM 驱动待适配 |
| [按键与触控](probe/interaction/) | 真机收到电源键 2 次、音量加 5 次、音量减 4 次，记录到 16 次触点建立。坐标映射和[双环光标](docs/display.md)通过离线测试，实机跟手效果待验证 |
| [存储](docs/gpt.md) | 独立探针以只读方式校验 GPT 元数据，显示和输入实验关闭 UFS |

**仅限临时启动。请勿刷写分区。** 测试时需有人在现场，若自动重启失败，可能需要长按电源键恢复。

下方构建步骤对应早期基础探针。各阶段的实验文件分开保存，基础构建不会自动集成后续的显示、输入和存储改动。

各文件保留原有 SPDX 许可标识。仓库未为其余文件指定统一许可证。

## 首轮验证范围

首轮仅使用一个 CPU 和 768 MiB 内存。诊断内核关闭块设备、网络和模块加载，保留原机的显示与固件内存区域。USB 固定为外设模式，按实机配置使用 L12 和 L24 两路供电。S2 保持引导器已有的状态。调制解调器、UFS、音频、显示和充电均未启用。

`/init` 启动后独立计时 40 秒并请求重启。子进程尝试注册一个 USB CDC ACM 设备，产品名为 `Capsule ZL1 6.18 probe`，标识为 `ZL1PROBE618`。串口只发送内核版本、架构和运行时间，无命令入口。若内核在进入用户空间前挂起，自动重启无法保证。实机测试均为 2026-12-18 通过 `fastboot boot` 临时启动，未写入分区，后续测试也需临时启动并保留原有启动分区。虚拟机只验证内核与内存盘，不替代真机外设与启动链验收。第三版仅替换设备树作诊断对照，有意禁用 USB，判据与常规镜像不同。

## 基础探针构建

在独立的远端构建目录中使用 [Android Common Kernel 6.18.68](https://android.googlesource.com/kernel/common/+/32ad3c73f56946fe24e5d5c8a52c197b171d0692) 和 Clang 18。以下命令从此仓库根目录执行，假设 `KERNEL_SRC` 是该版本已解压的独立源码树，`OUT` 为绝对路径。用户空间使用含静态 libc 的 AArch64 GNU 交叉编译器。验证需要 Python 3 和 `fdtget`。

```sh
set -eu
: "${KERNEL_SRC:?}" "${OUT:?}"
board=msm8996pro-leeco-zl1-dvt1
mkdir -p "$OUT"
cp "dts/$board.dts" "$KERNEL_SRC/arch/arm64/boot/dts/qcom/"
export ARCH=arm64 LLVM=1 CROSS_COMPILE=aarch64-linux-gnu-
make -C "$KERNEL_SRC" O="$OUT" KCONFIG_ALLCONFIG="$PWD/config/probe.config" allnoconfig
make -C "$KERNEL_SRC" O="$OUT" -j4 Image "qcom/$board.dtb"
aarch64-linux-gnu-gcc -Os -static -s -std=c11 -Wall -Wextra -Werror probe/init.c -o "$OUT/init"
dtb="$OUT/arch/arm64/boot/dts/qcom/$board.dtb"
python3 -B tools/pack.py --kernel "$OUT/arch/arm64/boot/Image" --dtb "$dtb" \
    --init "$OUT/init" --out "$OUT/boot-probe.img"
python3 -B tools/verify.py "$OUT/boot-probe.img" "$dtb" "$OUT/.config"
python3 -B tools/test_offsets.py "$OUT/boot-probe.img"
```

诊断对照镜像复用上述内核、启动参数和内存盘，仅替换设备树。`tools/isolate.py` 仅接受尚不存在的输出文件，以下命令离线执行。

```sh
python3 -B tools/isolate.py "$dtb" "$OUT/core.dtb"
python3 -B tools/pack.py --kernel "$OUT/arch/arm64/boot/Image" --dtb "$OUT/core.dtb" \
    --init "$OUT/init" --out "$OUT/boot-isolated.img"
python3 -B tools/verify.py --isolated "$OUT/boot-isolated.img" "$OUT/core.dtb" "$OUT/.config"
```

## 结果判读

虚拟机只验证内核运行用户空间后能够请求重启。常规镜像在真机上只有观察到专用 USB 标识或串口输出，才能通过本轮启动验收。Fastboot 返回成功仅说明引导器受理了启动请求。诊断对照镜像有意禁用 USB，不适用上述验收，也不能用是否重新连接判断到达 `/init`。若无 USB 回报，需要另查内核早期日志。

## 首轮记录

2026-12-18，首版通过 `fastboot boot` 在 X720 DVT1 上尝试启动，未刷写分区。100 秒内未观察到预期的 USB 设备或串口回报。原厂 ARM64 Image 声明的加载偏移是 512 KiB，Android v0 头的内核地址为 `0x80008000`，LK 实际跳转地址尚未确认。

使用相同的 DTB、静态程序和压缩后的 initramfs，第二版开启 `CONFIG_RELOCATABLE`。以下数据来自 QEMU 8.2.2 的 virt 平台，不代表手机实测。测试工具仅调整临时副本中的 ARM64 Image 加载偏移，检查虚拟机实际加载地址，使用 `-no-reboot` 测量虚拟机退出时间。

| 加载偏移 | 首版 | 开启重定位 |
| --- | --- | --- |
| 按 2 MiB 对齐 | 49.28 秒 | 41.21 秒 |
| 32 KiB | 78 秒超时 | 41.50 秒 |
| 512 KiB | 78 秒超时 | 41.21 秒 |

第二版镜像 1,822,720 字节，SHA-256 为 `60c868483f92635bb3ebc7bf9d17634c0994eb5bc2c1eb2b6618a81529f74aaa`。2026-12-18 临时启动实测中，Fastboot 受理后 16.99 秒观察到原 Android 的 USB，确认旧内核 3.18.20、旧系统启动完成、`bootreason=hard_reset`，用户未按键。未出现 6.18 专用 USB 标识，该时间明显早于 `/init` 的 40 秒计时，`last_kmsg` 仍为旧系统内容。不据此判断原因。

第三版为诊断对照，仅用 `fdtput` 修改 DTB，将外设一级节点的 `status` 设为 `disabled`，保留根节点、`chosen`、CPU、内存、预留区、PSCI、soc 总线、GICv3 和架构定时器。全树比对 551 个节点中改变 71 个，仅 `status` 字段变化，内核、启动参数和 ramdisk 完全相同。第三版镜像 1,826,816 字节，SHA-256 为 `dd9fe32fa19dd767cd825075132ee58da0ce311abf924256d6f4a0bbe6e97859`。QEMU 对齐 0、32 KiB、512 KiB 分别耗时 42.10 秒、41.97 秒、42.44 秒，仅验证内核与内存盘。该对照版有意禁用 USB，真机判据是观察原系统计时回归，100 秒内未见重新连接，不能证明到达 `/init` 或确定卡点。

## 第四轮 RAM 日志

第三版最终确认长按电源键可恢复锤子 6.1.3。原厂 3.18.20 内核为 `CONFIG_LAST_KMSG_LETV=y`、`CONFIG_PSTORE=n`，不能用于读回本实验。固定 ZL1 恢复内核 3.18.140 内置 `PSTORE_CONSOLE`，本轮由它读回。

恢复内核的 ramoops 范围为 1 MiB，起始于 `0x91500000`。`0x60000` 向下取 2 的幂为 `0x40000`，pmsg 为 `0x20000`。驱动不解析 `ftrace-size`，console 从 `0x915a0000` 开始，长 256 KiB。6.18.68 侧改用标准 ramoops，MBA 原有 2 MiB 全部保持预留，仅其中 256 KiB 为 console，内核开启 `CONFIG_MISC_FILESYSTEMS`。

以下步骤仅离线构建，不写设备，沿用前文变量 `board`、`KERNEL_SRC` 和 `OUT`。`KERNEL_SRC` 用独立干净的指定版本源码树，`RECOVERY_IMG` 指向固定恢复镜像。命令在 `$OUT/trace-input` 生成 `main.c`、`$board.dts` 和 `probe.config`，随后替换源码树对应文件并用生成的配置构建。`tools/reader.py` 的 `--out` 必须指向尚不存在的新文件。

```sh
python3 -B tools/trace.py --main "$KERNEL_SRC/init/main.c" \
    --board "dts/$board.dts" --config config/probe.config --out "$OUT/trace-input"
cp "$OUT/trace-input/main.c" "$KERNEL_SRC/init/main.c"
cp "$OUT/trace-input/$board.dts" "$KERNEL_SRC/arch/arm64/boot/dts/qcom/$board.dts"
export ARCH=arm64 LLVM=1 CROSS_COMPILE=aarch64-linux-gnu-
make -C "$KERNEL_SRC" O="$OUT" KCONFIG_ALLCONFIG="$OUT/trace-input/probe.config" allnoconfig
make -C "$KERNEL_SRC" O="$OUT" -j4 Image "qcom/$board.dtb"
aarch64-linux-gnu-gcc -Os -static -s -std=c11 -Wall -Wextra -Werror \
    -DZL1_TRACE probe/init.c -o "$OUT/trace-init"
aarch64-linux-gnu-gcc -Os -static -s -std=c11 -Wall -Wextra -Werror \
    probe/control.c -o "$OUT/control"
aarch64-linux-gnu-gcc -Os -static -s -std=c11 -Wall -Wextra -Werror \
    probe/reader.c -o "$OUT/reader"
dtb="$OUT/arch/arm64/boot/dts/qcom/$board.dtb"
python3 -B tools/pack.py --kernel "$OUT/arch/arm64/boot/Image" --dtb "$dtb" \
    --init "$OUT/trace-init" --out "$OUT/boot-trace.img"
python3 -B tools/verify.py "$OUT/boot-trace.img" "$dtb" "$OUT/.config"
python3 -B tools/reader.py --recovery "$RECOVERY_IMG" --init "$OUT/reader" \
    --out "$OUT/reader.img"
python3 -B tools/reader.py --recovery "$RECOVERY_IMG" --control \
    --init "$OUT/control" --out "$OUT/calibration.img"
```

读回只认 USB 产品名 `ZL1RAM-XXXX`，`XXXX` 为四位十六进制掩码。不使用恢复环境的原程序或 ADB。

掩码 bit0 至 bit9 依次为 DT、IRQ、TIME、INITCALL、USR、REBOOT、panic、kernel access fault、synchronous external abort、USB，bit10 为 BEGIN，bit11 表示日志非空，bit12 表示挂载成功。只解析最后一个 BEGIN 开始的日志。

在本次启动测试后更新的读回器中，`-DZL1_STATS` 另外检查最后一次 BEGIN 内、首个 `ZL1V4-REBOOT` 之后的两条内核消息。bit13（`0x2000`）对应 [`reboot: Restarting system`](https://github.com/torvalds/linux/blob/v6.18/kernel/reboot.c#L300-L312)，bit14（`0x4000`）对应 [`Reboot failed -- System halted`](https://github.com/torvalds/linux/blob/v6.18/arch/arm64/kernel/process.c#L131-L151)。只返回位掩码和计数。两项均已用合成数据自测，尚未从本轮真机读回。日志缺失时不能断定对应代码未执行。

QEMU 中，6.18.68 探针运行 41 秒后重启，控制台可提取 7 个标记，离线解析得到 `1C3F`。校准合成标志为 `1E20`，空日志为 `1000`，非测试日志为 `1800`。校准镜像的 PID1 在 QEMU 中 7 秒重启，读回镜像的 PID1 用时 26 秒。

真机校准使用同一台 X720，临时启动 3.18.140 内核的校准程序，14.89 秒回到 Fastboot。读回端再次临时启动，4.66 秒识别到 `ZL1RAM-1E20`，39.30 秒回到原 Android USB，复核锤子 6.1.3 启动完成。该结果仅证明此次软件重启后 RAM 日志可恢复，不能外推到硬复位或 6.18 已启动。

早期标记要等 ramoops 注册并回放缓冲后才可见，未观测到某标记不能说明它没有执行。重启后内存是否保留取决于实际复位路径。

## 6.18.68 第四轮实测与编号版说明

2026-12-18，X720 真机通过 `fastboot boot` 临时启动第四轮普通跟踪镜像，镜像 SHA-256 为 `7929a3d470f69e1fa1fd07ed9c7f6a763d74532cd4a6055e4ffea45312a33b96`，音量下键使重启落入 Fastboot，主机在 11.44 秒再次发现 Fastboot。读回程序在 4.66 秒上报 `ZL1RAM-1C05`，39.16 秒恢复 Android USB，原 Smartisan 6.1.3 已验证启动完成。掩码含 bit10 BEGIN、bit0 DT、bit2 TIME，证明内核至少通过 `setup_arch` 与 `time_init`。IRQ 标记未读到，原因未明。由于 `init_IRQ` 在 `time_init` 之前执行，不能据此认定中断初始化失败。未见 INITCALL、USR 或 USB 标记，此次结果没有给出具体根因。

`tools/trace.py` 可选 `--steps`，需在独立新目录使用干净源码树。173 个 initcall 顺序保持不变，第 i 项进入和退出编号分别为 2i+1 与 2i+2，i 自 0 起。每条记录写两次，校验另一字段为 511 减编号。读回器同步重编，USB 产品名可带三位十进制后缀。QEMU 41 秒内存回读得到 `ZL1RAM-1C3F-346`，692 条编号记录全部核对成功。编号需按同一编译产物 `System.map` 中 `__initcall0_start` 起的 4 字节步幅与 `__initcall__` 条目定位，最后一条标记不能作为根因证明。

编号版随后上机测试。2026-12-18 真机测试只用 `fastboot boot`，不写系统分区，复位后原 Smartisan 6.1.3 完成启动。首个 `--steps` 测试在 17.44 秒回到 Android USB，随后再次临时启动读回 `ZL1RAM-1800`，无法定位。可选 `--steps --return-fastboot` 仅向核对过的四字节重启原因 IMEM 提交正常 Fastboot 意图，不写 PMIC，仍在 16.84 秒返回 Android，未达到自动进入 Fastboot 的目标，该选项后续关闭。

该次读回使用带 `-DZL1_STATS` 编译的 `probe/reader.c`，USB 产品名返回 `ZL1S-1C05-107-107-193-03164`。各字段依次为掩码 `1C05`、最后 BEGIN 内末个有效编号 `107`、残片编号 `107`、校验通过记录总数含重复 `193`、读到的字节数十六进制 `03164`。没有 BEGIN 时只有残片编号可作线索，不能认定属于同一次启动。`1000` 表示已挂载但没有读到内容，`1800` 表示有数据但没有 BEGIN。

`python3 -B tools/stages.py System.map 107` 对应 `of_platform_default_populate_init` 进入，未读到对应的返回编号 108，无法据此确认调用是否返回，缺失记录不等于发生故障。

节点版基于原 `--steps`，记录 74 个有序设备树路径。`tools/platform_trace.py --source` 指定干净的 `drivers/of/platform.c`，`--paths` 每行写一个完整的 DT 绝对路径，`--out` 指向新目录。针对同一构建的 `nodes.txt` 查表，编号 347..494 对应分配前和 `of_device_add` 返回后，4 次重复。节点编号按路径表分配，不能把编号大小当作执行顺序。真机一次读回为空，另一次读到 `ZL1S-1800-000-399-006-04751`，只可作为节点 399 `/soc@0/interconnect@562000` 的残片线索，不能据此确定根因。

可选 `--pinctrl` 读取原 `drivers/pinctrl/qcom/pinctrl-msm.c`，须与不带 `--steps` 和 `--return-fastboot` 的普通 `trace.py` 配合，生成 `gpio.txt`。其中 1..300 为 150 个 GPIO 原有方向读取前与读取后，301..304 为两层调用边界。生成的 `.c` 替换到独立内核源码副本相应位置，正常版本不改。

GPIO 版两次在 16.84 秒和 17.00 秒恢复旧系统 USB，读回均为 `ZL1S-1000-000-000-000-00000`，无法确认任何 GPIO 编号。

## GPIO 81 计时定位

本节计时取自同一 PVE USB 口的内核事件，从 Fastboot 断开到原 Android 重新枚举，与前文轮询计时不同。无延时五次为 16.732、16.732、16.660、16.729、16.917 秒，中位数 16.732 秒。

`tools/gpio_timing.py --source` 指向原 `drivers/gpio/gpiolib.c`，`--out` 生成新的 `gpiolib.c`，在 GPIO 标记版上做诊断。后续正式验证前须先恢复未经延时的源码。

| 组 | 延时设置 | 到 81 累计 | 到 82 累计 | 真机时间 | 较基线 |
| --- | --- | --- | --- | --- | --- |
| A | 0、1、81、82 和循环结束后依次等待 1600、1200、1200、1200、1200 ms | 4.0 秒 | 5.2 秒 | 21.102 秒 | +4.370 秒 |
| B | 81、82 和循环结束后依次等待 2400、2400、1200 ms | 2.4 秒 | 4.8 秒 | 19.222 秒 | +2.490 秒 |

B 生成时在 Python 内存中设置 `gpio_timing.TIMING_POINTS=((81,2400),(82,2400),(150,1200))` 后调用 `generate`，150 指循环完成。两组最终均硬复位，未见 6.18 用户空间，Smartisan 6.1.3 启动完成。

B 组随后读回 `ZL1S-1C07-163-163-694-064F0`。日志长 25,840 字节，694 条记录通过校验，含重复。按这版的 `gpio.txt`，163 在 `msm_gpio_get_direction()` 读取 GPIO 81 方向的 `msm_readl_ctl()` 前，164 在其后。最后读到 163，未见 164。结合两次计时，复位高度集中在 `gpiochip_add_data_with_key()` 处理 GPIO 81 期间、进入 82 之前。尚无异常栈或现场指令地址，无法确认复位的底层原因。这里的 163 只查 `gpio.txt`，不能按 initcall 表解释。

本轮实际节点顺序保存在 [config/platform.paths](config/platform.paths)，可直接传给 `--paths`。B 组镜像 SHA-256 为 `e75cd9b887bf26d80071c78e7ebd05ee30cc478df18ebe35106eadae385da436`。

### 预留 GPIO 81～84 后首次进入用户空间

[MSM8996 引脚表](https://github.com/torvalds/linux/blob/v6.18/drivers/pinctrl/qcom/pinctrl-msm8996.c#L1196-L1198)将 81～84 列为 BLSP SPI5 复用组。[同平台 OnePlus 设备树](https://github.com/torvalds/linux/blob/v6.18/arch/arm64/boot/dts/qcom/msm8996-oneplus-common.dtsi)也预留该组。这次对照沿用了首个 `--steps` 版的内核、命令行和内存盘，仅用 `fdtput` 在原 DTB 的 `&tlmm` 节点添加 `gpio-reserved-ranges = <81 4>;`。

实测镜像 SHA-256 为 `4747fcaebc3ecd4716908e371078327fe270abaacd59fb6c08c8a51b7fb6c3b6`。QEMU 使用虚拟设备树，40.69 秒重启并读回 692 条编号，不能验证 ZL1 引脚。

2026-12-18，X720 DVT1 经 `fastboot boot` 临时启动，未刷写分区。从启动命令返回计时，主机在 0.52 秒时识别到 `Capsule ZL1 6.18 probe`。USB CDC ACM 共收到 39 条匹配的回报，日志抽样保留了运行时间为 1、2、3、10、20、30 秒的记录。首条如下。

```text
ZL1-PROBE kernel=6.18.68 arch=aarch64 uptime=1
```

这次验证了内核、内存中的 `/init` 和 USB 串口。100 秒内未观察到设备返回 Fastboot 或 Android，随后标准 `GET_DESCRIPTOR` 请求在 1.5 秒后超时。主机仍保留原设备名，无法确认重启停在哪一步。

当前[板级源文件](dts/msm8996pro-leeco-zl1-dvt1.dts)已包含该预留属性，按构建步骤直接编译即可。重新编译的 `--steps` 设备树和实测版在按节点和属性排序后反编译结果一致，DTB 序列化顺序差异可使镜像哈希不同。普通、隔离、跟踪三版都通过了 `tools/verify.py`。每版分别测试预留缺失、缩短、错位、额外预留，12 组错误输入均被拒绝。
