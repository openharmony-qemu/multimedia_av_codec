# Buffer、Surface 与生命周期

## 公共问题

AVBuffer、SurfaceBuffer、输入输出队列和 Codec 实例同时涉及异步回调、跨线程处理和后端资源。必须明确所有权、状态和释放顺序，避免数据竞争、重复释放和悬挂引用。

## 公共契约

AVBuffer、SurfaceBuffer、输入输出回调、EOS、Flush、Stop、Reset、Release 的语义必须在 API、IPC、CodecServer、后端和媒体管线之间保持一致。

## Part/Block 范围

- Part 1：公共视频 Codec、IPC、实例状态和资源清理。
- Part 2：音频 Codec Buffer 和音频格式。
- Part 3：FCodec/H.264/ROI 及倍速相关 Buffer 语义。
- Part 4：软件 H.265 Decoder Buffer。
- Part 5：HCodec HDI、DMA、Surface、Fence 和硬件 Buffer。
- Pending Block：媒体引擎 Source/Demuxer/Muxer/管线队列。

## 基本流程

```text
Create -> Configure -> Prepare -> Start
      -> input available -> fill/queue
      -> output available -> consume/release/render
      -> EOS or Flush/Stop
      -> stop tasks/callbacks
      -> clear queue and release backend/surface/buffer
```

## 约束

- Buffer 模式和 Surface 模式不能混淆所有权与释放方式。
- Stop/Flush/Reset/Release 必须先阻止新任务和回调，再清队列并释放后端资源。
- 不得在释放、Reset 或服务死亡后访问旧 Buffer、Surface 或 callback。
- 不得在持锁状态下执行可能阻塞的后端/插件调用或用户回调。
