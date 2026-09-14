# Pending Block 实体知识

## 范围

Pending Block 包含当前尚未单独归类的媒体输入输出和安全媒体内容：

- 媒体数据源 Source：`services/media_engine/plugins/source/`
- 解封装 Demuxer：`services/media_engine/modules/demuxer/`、`services/media_engine/plugins/demuxer/`
- 封装 Muxer：`services/media_engine/modules/muxer/`、`services/media_engine/plugins/ffmpeg_adapter/muxer/`
- 媒体引擎与管线适配：`services/media_engine/filters/`、`services/media_engine/modules/`
- 媒体管线后处理与增强：`services/media_engine/modules/post_processor/`、部分 Filter
- DRM 与媒体解密：`services/drm_decryptor/`、`interfaces/inner_api/native/drm_i_*`
- HTTP Source：`services/media_engine/plugins/source/http_source/`，详见 [HTTP Source](http-source.md)

## 文档策略

本目录只记录目录地图、公共输入输出、Plugin 契约、测试入口和暂未归类项，不展开具体内部实现。

## 公共关系

- Source/Demuxer 向 Codec 提供压缩样本和媒体参数。
- Muxer 接收 Encoder 输出样本。
- Media Engine 连接 Codec、Source、Demuxer、Muxer 和 Sink。
- Part 3 的倍速特性与这些模块存在接口关联，但不改变本目录的代码范围。
- Part 1 的 Codec 内部后处理与本目录的媒体管线后处理属于不同边界。
