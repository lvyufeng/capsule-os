# ZL1 音频启动实验

仅用于 X720 DVT1 的 6.18.68 临时 RAM 探针。手机报告 WCD9335_2_0。原厂设备树与 mixer_paths_letv.xml 的 handset-mic 指向 AMIC1、MIC BIAS1 和 ADC1。通用 tasha 配置的 DMIC1 与本机配置不同。

## 两阶段探针

1. adsp.dts 在输入版设备树上启用 ADSP。只检查远程处理器与 APR 服务，预期此阶段没有录音设备。
2. codec.dts 再添加 SLIMbus、PM8994 S4 供电、PMIC GPIO15 时钟门控、TLMM GPIO64 复位、GPIO54 中断以及一条 SLIM Capture 路径。仅枚举，不自动开启麦克风。尚未验证音频 DMA 所需的 LPASS SMMU 配置，不能从声卡枚举推断可以采集。

使用独立的 audio/out，基于输入版配置合入 audio.config。APR 和 SLIM NGD 需要 NET 与 QRTR，本实验关闭 IP、网络设备、无线、蓝牙和 USB 网络功能。UFS 保持关闭。不要覆盖之前的无 NET 验证器。以用户空间首页版的编译参数增加 ZL1_ADSP，并使用独立目录保存 init。

## 固件与校验

代码仓库不含固件。构建机 phase11 中，audio/fw 仅放本机原厂包 NON-HLOS.bin 中的 adsp.mdt 和对应分片。adsp.sha256 固定了本次使用的十个文件。固件段可重定位，设备树在 0x8ea00000 预留 27 MiB。校验值只确认文件一致，不能证明固件能在真机启动。

从隔离的 phase11 目录运行 python3 -B audio/prepare.py。它依赖实验环境的 smp/pack.py 和 display/verify.py，自动生成专用打包和校验工具。不会改动基础探针工具。USB 仅上报状态计数，dspcode 为 0 表示无法读取状态，1 表示未运行，2 表示 running。apr 为 aprbus 设备数，card 与 capture 分别检查 controlC0 和 pcmC0D0c 的存在性。

probe/interaction/level.c 的自测仅使用合成的整数数组，计算平均绝对幅度。该函数没有接入真实麦克风，界面仍显示模拟波形。

## X720 DVT1 枚举复测（2026-12-19）

在 q6asmdai 下声明 dai@0 的 TX 方向，在 q6afedai 下声明 dai@3 的 SLIMBUS_0_TX。将 gpio-gate-clock 放在根节点以便平台驱动绑定。DAPM 由 MIC BIAS1 为 Handset Mic 供电，信号送到 AMIC1。

在上述 phase11 环境中将 probe/init.c 同步为 audio/init.c，使用首页编译选项并定义 ZL1_ADSP。可在构建机先独立测试遥测格式，再生成设备树和镜像。

```sh
gcc -std=c11 -Wall -Wextra -Werror -DZL1_ADSP -DZL1_ADSP_SELFTEST audio/init.c -o audio/selftest
audio/selftest
clang -E -nostdinc -undef -D__DTS__ -x assembler-with-cpp -I src/include -I src/arch/arm64/boot/dts/qcom audio/codec.dts -o audio/codec-board.dts
dtc -I dts -O dtb -o audio/codec.dtb audio/codec-board.dts
python3 -B audio/prepare.py
python3 -B audio/pack.py --kernel audio/out/arch/arm64/boot/Image --dtb audio/codec.dtb --init audio/init --out audio/codec.img
python3 -B audio/verify.py --watchdog guard audio/codec.img audio/codec.dtb audio/out/.config
```

临时启动镜像 SHA-256 为 `7fc72bd9d1a7f4a62ef3f6100e48480d0c4c7aa5ad3aff1962d742497103755c`。记录 codec-20261219-020114.log 中连续 39 组数据一致。

```text
ZL1LCD dspcode=2 apr=4 card=1 capture=1
ZL1LCD slim=2 bound=1 wcd=1 codec=0 sound=1 snd=4 aprbound=4
```

WCD9335 直接绑定到 SLIMbus，另一个设备为接口，故平台子设备计数 codec=0。kmsg 行按 probe/init.c 中的 tags 顺序累计关键词位图，最低位表示匹配组名。w=3 包含 v2.0，soc=0。sl=2097155 还匹配过 failed，具体来源待查。此次只验收枚举，未打开 PCM，未验证采集或回放。
