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
