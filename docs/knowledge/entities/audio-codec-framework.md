# 音频编解码框架（跨模块概要）

> 音频编解码框架由Part 2 覆盖；本文只保留与Part 1 公共服务、Part 3能力查询和Pending Block 媒体管线的交互边界。

## 公共边界

音频 Codec 使用Part 1提供的 SA/IPC、实例生命周期、AVBuffer/Format、回调和 DFX 契约；Part 2 实现音频服务、音频引擎和格式插件。CodecList 的音频能力汇总由Part 3 覆盖，Audio Sink/媒体管线属于暂未归类范围。

## 代码入口

- API：`interfaces/kits/c/native_avcodec_audiodecoder.h`、`native_avcodec_audioencoder.h`
- 服务：`services/services/codec/server/audio/`
- 引擎：`services/engine/codec/audio/`
- 插件：`services/media_engine/plugins/ffmpeg_adapter/audio_decoder/`、`audio_encoder/`

详细文档：[Part 2音频编解码框架](part2/audio-codec.md)。
