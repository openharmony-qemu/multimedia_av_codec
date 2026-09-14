# Part 3：倍速播放特性

## 实体概念

倍速播放通过速度参数、视频解码帧保留/丢弃策略、音视频同步和 Sink/媒体管线协同，使媒体以非 1.0 倍速播放。Part 3 覆盖特性策略及 Codec/管线交互边界，组件内部实现由对应 知识入口 实现。

## 代码入口

- C API：`interfaces/kits/c/native_avcodec_base.h` 中 `OH_MD_KEY_VIDEO_DECODER_SPEED`。
- 视频服务：`services/services/codec/server/video/features/smart_fluency_decoding/`。
- 视频 Filter：`services/media_engine/filters/decoder_surface_filter.*`。
- Demuxer/SampleQueue/Sink 的速度接口：属于媒体管线协同边界，暂未归类。

## 边界

不得把 Audio Sink、Demuxer、Subtitle Sink 或媒体同步器的全部实现写入Part 3知识；Part 3文档只描述速度参数、Codec 策略、回调和协同约束。
