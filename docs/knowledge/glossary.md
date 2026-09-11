# 术语表

> 只记录本仓库中具有特定语义、容易混淆或需要索引的术语。

## av_codec
OpenHarmony Standard 系统媒体服务组件，提供 Codec、CodecList、Source、Demuxer、Muxer 等原子能力。实体范围见 [部件总览](entities/av-codec-component.md)。

## AVCodec Kit / C API
面向应用和 Native 调用者的 C 接口集合，头文件位于 `interfaces/kits/c/`，包括 `native_media_acodec`、`native_media_vdec`、`native_media_venc`、`native_media_avsource`、`native_media_avdemuxer` 和 `native_media_avmuxer` 等。

## Inner API
面向系统内部模块的 C++ 接口，位于 `interfaces/inner_api/native/`，由 Frameworks、服务和媒体引擎使用，不等同于应用侧 C API。

## Codec
编解码能力对象，负责音视频编码或解码；本仓库按音频/视频以及硬件/软件后端组织。详见 [视频编解码框架](entities/video-codec-framework.md) 和 [音频编解码框架](entities/audio-codec-framework.md)。

## CodecList / Capability
CodecList 是能力查询对象，Capability 是描述 Codec 名称、MIME、分辨率、帧率、采样率、Profile 等能力的结果或适配对象。详见 [能力查询](entities/capability-query.md)。

## Source
媒体数据输入抽象，统一文件、FD、DataStream 和 HTTP/HLS/DASH 等数据来源。

## Demuxer / 解封装
从媒体容器中识别轨道、元数据和样本的组件；输出的压缩样本可以送入 Decoder。

## Muxer / 封装
将 Encoder 产生的压缩样本按轨道组织并写入 MP4、FLV 等媒体容器。

## Media Engine
将 Source、Demuxer、Codec、Muxer、Sink 封装成 Filter/Module 并连接成媒体处理管线的集成层。

## AVBuffer
音视频样本和 Codec 输入输出使用的缓冲区抽象，关联时间戳、大小、flag、内存和所有权。

## Surface 模式
视频 Codec 通过图形 Surface/SurfaceBuffer 作为输入或输出的工作模式，与普通 Buffer 模式具有不同的资源和回调约束。

## SA / System Ability
OpenHarmony 系统能力服务机制。本组件通过 `av_codec_service` 注册 SA ID 3011。

## IPC Proxy/Stub
OHOS IPC 的客户端代理和服务端存根。Proxy 发起远程调用，Stub 解包后调用服务实现；不可使用共享裸指针替代。

## Codec HDI
硬件设备接口抽象，屏蔽芯片 Codec 驱动差异，为服务层提供硬件编解码能力。

## DRM / CENC
DRM 用于受保护媒体的密钥会话和解密；CENC 是容器/样本中的通用加密信息。实现和边界见 [DRM 与 DFX](entities/drm-dfx.md)。

## DFX
Diagnostics, Fault and eXperience，指日志、Trace、HiSysEvent、HiCollie、Dump、统计和相关资源诊断能力。

## Feature
`config.gni` 中控制目标、后端、API、测试和可选能力的 GN 参数，例如 `av_codec_support_demuxer`、`av_codec_support_drm`。

## EOS
End Of Stream，流结束标记，可由 `NotifyEos` 或 Buffer flag 表达；EOS 后的输入和清理必须遵循对应 API 契约。
