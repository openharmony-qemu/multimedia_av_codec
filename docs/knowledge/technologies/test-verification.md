# 测试与验证（跨模块划分）

- Part 1：部件级聚合、总体构建、公共接口/IPC/实例/DFX 的总体验证。
- Part 2：音频 Codec 及音频插件测试。
- Part 3：CodecList、倍速、FCodec、H.264/ROI 测试。
- Part 4：软件 H.265 测试。
- Part 5：HCodec/HDI、硬件 Buffer/Surface 测试。
- Pending Block：Source、Demuxer、Muxer、Media Engine/管线测试。

公共目标位于 `test/BUILD.gn`：`av_codec_unit_test`、`av_codec_module_test`、`av_codec_fuzz_test`、`http_source_unit_test`、`video_codec_unit_test` 等。详细治理见 [Part 1构建与测试治理](part1/build-test-governance.md)。
