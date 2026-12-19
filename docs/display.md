# ZL1 DVT1 连续启动画面

2026-12-19 的 S6D6FA1 视频模式测试使用引导程序已配置的扫描输出。未接管 DSI、背光、调频或 DRM。仅用于 RAM 临时启动。

原厂系统的 fb0 步幅为 4352 字节，不能直接用作引导程序参数。第一轮临时启动记录了 1080 × 1920、SSPP 偏移 0x5000、源地址 0x83400000、步幅 3240、格式 0x2243f、操作模式 0x80000000。设备树为 DFPS 保留了起始页，因此第二轮只映射 0x83401000 起的区域，从第三行起写入。显示寄存器只读。

在远端 phase11 的隔离构建目录中，src/init/main.c 末尾包含 splash_kernel.h，同目录放置 splash.c。display/init.c 通过 /sys/kernel/capsule_display 读取状态。使用四核探针的设备树，UFS 控制器关闭。测试后应从 display/main.orig 恢复独立构建树再制作其他探针。

第二轮镜像 SHA-256 为 `3e4539e27b30f8e0eeae57a462703d59d2e8c8a6c8f52d124a8ec42e9fdbffb0`，PVE 日志为 `display-20261218-173621.log`。内核报告 drawn，USB 在 48.45 秒断开，59.52 秒恢复 Android 接口。drawn 仅表示写入流程完成。

## 触摸坐标与双环光标

在输入探针中使用 `probe/interaction/` 下的两个头文件和 `axis.c`，与 `probe/splash.c`、`probe/pulse.c` 放在内核的同一构建目录。启动时仍使用原有的显示管线校验。每次 SYN_REPORT 取首个活动触点，按驱动报告的轴范围映射到 1080 × 1920。当前假定两个轴同向且无需交换。抬手后恢复背景。USB 报告 samples 和 draws 的累计次数，不发送坐标。

在构建机从仓库根目录运行以下测试。OUT 为已存在的独立构建目录。测试检查映射、边界、保留的前两行及光标擦除，不验证屏幕实际方向和触控延迟。

```sh
set -eu
: "${OUT:?}"
cc -O2 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all probe/interaction/axis.c -o "$OUT/axis"
"$OUT/axis"
sed -n '/^static void cap_rect(/,/^}/p' probe/interaction/splash_kernel.h >"$OUT/cap_rect.inc"
cc -O2 -I"$OUT" -fsanitize=address,undefined -fno-sanitize-recover=all tests/cursor.c -o "$OUT/cursor"
"$OUT/cursor"
```

2026-12-19，X720 DVT1 临时启动 Linux 6.18.68。现场确认双环光标跟随手指移动，抬手后消失。USB 最后一次回报累计建立 11 次触点、收到 664 次有效采样、绘制 311 次光标。计数无法直接换算为触控延迟或屏幕刷新率。测试结束后手机自动返回锤子系统，已确认启动完成。

本轮镜像 SHA-256 为 `d2ca611abf7ea39ca67a5fdc3b3010f883e1137c4292807a2899ce62a81e787e`。

## 用户空间绘制实验

在已启用输入、四核和看门狗的隔离构建树中，用 `probe/interaction/bridge.h` 替换 `src/init/splash_kernel.h`，保留同目录的 `cap_input.h` 和 `axis.c`。重新编译内核。此实验与前述内核光标版本分开构建。使用输入版设备树，保持 UFS 关闭。以如下方式构建静态 PID 1。

```sh
aarch64-linux-gnu-gcc -Os -static -s -std=c11 -Wall -Wextra -Werror \
  -DZL1_TRACE -DZL1_WATCHDOG -DZL1_FINAL_SPIN -DZL1_UI \
  probe/init.c probe/interaction/ui.c -o "$OUT/init"
```

PID 1 保持原有的自动恢复计时。UI 与 USB 分属两个子进程。UI 从仅限 root 访问的 `/dev/capui` 读取当前触点和圆点选择，写入灰度矩形。内核每次检查管线参数、长度和边界，将灰度复制到 RGB888 三个通道。首帧分成 128 块，随后仅提交发生变化的区域。USB 中 reads 和 writes 分别计数成功的状态读取与矩形提交。它们无法直接表示帧率。

从仓库根目录运行下列离线测试。测试直接抽取内核的矩形写入函数，在模拟内存上检查无效请求、管线状态变化与光标擦除。测试不覆盖真实 MMIO、调度或用户态指针错误。

```sh
set -eu
: "${OUT:?}"
sed -n '/^static struct {$/,/^static u8 ui_line/p; /^static ssize_t ui_write(/,/^}/p' \
  probe/interaction/bridge.h >"$OUT/writer.inc"
cc -I"$OUT" -O2 -fsanitize=address,undefined -fno-sanitize-recover=all tests/ui.c -o "$OUT/check-ui"
"$OUT/check-ui"
```

## 首页原型

在用户空间版的编译参数中加入 `-DCAP_HOME_UI`，沿用输入探针的内核、设备树和看门狗。省略该参数可回到双环测试画面。离线测试沿用上面的 writer.inc，分别在有、无该宏时编译 tests/ui.c。单独编译运行 probe/interaction/status.c 可测试时间转换和电量解析。

首页显示 Capsule OS 标志、数字时间、电池图标、波形胶囊和音量指示点。系统时间在 2025 至 2099 年范围内时按 UTC+8 显示小时和分钟。否则显示 UPTIME 和本小时内的运行分秒。只读电源节点没有有效 Battery 容量时，图标内显示横杠。本轮内核没有启用 RTC 和电量计驱动，预期使用这两项后备显示。

在胶囊内按下会启动预设波形。松手或滑出胶囊即停止，直接从外部滑入不会启动。波形只用于视觉反馈，全程不访问音频设备。音量加减控制下方指示点，不调整实际音量。
