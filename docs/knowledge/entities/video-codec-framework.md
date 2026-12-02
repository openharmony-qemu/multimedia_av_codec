# 视频编解码框架（跨模块概要）

> 本文只描述跨模块公共边界。实现细节按后端 知识入口 加载：Part 1 覆盖公共框架和 Codec 内部视频前后处理，Part 3 覆盖 FCodec/H.264/ROI，Part 4 覆盖软件 H.265，Part 5 覆盖 HCodec。

## 公共数据流

```text
C/Inner API -> Part 1 CodecServer/CodecBase/Loader
            -> Part 3 FCodec/H.264
            -> Part 4 软件 H.265
            -> Part 5 HCodec
            -> AVBuffer/Surface 回调
```

## 范围边界

| 范围 | 文档入口 |
|---|---|
| API、IPC、实例、公共状态、Buffer/Surface 生命周期 | Part 1 |
| 编码图像预处理、编码帧丢弃、一入二出编码、解码色彩空间转换等 Codec 内部特性 | Part 1 |
| FCodec、H.264/AVC、ROI | Part 3 |
| 软件 H.265/HEVC（当前仓库主要体现为软件解码器） | Part 4 |
| 硬件 HCodec/HDI | Part 5 |
| `services/media_engine/` 中通用管线后处理/增强 | Pending Block |

详细文档：

- [Part 1视频框架](part1/video-framework.md)
- [Part 3 FCodec/H.264/ROI](part3/fcodec-h264-roi.md)
- [Part 4软件 H.265](part4/software-h265.md)
- [Part 5 HCodec](part5/hcodec.md)
