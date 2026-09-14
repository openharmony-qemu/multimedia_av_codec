# Part 4实体知识：软件 H.265

## 覆盖范围

Part 4 覆盖软件 H.265/HEVC 解码器动态库、HEVC API 适配、能力注册和对应软件解码测试。

## 代码入口

- `services/engine/codec/video/hevcdecoder/`
- `services/engine/codec/video/hevc_decoder_loader.cpp`
- `services/engine/codec/video/hevc_decoder_loader.h`
- `test/moduletest/vcodec/hevcswdecoder/`
- `test/unittest/video_test/vcodec_framework_test/` 中 HEVC 测试

## 边界

Part 4使用Part 1 的 CodecBase/VideoCodecLoader、服务生命周期、Buffer/Surface 和 DFX；不覆盖 HCodec（Part 5）及公共 CodecServer（Part 1）。
