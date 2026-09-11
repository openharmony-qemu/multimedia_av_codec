# 视频编解码框架

## 实体概念

| 子维度 | 内容 |
|---|---|
| 实体名称 | 视频编解码框架（Video Codec Framework） |
| 实体定义 | 为视频编码器和解码器提供统一的 API、服务实例、Buffer/Surface 数据通路和软硬件后端适配。 |
| 核心特征 | 支持 Buffer/Surface 模式、异步回调、EOS、Flush/Reset/Release、硬件 HDI 和多种软件/专用后端。 |
| 类型/分类 | 视频编码、视频解码；硬件 HCodec、软件 FCodec、专用 AVC/HEVC/AV1/VPx 后端。 |

## 上下文边界

### 典型交互流程

1. 通过视频 C API 或 Inner API 创建 Encoder/Decoder。
2. 配置回调、Format、Surface 或自定义 Buffer。
3. 按接口契约执行 Configure、Prepare、Start。
4. 通过输入 Buffer/Surface 提交数据，接收输出 Buffer/Surface 回调。
5. 发生 EOS、Flush、Stop、Reset 或 Release 时停止任务并释放资源。

### 状态流转

服务端 `CodecServer` 定义了 UNINITIALIZED、INITIALIZED、CONFIGURED、RUNNING、FLUSHED、END_OF_STREAM、ERROR 等状态。具体 API 是否允许某个转换，必须以接口头文件和服务端校验为准。

### 异常处理路径

参数校验失败、后端创建失败、Surface/Buffer 无效或服务死亡时，服务端返回错误并通过 callback/IPC 通知；清理流程必须停止任务、解除回调、释放后端、队列、Surface 和 DRM 资源。

## 规格与约束

- Surface 模式不能按普通 Buffer 模式推断所有权和释放方式。
- 输入/输出 Buffer 的 index、size、PTS、flag 必须在边界内。
- 硬件和软件 Codec 是否可用取决于 `config.gni`、`global_parts_info` 和产品依赖。
- DRM、后处理、时域可伸缩、智能流畅解码等为条件能力，不是所有产品的固定行为。

## 知识关联

- 上层：`native_avcodec_videodecoder.h`、`native_avcodec_videoencoder.h`。
- 平级：音频 Codec、CodecList、Media Engine Filter、DRM、DFX。
- 下游：`CodecBase`、HCodec/FCodec、AVC/HEVC/AV1/VPx 后端和 Codec HDI。

## 代码与符号

| 内容 | 路径/符号 |
|---|---|
| C API | `interfaces/kits/c/native_avcodec_videodecoder.h`、`native_avcodec_videoencoder.h` |
| Inner API | `interfaces/inner_api/native/avcodec_video_decoder.h`、`avcodec_video_encoder.h` |
| Framework 实现 | `frameworks/native/avcodec/avcodec_video_*_impl.*` |
| 服务实现 | `services/services/codec/server/video/codec_server.*` |
| 后端抽象 | `services/engine/base/`、`services/engine/codec/video/` |
| 硬件后端 | `services/engine/codec/video/hcodec/` |
| 软件/专用后端 | `fcodec/`、`avcencoder/`、`hevcdecoder/`、`av1decoder/`、`vpxdecoder/` |
