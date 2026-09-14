# Part 1：视频 Codec 内部前处理与后处理

## 解决的问题

在视频 Codec 框架内部完成编码前图像处理、帧率/帧丢弃、双路输出和解码输出色彩空间协同，同时保持后端无关的 Codec API、Buffer/Surface 和生命周期契约。

## 机制范围

- 编码图像预处理：CPU 图像处理、Fast Kits Interface、格式/尺寸等输入准备。
- 编码帧丢弃：`FrameDropFilter` 和 Drop Strategy，按帧率/时间戳筛选输入。
- 一入二出编码：在编码器公共预处理/Surface 适配边界处理主输出与次输出。
- 解码色彩空间转换：视频解码公共服务和 `DecoderSurfaceFilter` 中的目标色彩空间参数与输出协同。

## 代码入口

- `frameworks/native/avcodec/pre_processing/cpu_image_processor/`
- `frameworks/native/avcodec/pre_processing/fast_kits_interface/`
- `frameworks/native/avcodec/pre_processing/frame_drop/`
- `frameworks/native/capi/avcodec/preprocessor*.cpp`
- `services/services/codec/server/video/codec_server.*`
- `services/media_engine/filters/decoder_surface_filter.*`（管线 暂未归类，Part 1只实现 Codec 边界）

## 约束

预处理和后处理必须保持 PTS、EOS、Buffer 所有权和 Stop/Flush/Reset 语义；不得把媒体管线通用后处理实现默认归入Part 1。后端专用转换必须通过公共参数和回调契约接入。
