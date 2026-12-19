# X720 DVT1 临时 RAM 看门狗探针

本文说明 Capsule OS 在 Linux ACK 6.18.68 上为 X720 DVT1 准备的临时 RAM 看门狗探针。首次 expiry 实机测试未按期复位，guard 暂缓。

## 2026-12-19 单核与四核自动恢复实测

单核 RAM 探针使用 restart_first 变体及 ZL1_FINAL_SPIN。前 40 秒允许正常空闲，最后请求 2 秒看门狗超时并忙等至多 3 秒，再尝试常规重启。仅适用于无可写存储的临时测试。USB 时间不能区分具体复位路径。

| 镜像 | USB 断开（秒） | Android 接入（秒） |
| --- | --- | --- |
| spin 1 | 48.08 | 59.42 |
| spin 2 | 48.04 | 58.73 |
| spin 3 | 48.05 | 58.74 |
| smp | 48.30 | 59.25 |

四核实验沿用同一内核及设备树，启动参数改为 maxcpus=4，USB 报告 /sys/devices/system/cpu/online 为 0-3。实验打包、校验脚本和 init.c 在构建机 phase11/smp，镜像 SHA-256 为 89d8c21531900612b6f0f489ac78809cb95a75452e285155475da6431fdec807。未测试满载、调频或深睡。CONFIG_BLOCK 保持关闭。

原厂设备树的 UFS 控制器位于 0x624000，PHY 位于 0x627000，每方向一条通道。PM8994 上 VCC、VCCQ、VCCQ2 分别接 L20、L25、S4，PHY 模拟电源、PLL 和参考时钟供电分别接 L28、L12、L25。尚未启用或验证 UFS。

## 2026-12-19 UFS 容量识别

后续四核 UFS 探针在启动第 1 秒读到 geometry_descriptor/raw_device_capacity 为 62513152，折合 32006733824 字节。后续报告复用缓存。USB 在第 48.82 秒断开、第 59.64 秒恢复 Android 接口。镜像 SHA-256 为 e4afd6e875f540b694380b9c7601682ae30b0977f090202bc7bfc1855cfa6921，日志为 ufs-20261218-170014.log（UTC）。

构建机 phase11 下运行 python3 -B ufs/ufs_probe.py，从 inputs 与 smp 派生独立设备树、PID 1 和校验器，使用 ufs/config、smp/pack.py 及 ufs/out。开启 BLOCK、SCSI、SCSI_UFSHCD、SCSI_UFSHCD_PLATFORM、SCSI_UFS_QCOM、PHY_QCOM_QMP 和 PHY_QCOM_QMP_UFS。禁用 BLK_DEV_SD、CHR_DEV_SG、BLK_DEV_BSG、SCSI_UFS_BSG。仅验证控制器和容量描述符，未验证逻辑单元、分区和文件系统。设备初始化包含控制命令，不是硬件写保护。

## 2026-12-18 计数器诊断

初测报告 initial=ok，仍收到第 39 秒心跳，100 秒内未观察到 USB 断开。强制重启后读回 ZL1S-1C2D-348-348-300-066CD，包含 PID 1 的重启前标记。日志不完整，不能确定阻塞点。

在下文生成 inputs 后，用 `python3 -B tools/counter.py driver "$OUT/inputs/qcom-wdt.c" > "$OUT/counter-driver.c"` 生成替代驱动，用 `python3 -B tools/counter.py pid1 probe/init.c > "$OUT/counter-init.c"` 生成替代 PID 1。使用独立构建目录，替换下文驱动和 init 源文件，只编译并打包 expiry。

诊断版 SHA-256 为 `4ad063d0ab8830d1cf8def866338c4bd10aa6c4eb35611b3d52b5ae3a6d493a2`。串口按行采集 `ZL1REG 秒.毫秒 EN STS BARK BITE`，四项均为原始十六进制，missing 表示读取失败。比较第 4 秒前后及第 19 至 21 秒的 STS 变化。新增读取沿用驱动的寄存器映射，不写寄存器。QEMU 在内核日志读到 00000001 00000000 00077fc4 0007ffc0，最后一次续期在 4.20 秒。模拟寄存器不计时，实机计数和串口输出待验。

