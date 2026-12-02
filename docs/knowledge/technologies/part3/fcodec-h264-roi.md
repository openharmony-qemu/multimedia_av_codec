# Part 3：FCodec、H.264 与 ROI 机制

## FCodec

`FCodecLoader` 动态创建 FCodec 软件后端并查询能力，具体实现位于 `services/engine/codec/video/fcodec/`，通过 `CodecBase` 接入Part 1 公共框架。

## H.264/AVC

`AvcEncoderLoader` 加载 `avc_encoder`，`services/engine/codec/video/avcencoder/` 实现编码器、参数转换、能力列表和 H.264 profile/level 映射。

## ROI

ROI 参数通过 `native_avcodec_videobase.h` 中的坐标、Delta QP、语义标签等 key 表达，并格式化为标准 ROI 字符串；FCodec/AVC 及其他后端按公共契约消费。HCodec 的硬件 ROI 处理由Part 5 实现。

## 约束

ROI 坐标必须在视频宽高范围内，参数组合和字符串长度必须校验；后端不能改变公共 API 的 ROI 语义。
