# Part 3：FCodec、H.264 与 ROI

## 实体概念

FCodec 是视频软件 Codec 后端；H.264/AVC 由 `avcencoder` 专用实现提供；ROI 是编码时描述感兴趣区域坐标、QP 偏移和语义标签的参数能力。

## 代码入口

- FCodec：`services/engine/codec/video/fcodec/`、`fcodec_loader.*`。
- AVC：`services/engine/codec/video/avcencoder/`、`avc_encoder_loader.*`。
- ROI API：`interfaces/kits/c/native_avcodec_videobase.h` 的 ROI keys 和格式化函数。
- ROI 测试：`test/unittest/video_test/roi_string_test/`、相关 Fuzz。

## 边界

FCodec/AVC/ROI 后端实现归Part 3；公共 CodecServer、Surface/Buffer 生命周期归Part 1；HCodec 中的硬件 ROI 适配归Part 5，但必须遵守公共 ROI 参数契约。
