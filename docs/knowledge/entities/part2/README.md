# Part 2实体知识：音频编解码框架

## 覆盖范围

Part 2 覆盖音频 Encoder、Decoder、Audio Codec 服务对象、音频参数/Buffer 处理和音频 Codec 插件适配。

## 代码入口

- `interfaces/kits/c/native_avcodec_audiodecoder.h`
- `interfaces/kits/c/native_avcodec_audioencoder.h`
- `interfaces/inner_api/native/avcodec_audio_decoder.h`
- `interfaces/inner_api/native/avcodec_audio_encoder.h`
- `frameworks/native/avcodec/avcodec_audio_*_impl.*`
- `services/services/codec/server/audio/`
- `services/engine/codec/audio/`
- `services/media_engine/plugins/ffmpeg_adapter/audio_decoder/`
- `services/media_engine/plugins/ffmpeg_adapter/audio_encoder/`

## 边界

Part 2使用Part 1提供的 SA/IPC、公共生命周期、AVBuffer/Format 和 DFX 契约；Audio Sink、媒体管线和封装/解封装不因音频 Codec 依赖而归Part 2。
