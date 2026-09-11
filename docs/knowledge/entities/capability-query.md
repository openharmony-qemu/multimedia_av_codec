# 编解码能力查询

## 实体概念

| 子维度 | 内容 |
|---|---|
| 实体名称 | 编解码能力查询（CodecList/Capability） |
| 实体定义 | 查询系统当前可用 Codec 及其 MIME、类型、音视频格式和参数范围的服务能力。 |
| 核心特征 | 将“发现可用能力”和“执行编解码”分离，结果受产品、硬件、软件后端和 feature 影响。 |
| 类型/分类 | Codec 名称查询、MIME 查询、音频能力、视频能力、硬件/软件能力和参数范围。 |

## 上下文边界

### 典型交互流程

客户端创建 CodecList → 请求 Codec/Capability → 服务端读取/组织后端能力 → 返回能力对象 → 调用方据此选择 Codec 并配置 Format。

### 异常处理路径

不存在、未启用或不支持的 Codec 返回明确错误/空结果；能力结果不能替代实例创建时的最终参数校验。

## 规格与约束

- 不得仅凭硬编码名称推断目标产品一定支持某格式。
- 能力查询结果与实际后端资源仍可能受运行时资源、Surface、DRM 和产品配置限制。
- 新增 Codec 或参数时需同时检查能力生成、服务 IPC、C API 和测试覆盖。

## 代码与符号

| 内容 | 路径/符号 |
|---|---|
| C API | `interfaces/kits/c/native_avcapability.h` |
| Inner API | `interfaces/inner_api/native/avcodec_list.h`、`avcodec_info.h` |
| Framework | `frameworks/native/avcodeclist/` |
| 服务 | `services/services/codeclist/client/`、`ipc/`、`server/` |
| 引擎 | `services/engine/codeclist/` |
| Filter 适配 | `services/media_engine/filters/codec_capability_adapter.cpp` |
