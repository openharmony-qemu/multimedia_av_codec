# Buffer、Surface 与生命周期

## 解决的问题

在音视频高吞吐、异步、多线程和跨进程处理过程中，明确 AVBuffer、SurfaceBuffer、输入输出队列及 Codec 实例的所有权和释放顺序，避免数据竞争、重复释放和悬挂引用。

## 核心概念

- **AVBuffer**：承载压缩样本、原始音视频数据、PTS、大小和 flag。
- **Surface/SurfaceBuffer**：视频图形输入输出缓冲区。
- **Input/Output callback**：通知输入 Buffer 可用、输出 Buffer 可用、格式变化和错误。
- **EOS**：流结束状态，需要与队列清理和后端状态协同。

## 原理与流程

```text
Create
 -> Configure/Prepare
 -> Start
 -> input available -> fill/queue
 -> output available -> consume/release/render
 -> EOS or Flush/Stop
 -> stop tasks/callbacks
 -> clear queue and release backend/surface/buffer
```

## 使用方式

- 根据具体 API 选择 Buffer 模式或 Surface 模式，不混淆两者所有权。
- 在异步回调中确认实例、Buffer index、大小和 flag 有效。
- Stop/Flush/Reset/Release 先阻止新任务和回调，再清队列和释放后端资源。
- 需要跨线程保存对象时使用仓库既有智能指针和同步工具。

## 约束与限制

- 不得在释放、Reset 或服务死亡后访问旧 Buffer、Surface 或 callback。
- 不得在持锁状态下执行可能阻塞的后端/插件调用或用户回调。
- Flush、Reset 和 Release 的语义不同，不能用一个操作替代另一个。

## 代码关联

- Codec 服务：`services/services/codec/server/video/codec_server.*`
- API 契约：`interfaces/inner_api/native/avcodec_*_encoder.h`、`*_decoder.h`
- Demux SampleQueue：`services/media_engine/modules/demuxer/sample_queue.*`
- 通用任务：`services/utils/include/task_thread.h`、`block_queue.h`
