# DRM 与 DFX

## 实体概念

本实体包含两个横切模块：DRM 为受保护媒体提供 KeySession/解密/安全解码路径；DFX 为 Codec、Source、Demuxer、Muxer 和服务提供日志、事件、Trace、Dump、超时和统计能力。

## DRM 上下文与流程

```text
Demuxer/CENC metadata
  -> Codec API / IPC
  -> CodecServer
  -> CodecDrmDecrypt
  -> Hardware Decoder / Secure Video Path
```

接口位于 `interfaces/inner_api/native/drm_i_keysession_service.h` 和 `drm_i_mediadecryptmodule_service.h`，实现位于 `services/drm_decryptor/`，并在 CodecServer 视频路径集成。`av_codec_support_drm` 与 `global_parts_info.multimedia_drm_framework` 共同影响是否启用。

DRM 异常包括 KeySession 无效、解密失败、输入 Buffer 不符合加密描述和硬件安全路径不可用；处理时不得泄露密钥或敏感媒体信息。

## DFX 上下文与能力

- 日志：`avcodec_log.h`、`avcodec_log_ex.h`。
- Trace：`avcodec_trace.h`。
- 系统事件：`avcodec_sysevent.*`。
- Dump：`avcodec_dump_utils.*`。
- 超时：`avcodec_xcollie.*`。
- DFX 组件：`avcodec_dfx_component.*`。
- 关联资源：`services/utils/task_thread.*`、事件管理器和实例内存/操作统计。

## 约束

- DRM 资源的创建、使用和释放必须与 Codec 生命周期一致。
- DFX 日志不得包含密钥、凭据、完整媒体数据或过量热路径信息。
- DFX 失败不得破坏主媒体流程，除非接口明确要求；事件上报应有边界和降级。

## 测试与代码

- DRM Fuzz：`test/fuzztest/drmdecryptor_fuzzer/`、`hwdecoderdrm_fuzzer/`。
- DRM Unit：`test/unittest/video_test/drm_decryptor_test/`。
- DFX 代码：`services/dfx/`。
- 配置和依赖：`config.gni`、`bundle.json` 的 DRM/DFX 相关 feature 和组件。
