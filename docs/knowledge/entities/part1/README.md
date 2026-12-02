# Part 1 实体知识

## 覆盖范围

Part 1 包含视频编解码公共框架、视频 Codec 内部前处理/后处理、SA/IPC 与实例管理、DFX 与资源治理，以及 `av_codec` 部件级构建和测试治理。

## 覆盖实体

- [视频编解码公共框架](video-framework.md)
- [SA/IPC 与实例管理](service-ipc-instance.md)
- [DFX 与资源治理](dfx-resource.md)
- [部件级构建与测试治理](build-test.md)

## 范围边界

- 音频 Codec：Part 2。
- FCodec、H.264/ROI、CodecList、倍速特性：Part 3。
- 软件 H.265：Part 4。
- HCodec：Part 5。
- 媒体引擎管线中的通用后处理/增强、Source、Demuxer、Muxer：Pending Block。

## 公共接口

Part 1 向 Part 3/4/5 提供 CodecServer、AVBuffer/Surface、生命周期、错误和回调边界；后端内部算法和动态库实现不在本目录展开。
