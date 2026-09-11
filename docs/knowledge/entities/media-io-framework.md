# 媒体输入输出框架

## 实体概念

媒体输入输出框架由 Source、Demuxer 和 Muxer 三类实体组成：Source 提供字节流，Demuxer 将容器拆成轨道和样本，Muxer 将编码样本写入容器。

## 上下文边界

### 播放/读取路径

```text
File/FD/DataStream/HTTP Source
  -> Source Plugin
  -> Demuxer Plugin
  -> MediaDemuxer + SampleQueue
  -> Decoder
```

### 录制/写入路径

```text
Encoder
  -> MediaMuxer
  -> Muxer Plugin
  -> DataSink(FD/File)
  -> Media Container
```

### 异常处理路径

Source 读取失败、Demuxer 解析失败、Seek 失败、Muxer 轨道参数不合法或 DataSink 写入失败时，应停止相关任务并返回错误；所有后台下载、解析、读取和写入任务必须与 Stop/Reset/Release 同步。

## 规格与约束

- Demuxer 输出的是压缩样本，Decoder 负责后续解码。
- Muxer 接收编码样本，不负责原始音视频编码。
- 同一个 Demuxer 实例的同步读取和异步读取模式按接口契约使用，不能随意混用。
- 外部媒体容器和网络数据是不可信输入，需覆盖截断、畸形长度、未知轨道和异常时间戳。
- HTTP/HLS/DASH 细节以 `services/media_engine/plugins/source/http_source/AGENTS.md` 及其实现为准。

## 知识关联

- 上层：`native_avsource.h`、`native_avdemuxer.h`、`native_avmuxer.h`。
- 平级：Codec、Media Engine Filter、DRM、SampleQueue、PTS 转换。
- 下游：FFmpeg/MPEG4 Demuxer、FFmpeg/MPEG4/FLV Muxer、File/FD/DataStream/HTTP Source。

## 代码与符号

| 内容 | 路径/符号 |
|---|---|
| C API/Inner API | `interfaces/kits/c/` 和 `interfaces/inner_api/native/` 对应 avsource/avdemuxer/avmuxer 文件 |
| Framework | `frameworks/native/avsource/`、`avdemuxer/`、`avmuxer/` |
| Demuxer Module | `services/media_engine/modules/demuxer/media_demuxer.*`、`sample_queue.*` |
| Muxer Module | `services/media_engine/modules/muxer/media_muxer.*`、`data_sink_*.*` |
| Source Plugin | `services/media_engine/plugins/source/` |
| Demuxer Plugin | `services/media_engine/plugins/demuxer/` |
| Muxer Plugin | `services/media_engine/plugins/ffmpeg_adapter/muxer/` |
