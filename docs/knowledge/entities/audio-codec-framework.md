# 音频编解码框架

## 实体概念

| 子维度 | 内容 |
|---|---|
| 实体名称 | 音频编解码框架（Audio Codec Framework） |
| 实体定义 | 为音频编码器和解码器提供统一 API、服务生命周期、音频参数和多格式插件适配。 |
| 核心特征 | 使用 AVBuffer/Format/回调传输音频数据，支持多种 FFmpeg 和专用音频格式插件，并可接入 Audio Sink。 |
| 类型/分类 | 音频编码、音频解码、音频 Codec Base、采样格式/重采样及音频输出。 |

## 上下文边界

### 典型交互流程

创建 Audio Encoder/Decoder → 设置回调和 Format → Configure/Prepare/Start → 提交或消费音频 Buffer → EOS/Flush/Stop/Reset/Release。具体顺序按音频 API 头文件为准。

### 异常处理路径

格式不支持、参数越界、插件创建失败或音频后端异常时，返回错误状态并停止相关任务；异步回调不得在实例失效后继续访问音频对象或 Buffer。

## 规格与约束

- 音频格式、采样率、声道布局、采样格式和帧大小必须经过能力或参数校验。
- 各格式插件由 `config.gni` 和第三方依赖决定，不能假设所有格式始终可用。
- 音频 Codec 与 Audio Sink 是不同实体，编码/解码模块不负责完整音频播放业务。

## 知识关联

- 上层：`native_avcodec_audiodecoder.h`、`native_avcodec_audioencoder.h`。
- 平级：视频 Codec、CodecList、Media Engine Audio Filter、Audio Sink。
- 下游：FFmpeg 音频插件、G711/MP3/Opus/AMR/FLAC 等专用插件和 `audio_framework`。

## 代码与符号

| 内容 | 路径/符号 |
|---|---|
| C API | `interfaces/kits/c/native_avcodec_audiodecoder.h`、`native_avcodec_audioencoder.h` |
| Inner API | `interfaces/inner_api/native/avcodec_audio_decoder.h`、`avcodec_audio_encoder.h` |
| Framework 实现 | `frameworks/native/avcodec/avcodec_audio_*_impl.*` |
| 服务实现 | `services/services/codec/server/audio/` |
| 引擎抽象 | `services/engine/codec/audio/` |
| 音频插件 | `services/media_engine/plugins/ffmpeg_adapter/audio_decoder/`、`audio_encoder/` |
| 管线适配 | `services/media_engine/filters/audio_*_filter.cpp` |
