# Pending Block：媒体输入输出与管线边界

## 范围

本技术文档只描述暂未归类 知识入口 的公共边界：Source、Demuxer、Muxer、Media Engine Filter/Module、媒体同步、Sink 以及管线后处理与增强。

## 代码地图

- Source：`services/media_engine/plugins/source/`、`http_source/`
- Demuxer：`services/media_engine/modules/demuxer/`、`plugins/demuxer/`
- Muxer：`services/media_engine/modules/muxer/`、`plugins/ffmpeg_adapter/muxer/`
- Filter：`services/media_engine/filters/`
- Module：`services/media_engine/modules/`
- 管线后处理：`services/media_engine/modules/post_processor/`

## 公共交互

```text
Source -> Demuxer -> Decoder -> Sink/Surface
Encoder -> Muxer -> DataSink
Filter/Module 连接和调度上述实体
```

## 后续补充项

- 各 Source、Demuxer、Muxer、Filter、Module 子目录的具体知识入口。
- 媒体管线后处理/增强与 Codec 内部后处理的范围切分。
- 倍速播放在 Demuxer、Audio Sink、Video Sink、字幕和同步链路中的内部实现模块。

在 知识入口 确认前，只能修改已确认的公共接口或经多模块评审的适配代码。
