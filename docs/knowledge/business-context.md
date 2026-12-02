# 业务背景

## 应用定位

`av_codec` 为 OpenHarmony Standard 系统提供音视频编解码、媒体文件封装/解封装、媒体数据输入和 Codec 能力查询等原子媒体能力。上层通过 Native C API 使用能力，内部通过 C++ API、IPC/SA、媒体引擎和插件接入具体实现。

## 功能范围

- Part 1：视频 Codec 公共框架、Codec 内部视频前后处理、SA/IPC、实例、DFX、资源和部件级构建/测试。
- Part 2：音频 Codec 框架。
- Part 3：CodecList/Capability、倍速播放、FCodec、H.264/AVC 和 ROI。
- Part 4：软件 H.265/HEVC。
- Part 5：硬件 HCodec。
- Pending Block：Source、Demuxer、Muxer、Media Engine/管线适配、管线后处理/增强和 DRM。

## 职责边界

- 不负责播放器/录音器的完整业务编排、UI 和应用状态管理。
- 不保证所有产品具备所有 Codec、DRM、网络协议或硬件能力。
- 不替代 Codec HDI、FFmpeg、audio framework、graphic framework 或 DRM framework。
- 不把 Pending Block 内的具体实现假定为某个 Part 的内部功能。

## 外部系统

- 应用和 Native 媒体调用者：使用 C API 创建和控制媒体对象。
- SAFwk/Samgr/IPC：提供 `av_codec_service` 和 SA 3011。
- Media Foundation：提供 AVBuffer、Meta、Format、Plugin、Filter 等基础抽象。
- Codec HDI/硬件驱动：提供硬件 HCodec。
- FFmpeg 和第三方媒体库：提供软件 Codec、容器和格式能力。
- Audio/Graphic/DRM/DFX 系统服务：提供音频输出、Surface、解密和诊断能力。

## 交互上下文

```text
应用 C API / 内部 C++ API
        |
        v
Part 1：SA/IPC/实例和视频公共框架
        |
  +-----+------+--------+---------+
  |            |        |         |
Part 1       Part 2   Part 3    Part 4/5
视频公共     音频     能力/倍速 软件H265/
框架         编解码   /FCodec  HCodec
                         |
                    Pending Block
           Source/Demuxer/Muxer/媒体管线/DRM
```
