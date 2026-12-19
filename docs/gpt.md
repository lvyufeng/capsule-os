# ZL1 只读 GPT 探针

2026-12-19 实机使用四核 6.18.68 RAM 探针。镜像 SHA-256 为 `679a1a02e19d23e45beddca1d1d606d3a3c993741e9e46f65e79e7d4b6dd51ae`，PVE 日志为 `pad-20261218-172330.log`。

首次检查要求备份数组紧贴末尾头，返回 -6。第二版允许在末尾 16 KiB 的保留区内留空，但数组不得与可用区或 GPT 头重叠。主备头和数组 CRC、互指、已用区间和两份数组内容通过检查。报告为 `ZL1GPT ro=1 block=4096 bytes=26453475328 result=10`。此结果仅覆盖首个满足 16 至 32 GiB 条件的逻辑单元。后续心跳使用缓存。未检查其他逻辑单元、保护 MBR 或文件系统。

## 构建边界

仅在独立的 phase11 源码副本中运行 tools/gpt_readonly.py。先保存原始 sd.c 和 ufshcd.c。基于 UFS 四核配置仅启用 BLK_DEV_SD，保持 SG、BSG 和模块关闭。生成器强制只读、禁止自动分区扫描、在 UFS SCSI 队列入口限制命令。它不适用于普通系统，也不阻止初始化时的 UFS 控制命令。

将 probe/geometry_gpt.c 放到 gpt 目录，包含在 ufs/init.c 的 probe 函数前，在每轮 wdt_report 判断前调用 report_gpt()。仅以 O_RDONLY 和 O_DIRECT 打开设备，经 BLKROGET 确认可读保护，再读取 GPT 元数据。实际构建输入在远端 phase11/gpt，最终镜像为 boot-pad.img。

## 合成测试

在远端构建目录执行以下命令。测试只使用内存文件，覆盖 512 与 4096 字节块的 18 个样例。

```sh
mkdir -p gpt
gcc -O2 -Wall -Werror -fPIC -shared -Iprobe tests/gpt_fixture.c -o gpt/test.so
python3 -B tests/gpt_cases.py
```
