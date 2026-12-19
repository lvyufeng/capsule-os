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

## 按住采集实验

只在独立探针源码树运行 `python3 -B audio/guard.py`。它修改 Q6ASM 和 APQ8096 驱动，在打开采集时检查严格 DMA 域、SID 1 和缓冲区每页映射，并使 ZL1 的 SLIM Capture 后端使用单声道。合入 mic.config 后重建 Image，使用 mic.dts 代替 codec.dts，仅启用 LPASS SMMU。不要把修改过的内核用于其他系统。

在首页探针编译参数上增加 `-DCAP_LIVE_MIC`，同时链接 capture.c 和 route.c。使用 48 kHz 单声道 S16_LE，960 帧一个周期，共四个周期。按住采集，松开关闭，约 12 秒超时，断流约 1 秒报错。USB 只报告阶段和整次采集的周期数、电平范围，不传样本。mic=1 表示启动，2 表示停止，3 表示路由失败（periods 此时为控件序号），4 至 10 分别对应打开、硬件参数、软件参数、准备、启动、读取、断流。

首轮双声道版 mic-20261219-022519.log 记录了五组启停，电平均为零。界面显示 MIC LIVE 只能证明流已启动。验收时需实测安静、说话及松手三个阶段。

### TX HOLD 诊断候选

仅在完成 guard.py 的隔离源码树中，依次运行 `python3 -B audio/trace.py` 和 `python3 -B audio/hold.py` 后重建内核。Linux 6.18 的 ADC 上电回调设置了 TX HOLD。参考 [LeEco 的 LineageOS 驱动](https://github.com/LineageOS/android_kernel_leeco_msm8996/blob/lineage-18.1/sound/soc/codecs/wcd9335.c#L5580-L5584) 的延迟释放时序，候选在 DEC6 上电 300 ms 后核对 AMIC1 输入和 ADC 使能位，释放保持位并回读。断电前或卸载组件时取消工作。

USB 的 path 1、2、3 分别记录 SLIMbus 准备、使能和端口连接的结果，4、5、6 表示进入偏置、ADC 和抽取器上电回调，7 表示延迟释放结果。errno 为错误码的绝对值。回调执行不能证明模拟输入已有信号。

在构建机上以 `gcc -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all tests/mic.c -o test-mic && ./test-mic` 联测合成样本、缺样、断流、恢复和波形像素。此测试不访问真实音频设备。

| 临时镜像 | SHA-256 |
| --- | --- |
| 单声道对照 | `657aa0bcd1415e553420d6f0b8b78f2fae26ef8ed6a52ae0362879c3548e3fe0` |
| 单声道、TX HOLD 释放及缺样处理 | `c04b34a4a974b2afbf856547907d6fa0bb9da207910b5c2fbe92db0a7612ba10` |

2026-12-19 真机记录 `mic-20261219-025507.log` 对应第二个镜像。两次按住均收到 path 1 至 7 且 errno 全为 0，均收到 mic=1 和 mic=2。采集分别持续 255、292 个周期，low 和 high 均为 0。用户看到 MIC LIVE，波形无明显变化。约 60 秒后 USB 重新枚举，Smartisan 6.1.3 启动完成。此次验收未通过，仍需核对 Q6ASM READ_DONE 的状态与有效字节数。

### DSP 回读诊断

在上述独立源码树继续运行 `python3 -B audio/readback.py` 后重新构建内核与 init。依据 [MSM8996 APR 头文件](https://github.com/LineageOS/android_kernel_leeco_msm8996/blob/lineage-18.1/include/sound/apr_audio-v2.h#L4301-L4339) 解析 READ_DONE_V2 的前 24 字节。停止时以 asmcount 统计回包，err、zero、short、off、bad 分别统计错误状态、空数据、非零长度与周期不符、非零偏移及无效包或范围。status 是最后一次非零状态。dma 是驱动在通知 ALSA 之前检查的周期数，signal 是其中包含非零字节的周期数。只有回包正常且长度、偏移正确时，才能将 signal 用作有效数据的线索。该计数无法单独证明样本来自说话声。

2026-12-19 的 DSP 诊断镜像为 `c1d6e7f57322db43cbb4707d2a0a2f7db23f0c232b51f5c86a0a8fa772e7f26c`。首次测试在上报停止统计前重启。复测 mic-20261219-031859.log 两次均正常启停，应用读取 278 和 107 个周期，电平均为零。DSP 分别回报 285 和 114 次，每次采集有 4 个空包及 1 个短包，未见偏移或状态错误。驱动检查的 399 个周期全部为零。手机已恢复锤子系统。

### DMA 覆盖验证

在已运行 readback.py 的隔离源码树上执行 `python3 -B audio/marker.py`，重新构建 Image 和临时启动镜像。候选 SHA-256 为 `29d0de880bb9fc8cce0f9ad72a96241c9d419e99c2db0505dc0db5e0cf4e093c`。仅在四个 1920 字节采集缓冲区首次入队前填入 8 字节标记。每个槽首次回调时先核对并清除这 8 字节，再统计非零数据。停止时须看到两行 dma。第一行 dma 应为 4，signal 表示完整保留标记的槽数。第二行为常规周期统计。标记消失只能证明内存发生变化，无法确定写入者。缺行或不足四槽时不下结论。

2026-12-19 真机 mic-20261219-033407.log 三次均有 mic=1、mic=2 和 path 1 至 7 成功记录。应用读取 178、120、337 个周期，low 和 high 全为 0。每次首轮 dma=4 signal=0，说明所有槽的标记均发生变化。常规检查分别为 185、127、344 个周期，signal 全为 0。每次 DSP 报告 4 个空包、1 个短包，无状态错误。首轮每槽前 8 字节因清标记未纳入有效检查。此次无法确定写入者。59.8 秒后 USB 回到锤子系统，已确认启动完成。WCD9335 的 POST_PMU 回调已有清除 TX 静音位的操作，仍需在采集期间核对 TX6 路径寄存器实际状态。

### WCD9335 采集状态回读

在上述标记版源码树中运行 `python3 -B audio/snapshot.py` 并重建 Image。候选 SHA-256 为 `88137196e633e89c8b2460ddb5d11e58f376e359e4a80c28b15a03b9251b8c79`。延迟释放后使用 regmap_read_bypassed 绕过寄存器缓存。仅 path=0 的 errno 按位图解析。位 0 至 5 依次表示 MICB1 使能、AMIC1 上电、TX HOLD 释放、ADC6 输入选择、TX6 时钟与静音、SLIM TX6 路由与预期不符。位 6 至 11 按相同顺序表示读取失败。缺少该行不能视为通过。即使位图为零，也不能证明实际偏置电压正常。

2026-12-19 首次启动无触摸，未进入采集。复测 mic-20261219-045042.log 中 path 1 至 7 及 path 0 均为 0，mic=1 后收到 mic=2，应用 257 周期电平均为 0。DSP 返回 264 次，其中 4 个空包、1 个短包，状态错误为 0。首轮四槽标记全部变化，264 个周期均未检测到非零数据。59.60 秒后 USB 恢复，已确认 Smartisan 启动完成。

静态追踪 apq8096.c 的 tx_ch[6] 为 134，wcd9335.c 将 TX6 对应的 ch_num 同时用于 SLIM 流和 get_channel_map，q6afe-dai.c 将该值传至 q6afe.c 的 shared_ch_mapping。下一次需在实际提交 AFE 配置时检查单声道、134、48000 Hz、16 位，以及编解码器端的端口掩码 0x40。上述数值是预期值，尚未获得运行时证据。
