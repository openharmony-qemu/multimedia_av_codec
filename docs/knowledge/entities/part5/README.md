# Part 5实体知识：硬件 HCodec

## 覆盖范围

Part 5 覆盖 HCodec 硬件编解码器及 Codec HDI 适配，包括 HCodec、HEncoder、HDecoder、状态机、消息循环、Buffer/Surface、QoS 和硬件 DFX。

## 代码入口

- `services/engine/codec/video/hcodec/`
- `services/engine/codec/video/hcodec/BUILD.gn`
- `test/unittest/hcodec_test/`
- 硬件 Codec 相关 `test/moduletest/vcodec/` 和 Fuzz

## 边界

Part 5通过Part 1 CodecServer/CodecBase/Loader 接入；HCodec 内部 HDI、硬件状态机和驱动交互属于Part 5，不应被其他模块文档展开复制。
