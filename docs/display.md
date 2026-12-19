# ZL1 DVT1 连续启动画面

2026-12-19 的 S6D6FA1 视频模式测试使用引导程序已配置的扫描输出。未接管 DSI、背光、调频或 DRM。仅用于 RAM 临时启动。

原厂系统的 fb0 步幅为 4352 字节，不能直接用作引导程序参数。第一轮临时启动记录了 1080 × 1920、SSPP 偏移 0x5000、源地址 0x83400000、步幅 3240、格式 0x2243f、操作模式 0x80000000。设备树为 DFPS 保留了起始页，因此第二轮只映射 0x83401000 起的区域，从第三行起写入。显示寄存器只读。

在远端 phase11 的隔离构建目录中，src/init/main.c 末尾包含 splash_kernel.h，同目录放置 splash.c。display/init.c 通过 /sys/kernel/capsule_display 读取状态。使用四核探针的设备树，UFS 控制器关闭。测试后应从 display/main.orig 恢复独立构建树再制作其他探针。

第二轮镜像 SHA-256 为 `3e4539e27b30f8e0eeae57a462703d59d2e8c8a6c8f52d124a8ec42e9fdbffb0`，PVE 日志为 `display-20261218-173621.log`。内核报告 drawn，USB 在 48.45 秒断开，59.52 秒恢复 Android 接口。drawn 仅表示写入流程完成。