## 硬件与驱动边界

X720 DVT1 原厂设备树与 [LineageOS 下游设备树](https://github.com/LineageOS/android_kernel_leeco_msm8996/blob/lineage-18.1/arch/arm/boot/dts/qcom/msm8996.dtsi#L1725-L1733)的寄存器和中断定义一致。看门狗从 `0x09830000` 开始，范围为 `0x1000` 字节。预警（Bark）和复位（Bite）分别对应 GIC 共享外设中断 28 和 29。探针沿用[下游驱动](https://github.com/LineageOS/android_kernel_leeco_msm8996/blob/lineage-18.1/drivers/soc/qcom/watchdog_v2.c#L522-L525)的上升沿设置，只申请预警中断，复位交给硬件。

Linux 6.18 的[设备树绑定](https://github.com/torvalds/linux/blob/v6.18/Documentation/devicetree/bindings/watchdog/qcom-wdt.yaml)没有列出 MSM8996 专用匹配项。这里只用[驱动仍支持](https://github.com/torvalds/linux/blob/v6.18/drivers/watchdog/qcom-wdt.c)的通用 `qcom,kpss-wdt`，该写法在绑定中已标为弃用。按 `sleep_clk` 的 32764 Hz 计算，20 位计数器在 491460 个时钟周期后预警，在 524224 个周期后复位，分别约为 15 秒和 16 秒。

生成器先检查 ACK 6.18.68 的 `qcom-wdt.c` 校验值。驱动匹配 DVT1 后，核对寄存器范围、时钟和超时，再启动计数器并回读使能位。驱动设置 `WDOG_HW_RUNNING` 和 `nowayout`，内核配置保持 `WATCHDOG_HANDLE_BOOT_ENABLED=n`。这样系统若卡在驱动启动计数器之后、PID 1 接管之前，内核不会无限续期。更早的卡死仍然无法覆盖。

## 2026-12-18 离线验收

两份临时镜像各 1,843,200 字节，共用同一份内核和设备树。以下校验值对应本次构建，重新编译可能改变内核时间戳。

| 变体 | 镜像 SHA-256 | 模拟寄存器最后一次续期 |
| --- | --- | --- |
| `expiry` | `1dc4685cac72edf60c982dea3062e04edf26c669d531a41f50a2b8feba4e160b` | 4.16 秒 |
| `guard` | `49f8859afe1a1224bda546d062fe32069612ecd1ada0d9c849c75927112e718c` | 36.18 秒 |

QEMU 8.2.2 使用 `xlnx-versal-virt` 虚拟设备树和一页预留内存来观察驱动写入。计时起点为首次观察到复位寄存器写入。两个模式都读到使能值 1、预警值 491460 和复位值 524224。模拟内核日志包含 `ZL1WDT-ARMED` 和对应模式的 `initial=ok`。该内存页没有实际计数器，两个虚拟机最终都由常规重启退出。现场仍需验证硬件是否会复位、是否会回到原系统。

两种模式各通过 10 项 PID 1 测试。镜像测试通过 3 个正例，拒绝 15 个反例，包括变体混用、错误的时钟、寄存器、中断和内核代喂配置。

## 现场验证

首次现场测试先验证 expiry，结果正常后再决定是否测试 guard，出现异常立即停止。当前尚未验收，初测应在有人值守时进行，并保持普通镜像不变。测试流程不写入分区，若设备失控，长按电源键和音量下键进入 Fastboot。

日志中的 20、40、52 秒是从 PID 1 开始运行计起的目标窗口。`expiry` 模式只在 0 秒和 4 秒喂狗，目标窗口约为 20 秒复位。程序在 40 秒仍会尝试常规重启，不能把这次重启当作超时验证。

`guard` 模式由 PID 1 打开 `/dev/watchdog0`，查询应显示 `qcom_wdt` 和 16 秒超时。它从 0 秒起每 4 秒心跳一次直到 36 秒，目标是在 40 秒执行正常 reboot。若 PSCI 正常返回而未复位，`qcom_wdt_restart` 也可能在 40 秒附近主动触发约 128 毫秒快速复位。若系统挂死，则预期由仍在计数的硬件超时在约 52 秒复位。

主机必须观察到 USB 输出包含 `ZL1WDT-EXPIRY` 或 `ZL1WDT-GUARD`，并出现 `initial=ok`，同时确认设备断开与重新上线，再核对启动原因。`initial=ok` 只能证明首次接管与喂狗成功，不能单凭它判断实际复位。判定时间以手机侧为准，不使用主机枚举时间。

## 离线构建

以下命令从工程根目录执行。`KERNEL_SRC` 和 `OUT` 由环境传入绝对路径，`KERNEL_SRC` 指向独立的内核源码副本，`OUT` 必须是全新的目录，`board` 固定为 `msm8996pro-leeco-zl1-dvt1`。构建会覆盖该副本中的三个输入文件。

```sh
set -eu
: "${KERNEL_SRC:?}" "${OUT:?}"
board=msm8996pro-leeco-zl1-dvt1
mkdir -m 700 "$OUT"

python3 -B tools/trace.py --steps --main "$KERNEL_SRC/init/main.c" --board "dts/$board.dts" --config config/probe.config --out "$OUT/traced"
python3 -B tools/watchdog.py --driver "$KERNEL_SRC/drivers/watchdog/qcom-wdt.c" --board "$OUT/traced/$board.dts" --config "$OUT/traced/probe.config" --out "$OUT/inputs"

cp --remove-destination "$OUT/traced/main.c" "$KERNEL_SRC/init/main.c"
cp --remove-destination "$OUT/inputs/$board.dts" "$KERNEL_SRC/arch/arm64/boot/dts/qcom/$board.dts"
cp --remove-destination "$OUT/inputs/qcom-wdt.c" "$KERNEL_SRC/drivers/watchdog/qcom-wdt.c"

export ARCH=arm64 LLVM=1 CROSS_COMPILE=aarch64-linux-gnu-
make -C "$KERNEL_SRC" O="$OUT" KCONFIG_ALLCONFIG="$OUT/inputs/probe.config" allnoconfig
make -C "$KERNEL_SRC" O="$OUT" -j3 Image "qcom/$board.dtb"

aarch64-linux-gnu-gcc -std=c11 -Wall -Wextra -Werror -Os -fno-ident -static -s -DZL1_TRACE -DZL1_WATCHDOG -o "$OUT/init-guard" probe/init.c
aarch64-linux-gnu-gcc -std=c11 -Wall -Wextra -Werror -Os -fno-ident -static -s -DZL1_TRACE -DZL1_WATCHDOG -DZL1_WDT_EXPIRY -o "$OUT/init-expiry" probe/init.c

dtb="$OUT/arch/arm64/boot/dts/qcom/$board.dtb"
for mode in guard expiry
do
  python3 -B tools/pack.py --kernel "$OUT/arch/arm64/boot/Image" --dtb "$dtb" --init "$OUT/init-$mode" --out "$OUT/boot-$mode.img"
  python3 -B tools/verify.py --watchdog "$mode" "$OUT/boot-$mode.img" "$dtb" "$OUT/.config"
done
python3 -B tests/watchdog_images.py "$OUT"
gcc -std=c11 -Wall -Wextra -Werror -O2 -DZL1_TRACE -DZL1_WATCHDOG tests/watchdog_pid1.c -o "$OUT/test-guard"
gcc -std=c11 -Wall -Wextra -Werror -O2 -DZL1_TRACE -DZL1_WATCHDOG -DZL1_WDT_EXPIRY tests/watchdog_pid1.c -o "$OUT/test-expiry"
"$OUT/test-guard"
"$OUT/test-expiry"
```

若构建机提供 QEMU 8.2.2、`dtc` 和 `fdtput`，还可复测两份镜像中内核与 PID 1 的交接。脚本在临时目录内创建虚拟设备树，通过 QTest 观察模拟寄存器写入，不连接手机。两次测试均应由常规重启结束。

```sh
python3 -B tests/watchdog_qemu.py "$OUT" expiry
python3 -B tests/watchdog_qemu.py "$OUT" guard
```
