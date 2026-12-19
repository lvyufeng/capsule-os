# Taku OS 移植评估

评估对象为 Taku-OS/taku-os 主干的 [methods.json](https://github.com/Taku-OS/taku-os/blob/main/core/methods.json)、[protocol.mjs](https://github.com/Taku-OS/taku-os/blob/main/core/protocol.mjs)、[audio-method-names.mjs](https://github.com/Taku-OS/taku-os/blob/main/core/audio-method-names.mjs)、[audio-methods.mjs](https://github.com/Taku-OS/taku-os/blob/main/core/audio-methods.mjs)、[TaskExecution.java](https://github.com/Taku-OS/taku-os/blob/main/system/assistant/broker/org/agentos/lab/TaskExecution.java)、[CodexAppServer.java](https://github.com/Taku-OS/taku-os/blob/main/system/assistant/broker/org/agentos/lab/CodexAppServer.java)、[MemoryStore.java](https://github.com/Taku-OS/taku-os/blob/main/system/memory/src/org/agentos/memory/MemoryStore.java) 与 [NOTICE](https://github.com/Taku-OS/taku-os/blob/main/NOTICE)，并参考展示 fork [HotBlackTeaLatte/taku-os 音频目录](https://github.com/HotBlackTeaLatte/taku-os/tree/main/system/audio-engine/src/org/agentos/audio)。本次已完成评估，尚未开始运行移植。

## 已核实
- methods.json 有 13 项方法，其中 6 项为音频，架构文档写 12，需以数据文件为准并记录差异。
- 三个 mjs 仅相互依赖，可移植到主机 JS 环境。validateRequest 不检查方法白名单，不能独自充当安全边界。append 接收 sessionId/index/text，不是 PCM。
- TaskExecution 读取 ready/done/cancel。CodexAppServer 使用 ProcessBuilder 和 turn/interrupt。MemoryStore 继承 Android SQLiteOpenHelper。
- 展示分支中，LiveAudioIo 依赖 Android AudioRecord，LiveStandbyPolicy.kt 含 PcmRingBuffer 和 org.json，MossWireProtocol.kt 有 MossBackpressure，StandbyVadEngine 使用 Sherpa ONNX Silero，配置为 16kHz、32ms，StandbyKeywordSpotter 独立。

## 移植边界
- **原样** 保留 methods.json 数据与协议定义，但另设方法白名单。
- **移植逻辑** 三个 mjs 的依赖闭包与取消状态语义，不把 append 当音频通道。
- **重写** Android 音频采集与 AudioRecord 适配、MemoryStore 的 SQLiteOpenHelper 存储层，以及依赖进程会话的 CodexAppServer 集成。PcmRingBuffer、背压和 VAD 只移植逻辑，关键词检测器保持独立，Sherpa ONNX 运行层按目标平台重做。暂不引入新依赖。

## ZL1 建议
计划尚未实现。Linux 原生采用 48kHz 单声道、960 帧输入，低通降采样后缓存到 512 帧。松手即停并清零，不做常听，不保存或上传音频。用独立合成文字任务触发取消，验证 turn/interrupt 生效。

## 2026-12-19 独立复核

在 V8 内存中合并上述三个模块，仅去除 import 和 export 语法，保留校验函数。以下结果只覆盖参数校验，未运行 Android 服务、模型或真实会话。引用的 main 分支会变化。

| 合成请求 | 结果 |
| --- | --- |
| open，DICTATION，zh-CN | 接受 |
| append，audio-1，序号 0，非空文字 | 接受 |
| append，改用 pcm 数组 | INVALID_PARAMS |
| close，audio-1 | 接受 |
| append，序号 -1 | INVALID_PARAMS |
| unknown.test，空参数 | 通用校验接受，执行端仍须拒绝未注册方法 |

主机测试工具可以直接加载这三个 ES 模块。手机的原生探针没有 JS 运行时，不为校验器加装 Node。先把六组用例作为跨语言一致性测试。方法清单中的 Android 权限和 implemented 标记不能作为 ZL1 已支持的声明。

### 实施顺序

1. 先保留 48 kHz 原始电平测试。全零输入必须显示无信号，不能让演示动画伪装成收音。仅在本机按住期间做电平计算。
2. 信号恢复后，在 capture.c 中读取成功后、清零前接入有状态的抗混叠滤波器。每 20 ms 取得 960 帧，降至 320 帧。8 个完整周期恰好对应 5 个 512 帧窗口。跨周期保留余量，释放、异常和超时均清空滤波状态、余量与检测状态。展示分支 PcmRingBuffer.clear 只重置起点与长度，不能用于保证内存擦除。
3. 用合成文字模拟“开始任务、取消、迟到的结果”。参考 [运行时契约](https://github.com/Taku-OS/taku-os/blob/main/adapters/runtime-contract.md)，只保留一个任务状态来源，取消后拒绝旧任务回调。任务取消与松手停止采集分别处理。未配置后端时仅做本地模拟。
4. 最后再接记忆与工具。优先显式保存的文字，默认不采集屏幕。工具权限由 Linux 服务端逐项校验。独立展示分支的常听、唤醒前音频缓存和网络发送不进入当前探针。

## 许可
原作采用 Apache 2.0，NOTICE 中的第三方组件需另行核对。
