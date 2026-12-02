# Part 3实体知识

## 覆盖范围

Part 3 覆盖 CodecList/Capability、倍速播放特性、FCodec 软件视频编解码器、H.264/AVC 编码器及 ROI 能力。

## 覆盖实体

- [编解码能力查询](capability-query.md)
- [倍速播放](playback-speed.md)
- [FCodec 与 H.264/ROI](fcodec-h264-roi.md)

## 边界

Part 3通过Part 1 的 CodecServer、Loader、AVBuffer/Surface 和 IPC 契约接入；不实现 H.265 软件实现（Part 4）或 HCodec/HDI（Part 5）。倍速播放涉及媒体管线、Sink 和 Demuxer 时，只实现本特性的协议和协同部分。
