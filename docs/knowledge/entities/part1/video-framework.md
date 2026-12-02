# Part 1：视频编解码公共框架

## 实体概念

视频编解码公共框架为所有视频后端提供统一的创建、配置、生命周期、Buffer/Surface、回调、错误和实例管理能力。具体后端由Part 3（FCodec/H.264）、Part 4（软件 H.265）和Part 5（HCodec）实现。

## Part 1 覆盖的内部特性

- 编码图像预处理：`frameworks/native/avcodec/pre_processing/cpu_image_processor/`、`fast_kits_interface/`。
- 编码帧丢弃：`frameworks/native/avcodec/pre_processing/frame_drop/`。
- 一入二出编码及其公共适配：视频编码器相关预处理/Surface 适配路径。
- 解码色彩空间转换：视频解码公共服务/Surface 路径中的色彩空间配置和转换协同。
- 公共视频服务：`CodecServer`、参数检查、回调、Surface、实例状态和后处理接口边界。

## 典型流程

```text
Video C/Inner API
  -> CodecClient/IPC
  -> CodecServer（Part 1）
  -> VideoCodecLoader/CodecBase
  -> FCodec/H.264（Part 3）
     Software H.265（Part 4）
     HCodec（Part 5）
  -> AVBuffer/Surface callback
```

## 约束

- Part 1 实现公共状态和资源顺序，后端不得绕过 CodecServer 暴露私有生命周期。
- “Codec 内部后处理”与“媒体管线通用后处理”分开：后者位于 `services/media_engine/`，暂未归类。
- 后端新增参数必须先通过公共 Format/Meta、Capability 或 IPC 契约评审。

## 代码入口

- `frameworks/native/avcodec/`
- `frameworks/native/avcodec/pre_processing/`
- `services/services/codec/server/video/codec_server.*`
- `services/services/codec/server/video/codec_factory.*`
- `services/engine/codec/video/video_codec_loader.*`
