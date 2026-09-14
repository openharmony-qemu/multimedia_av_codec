# Part 2：音频编解码框架

## 实体概念

音频编解码框架为 AAC、MP3、FLAC、AMR、G711、Opus、DTS、EAC3、TrueHD、WMA、ALAC、GSM、ADPCM 等条件能力提供统一音频 Codec API 和后端适配。

## 生命周期

创建 → 配置回调与音频 Format → Configure/Prepare/Start → 输入输出 AVBuffer → EOS/Flush/Stop/Reset/Release。具体前置条件以音频 C/Inner API 头文件为准。

## 关键约束

- 采样率、声道、声道布局、采样格式、帧大小和 Buffer 长度必须校验。
- 格式插件和第三方依赖由 feature 控制，不得假设所有格式在所有产品可用。
- 音频 Codec 只覆盖编解码；Audio Sink、播放速度的渲染和媒体管线由其他边界协同。

## 代码符号

| 类型 | 入口 |
|---|---|
| 服务 | `services/services/codec/server/audio/` |
| 引擎 | `services/engine/codec/audio/` |
| Framework | `frameworks/native/avcodec/avcodec_audio_*_impl.*` |
| 插件 | `services/media_engine/plugins/ffmpeg_adapter/audio_decoder/`、`audio_encoder/` |
