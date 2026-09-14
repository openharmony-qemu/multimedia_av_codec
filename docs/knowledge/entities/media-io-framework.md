# 媒体输入输出框架（Pending Block概要）

Source、Demuxer、Muxer 和 Media Engine/管线由多个模块实现，目前没有明确的单一 知识入口。本文件只描述公共输入输出关系，不归类Part 1至Part 5。

```text
Source -> Demuxer -> Codec -> Sink/Surface
Encoder -> Muxer -> DataSink
Media Engine Filter/Module 覆盖连接和调度
```

代码范围：`services/media_engine/plugins/source/`、`plugins/demuxer/`、`modules/demuxer/`、`modules/muxer/`、`filters/`。详见 [Pending Block 媒体管线边界](pending/README.md) 和 [技术边界](../technologies/pending/media-pipeline-boundary.md)。
