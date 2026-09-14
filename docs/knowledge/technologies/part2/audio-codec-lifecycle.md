# Part 2：音频 Codec 生命周期与后端

## 解决的问题

将统一音频 API、服务端生命周期、AVBuffer/Format 和 AAC/MP3/FLAC/AMR/G711/Opus 等后端连接起来。

## 核心流程

```text
Create -> Configure -> Prepare -> Start
      -> queue/dequeue audio AVBuffer
      -> EOS/Flush/Stop/Reset/Release
```

## 代码关联

- `services/services/codec/server/audio/`
- `services/engine/codec/audio/`
- `services/media_engine/plugins/ffmpeg_adapter/audio_decoder/`
- `services/media_engine/plugins/ffmpeg_adapter/audio_encoder/`
- `test/unittest/audio_test/`

## 约束

音频采样率、声道、采样格式、帧大小和 Buffer 长度必须检查；插件是否构建由 feature/依赖决定；音频 Sink 和媒体管线速度控制只通过衔接接口，不纳入音频 Codec 内部实现知识。
