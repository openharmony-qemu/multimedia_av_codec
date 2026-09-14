# 架构设计及模块边界

## 总体原则

| 原则 | 描述 | 目的 |
|---|---|---|
| 公共接口与内部实现分离 | C API、Inner API、IPC、Plugin 和 CodecBase 作为稳定接口；具体实现按 Part/Block 展开 | 降低模块耦合，保持接口稳定 |
| 原子能力组合 | Codec、Source、Demuxer、Muxer、Sink 通过媒体引擎和插件组合 | 支持播放、录制、转码和媒体文件处理 |
| 后端可替换 | 通过 CodecBase、Loader、Factory 对接软件、硬件和专用后端 | 适配不同产品和芯片 |
| 配置驱动 | 由 `config.gni`、`bundle.json` 和外部组件决定可用能力 | 支持产品裁剪和条件构建 |
| 服务化隔离 | 主要实例通过 `av_codec_service` 和 SA/IPC 提供 | 统一进程边界、实例和资源管理 |

## 分层架构

```text
应用 / Native C API
        |
Frameworks Native Client / Inner API
        |
Part 1：SA 3011 / IPC / 实例 / DFX / 视频公共框架
        |
+-------+-----------+------------+----------------+
|       |           |            |                |
Part 1  Part 2     Part 3       Part 4 / Part 5  Pending Block
视频    音频       能力/倍速/   软件H265/硬件    Source/Demuxer/
公共    编解码     FCodec/     HCodec           Muxer/媒体管线
框架               H264/ROI
        |
CodecBase / Loader / Plugin API
        |
硬件 HDI、软件 Codec、FFmpeg 和专用媒体实现
```

## 模块职责

| Part/Block | 功能 | 代码入口 |
|---|---|---|
| Part 1 | 视频 Codec 公共框架、Codec 内部视频前后处理、SA/IPC、实例、DFX、资源和部件级治理 | `frameworks/native/avcodec/`、`services/services/sa_avcodec/`、`services/services/codec/server/video/`、`services/dfx/`、`services/utils/` |
| Part 2 | 音频 Codec 服务、音频引擎和音频格式插件 | `services/services/codec/server/audio/`、`services/engine/codec/audio/` |
| Part 3 | CodecList/Capability、倍速、FCodec、H.264/AVC、ROI | `services/engine/codeclist/`、`services/services/codeclist/`、`services/engine/codec/video/fcodec/`、`avcencoder/` |
| Part 4 | 软件 H.265/HEVC | `services/engine/codec/video/hevcdecoder/`、`hevc_decoder_loader.cpp` |
| Part 5 | 硬件 HCodec/HDI | `services/engine/codec/video/hcodec/` |
| Pending Block | Source、Demuxer、Muxer、媒体引擎、管线适配、管线后处理/增强和 DRM | `services/media_engine/`、`services/drm_decryptor/` |

## 跨模块数据流

### 视频 Codec

```text
C API/Inner API
  -> CodecClient/IPC
  -> CodecServer / CodecBase
  -> Part 3 FCodec/H.264、Part 4 软件 H.265、Part 5 HCodec
  -> AVBuffer/Surface callback
```

### 能力查询

```text
CodecList API
  -> IPC 服务边界
  -> CodecList Builder/Capability
  -> 音频、FCodec/H.264、软件 H.265、HCodec 能力
```

### 播放与录制

```text
Source -> Demuxer -> Decoder -> Sink/Surface
Encoder -> Muxer -> DataSink
```

## 公共约束

- 公共 API、IPC InterfaceCode、Parcel、AVBuffer/Surface、Format/Meta、Plugin API 和错误码必须保持语义一致。
- 后端扩展通过 CodecBase、Loader、Factory 或 Plugin API 接入，不绕过公共入口。
- Part 1 的 Codec 内部视频前后处理与 Pending Block 的媒体管线后处理/增强分开记录。
- DRM 只在 Pending Block 记录公共安全接口和代码地图，避免在全仓概要中展开内部实现。
