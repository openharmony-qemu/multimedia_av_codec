# 插件与编解码后端适配

## 解决的问题

将稳定的媒体能力接口与具体的 FFmpeg、MPEG4、HTTP、硬件 HDI、专用音视频格式实现解耦，使同一部件可以按产品和依赖裁剪。

## 核心概念

- **Plugin API**：`interfaces/plugin/` 中的 Source、Demuxer、Muxer、Codec、Sink 契约。
- **CodecBase**：服务 Codec 与具体后端之间的统一抽象。
- **Loader/Factory**：依据类型、MIME、名称、Capability 和 feature 选择实现。
- **Plugin Manager**：发现、创建和管理媒体插件。

## 原理与数据流

```text
Media API / Filter
  -> Media module
  -> Plugin Manager or Codec Factory
  -> Plugin / CodecBase
  -> FFmpeg, specialized codec, or Hardware Codec HDI
```

## 使用方式

- 新插件需定义正确的插件类型、API 版本、注册信息和 GN target。
- 新 Codec 后端需补充 loader/factory 选择、参数转换、Buffer/Surface 语义和能力查询。
- 修改 FFmpeg/MPEG4/HTTP 插件时同步检查 `services/media_engine/plugins/` 对应 BUILD.gn、依赖和测试。

## 约束与限制

- 不能绕过 Plugin API 或 CodecBase 直接暴露具体后端。
- 动态库卸载前必须停止回调和任务，确保无对象持有失效函数地址。
- 第三方组件缺失时 feature 可能自动关闭；不能将条件能力写成必然能力。
