# 业务背景

## 应用定位

### 核心职责

`av_codec` 负责为 OpenHarmony Standard 系统提供音视频编解码、媒体文件封装/解封装、媒体数据输入和编解码能力查询，为应用、媒体框架和系统服务提供可复用的原子媒体能力。

### 核心价值

- 通过统一 C API 屏蔽不同硬件和软件编解码后端的差异。
- 通过 Source、Demuxer、Muxer 和 Codec 的组合支持播放、录制、转码和媒体文件处理。
- 通过 CodecList 和 Capability 让上层在运行前发现实际可用能力。
- 通过插件、feature 和产品配置支持多芯片、多后端和可裁剪部署。

### 职责边界（本应用不负责）

- 不负责播放器/录音器的完整业务编排、UI 或应用状态管理。
- 不承诺所有产品都具备所有 codec、DRM、网络协议或硬件能力。
- 不替代底层 Codec HDI、FFmpeg、audio framework、graphic framework 或 DRM framework。
- 不负责应用侧媒体权限申请和业务资源生命周期；组件只执行自身接口和服务边界内的校验。

## 系统上下文

### 外部系统

- **应用和 Native 媒体调用者**：通过 C API 创建 Codec、Source、Demuxer、Muxer 并消费回调/样本。
- **OpenHarmony 媒体基础设施**：提供 AVBuffer、Meta、Format、Plugin、Filter、任务和时间相关抽象。
- **SAFwk/Samgr/IPC**：承载 `av_codec_service` 和客户端代理之间的跨进程调用。
- **Codec HDI/硬件驱动**：提供硬件编解码能力和 Surface/Buffer 交互。
- **FFmpeg 与第三方媒体库**：提供软件 codec、容器解析、封装和音频格式能力。
- **audio_framework/graphic_surface**：承载音频输出、图形 Surface 和视频显示路径。
- **DRM framework**：提供 KeySession 和媒体解密相关能力。
- **DFX 系统服务**：接收日志、Trace、HiSysEvent、Dump 和性能统计。

### 交互上下文

```plantuml
@startuml
left to right direction
actor App as app
rectangle "av_codec" as av {
  rectangle "C API / Inner API" as api
  rectangle "IPC + SA 3011" as ipc
  rectangle "Codec / CodecList" as codec
  rectangle "Source / Demuxer / Muxer" as io
  rectangle "Media Engine / Plugins" as engine
}
rectangle "Codec HDI / Hardware" as hdi
rectangle "FFmpeg / Third-party Media Libraries" as ffmpeg
rectangle "Audio / Graphic Framework" as media
rectangle "DRM Framework" as drm
rectangle "DFX Services" as dfx
app --> api : 创建、配置、提交数据
api --> ipc : Proxy/Stub
ipc --> codec
ipc --> io
codec --> hdi
codec --> ffmpeg
io --> engine
engine --> ffmpeg
codec --> media
io --> media
codec --> drm
av --> dfx : 日志/事件/Trace/Dump
@enduml
```

**交互说明**

| 交互路径 | 方向 | 交互内容 | 交互意图 |
|---|---|---|---|
| 应用 ↔ C API | 双向 | 创建对象、设置参数、回调、提交/读取 Buffer | 使用媒体原子能力 |
| 客户端 ↔ `av_codec_service` | 双向 | SA/IPC 方法、Parcel、回调和死亡通知 | 跨进程隔离和服务化 |
| 服务 → Codec 后端 | → | Codec 参数、AVBuffer、Surface、状态控制 | 执行软硬件编解码 |
| Source → Demuxer | → | 数据读取、Seek、流类型和样本 | 解析媒体资源 |
| Encoder → Muxer | → | 轨道描述和编码样本 | 生成媒体文件 |
| av_codec → DRM/DFX/音频/图形框架 | → | 解密、事件、音频输出、Surface | 集成系统能力 |
