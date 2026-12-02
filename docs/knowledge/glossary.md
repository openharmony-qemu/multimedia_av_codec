# 术语表

> 术语表只记录本仓库中具有特定语义、容易混淆或需要导航的术语。

| 术语 | 定义 | 文档入口 |
|---|---|---|
| av_codec | OpenHarmony Standard 媒体服务组件，提供 Codec、CodecList、Source、Demuxer、Muxer 等原子能力 | [部件总览](entities/av-codec-component.md) |
| Part 1 | 视频公共框架、Codec 内部视频前后处理、SA/IPC、DFX、资源和部件级治理 | [Part 1](entities/part1/README.md) |
| Part 2 | 音频编解码框架 | [Part 2](entities/part2/README.md) |
| Part 3 | 能力查询、倍速播放、FCodec、H.264/AVC 和 ROI | [Part 3](entities/part3/README.md) |
| Part 4 | 软件 H.265/HEVC | [Part 4](entities/part4/README.md) |
| Part 5 | 硬件 HCodec | [Part 5](entities/part5/README.md) |
| Pending Block | 暂未归类的 Source、Demuxer、Muxer、媒体引擎/管线、管线增强和 DRM | [Pending Block](entities/pending/README.md) |
| Codec | 音视频编码器或解码器能力对象 | [视频概要](entities/video-codec-framework.md)、[音频概要](entities/audio-codec-framework.md) |
| CodecList/Capability | 查询 Codec 名称、MIME、格式范围和软硬件能力的机制 | [能力查询](entities/part3/capability-query.md) |
| FCodec | 视频软件 Codec 后端 | [FCodec/H.264/ROI](entities/part3/fcodec-h264-roi.md) |
| H.264/AVC | 视频编码格式及其 AVC Encoder 实现 | [FCodec/H.264/ROI](entities/part3/fcodec-h264-roi.md) |
| H.265/HEVC | 视频编码格式及软件 HEVC Decoder 实现 | [软件 H.265](entities/part4/software-h265.md) |
| HCodec | 硬件 Codec 后端及 Codec HDI 适配 | [HCodec](entities/part5/hcodec.md) |
| ROI | Region of Interest，视频编码感兴趣区域参数 | [FCodec/H.264/ROI](entities/part3/fcodec-h264-roi.md) |
| 倍速播放 | 通过速度参数、解码保留/丢帧、音视频同步等实现不同播放速率 | [倍速播放](entities/part3/playback-speed.md) |
| AVBuffer | 音视频数据和输入输出缓冲区抽象 | [Buffer 生命周期](technologies/buffer-lifecycle.md) |
| Surface 模式 | 通过 Surface/SurfaceBuffer 进行视频输入输出的模式 | [视频 Codec 前后处理](technologies/part1/video-codec-pre-post.md) |
| SA 3011 | `av_codec_service` 的 System Ability 注册项 | [SA/IPC](technologies/part1/sa-ipc-instance.md) |
| IPC Proxy/Stub | OHOS 跨进程客户端代理和服务端存根 | [SA/IPC](technologies/part1/sa-ipc-instance.md) |
| DFX | 日志、Trace、HiSysEvent、HiCollie、Dump、统计和资源诊断 | [DFX](entities/part1/dfx-resource.md) |
| Feature | `config.gni` 中控制编译和能力裁剪的参数 | [GN/Feature](technologies/gn-feature-build.md) |
| EOS | End Of Stream，流结束标记 | [Buffer 生命周期](technologies/buffer-lifecycle.md) |
