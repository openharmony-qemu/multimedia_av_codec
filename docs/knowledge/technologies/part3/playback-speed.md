# Part 3：倍速播放协同机制

## 解决的问题

让用户设置的播放速度在视频解码策略、帧保留/丢弃、音视频同步和媒体管线之间保持一致，降低高倍速播放的解码和渲染压力。

## 核心机制

- C API 通过 `OH_MD_KEY_VIDEO_DECODER_SPEED` 传递视频解码速度。
- `SmartFluencyDecoding` 根据用户速度和统计速度更新保留策略。
- `AdaptiveFramerateController`、帧丢弃和解码输出策略协同控制解码压力。
- `DecoderSurfaceFilter`、Demuxer、Audio Sink、Subtitle Sink 等通过 SetSpeed/回调传递管线速度；这些组件的内部 暂未归类。
- `AdaptiveFramerateController` 和 decoding behavior analyzer 的倍速策略归入Part 3 特性知识；事件管理和资源统计仍遵循Part 1 公共 DFX 契约。

## 代码关联

- `services/services/codec/server/video/features/smart_fluency_decoding/`
- `services/services/common/adaptive_framerate_controller/`
- `interfaces/kits/c/native_avcodec_base.h`
- `services/media_engine/filters/decoder_surface_filter.cpp`

## 约束

速度必须经过合法范围校验；速度更新不能破坏 PTS、EOS、Buffer 释放和同步器状态。Part 3 实现速度特性策略和接口协同，不拥有所有媒体管线组件。
