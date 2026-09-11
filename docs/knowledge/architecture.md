# 架构设计及约束

## 架构设计

### 设计原则

| 原则 | 描述 | 理由 |
|---|---|---|
| 接口与实现分层 | C API、Inner API、客户端、IPC、服务端、引擎后端分层演进 | 保持应用 ABI 稳定并隔离进程/后端差异 |
| 原子能力组合 | Codec、Source、Demuxer、Muxer、Sink 通过媒体引擎和插件组合 | 同一能力可复用于播放、录制和转码 |
| 后端可替换 | 通过 CodecBase、loader、Plugin API 对接硬件、FFmpeg 和专用实现 | 支持不同产品和芯片的能力裁剪 |
| 配置驱动 | 由 `config.gni`、`bundle.json` 和外部组件决定 feature | 避免在不具备依赖时编译或暴露不可用能力 |
| 服务化隔离 | 主要实例由 `av_codec_service` 通过 SA/IPC 提供 | 隔离媒体处理风险并统一管理资源 |

### 逻辑架构

```plantuml
@startuml
skinparam componentStyle rectangle
left to right direction
package "调用与接口层" {
  [Native C API]
  [Inner C++ API]
  [Frameworks Native Client]
}
package "服务与边界层" {
  [SA 3011 / IPC]
  [Codec Service]
  [CodecList Service]
}
package "媒体能力层" {
  [视频编解码]
  [音频编解码]
  [Source]
  [Demuxer]
  [Muxer]
  [Media Engine Filters]
}
package "实现与后端层" {
  [CodecBase / Loader]
  [Hardware Codec HDI]
  [FFmpeg / Format Plugins]
  [HTTP HLS DASH Source]
}
package "横切能力" {
  [DRM]
  [DFX / Resource]
  [Buffer / Surface / Task]
}
[Native C API] --> [Frameworks Native Client]
[Inner C++ API] --> [Frameworks Native Client]
[Frameworks Native Client] --> [SA 3011 / IPC]
[SA 3011 / IPC] --> [Codec Service]
[SA 3011 / IPC] --> [CodecList Service]
[Codec Service] --> [视频编解码]
[Codec Service] --> [音频编解码]
[CodecList Service] --> [CodecBase / Loader]
[视频编解码] --> [CodecBase / Loader]
[音频编解码] --> [CodecBase / Loader]
[Source] --> [HTTP HLS DASH Source]
[Demuxer] --> [FFmpeg / Format Plugins]
[Muxer] --> [FFmpeg / Format Plugins]
[CodecBase / Loader] --> [Hardware Codec HDI]
[CodecBase / Loader] --> [FFmpeg / Format Plugins]
[视频编解码] --> [Buffer / Surface / Task]
[音频编解码] --> [Buffer / Surface / Task]
[Source] --> [Buffer / Surface / Task]
[Demuxer] --> [Buffer / Surface / Task]
[Muxer] --> [Buffer / Surface / Task]
[Codec Service] --> [DRM]
[Codec Service] --> [DFX / Resource]
[Media Engine Filters] --> [视频编解码]
[Media Engine Filters] --> [音频编解码]
[Media Engine Filters] --> [Source]
[Media Engine Filters] --> [Demuxer]
[Media Engine Filters] --> [Muxer]
@enduml
```

### 模块职责

| 模块 | 类型 | 模块职责 | 关键路径 |
|---|---|---|---|
| Native C API | 接口 | 面向应用暴露 Codec、Source、Demuxer、Muxer、Capability API | `interfaces/kits/c/` |
| Inner API/Client | 接口/客户端 | 定义内部对象和跨进程客户端实现 | `interfaces/inner_api/native/`、`frameworks/native/` |
| SA/IPC | 服务边界 | 服务注册、Proxy/Stub、回调和死亡处理 | `services/services/sa_avcodec/` |
| 视频编解码 | 业务能力 | 视频 Codec 生命周期、Buffer/Surface、后端选择 | `services/services/codec/server/video/` |
| 音频编解码 | 业务能力 | 音频 Codec 生命周期、音频格式及后端适配 | `services/services/codec/server/audio/` |
| CodecList | 业务能力 | Codec 和格式能力查询 | `services/services/codeclist/`、`services/engine/codeclist/` |
| Source | 媒体输入 | 提供本地、应用和网络媒体数据 | `services/media_engine/plugins/source/` |
| Demuxer | 媒体解析 | 解析容器并输出轨道/样本 | `services/media_engine/modules/demuxer/`、`plugins/demuxer/` |
| Muxer | 媒体输出 | 将轨道和编码样本写入容器 | `services/media_engine/modules/muxer/`、`plugins/ffmpeg_adapter/muxer/` |
| Media Engine | 管线适配 | 连接 Filter、Module、Plugin 和媒体对象 | `services/media_engine/` |
| DRM | 横切安全能力 | 配置解密、传递 CENC 和安全视频路径 | `services/drm_decryptor/` |
| DFX/资源 | 横切基础设施 | 日志、事件、Trace、Dump、任务和资源治理 | `services/dfx/`、`services/utils/` |

### 技术选型

| 类别 | 技术选型 | 说明 |
|---|---|---|
| API | C API + C++ Inner API | C API 面向应用稳定性，C++ API 服务内部和媒体引擎使用 |
| IPC | OHOS IPC + System Ability | 通过 Parcel 传递参数和回调，服务注册为 SA 3011 |
| 编解码 | Codec HDI、FFmpeg、专用插件 | 按产品、格式和 feature 选择后端 |
| 媒体抽象 | AVBuffer、Format、Meta、Plugin、Filter | 统一样本、参数、插件和管线接口 |
| 构建 | GN + Ninja | 通过 `BUILD.gn` 和 `config.gni` 控制目标和裁剪 |
| 诊断 | HiLog、HiSysEvent、HiTrace、HiCollie | 覆盖运行日志、事件、跟踪和超时检测 |

### 基础设施

| 基础设施 | 功能说明 | 关键接口/符号 |
|---|---|---|
| AVBuffer/Surface | 传输音视频样本和图形缓冲区 | `AVBuffer`、`Surface`、`SurfaceBuffer` |
| Format/Meta | 承载编解码配置、输出格式和媒体元数据 | `Format`、`Meta` |
| Task/Queue | 异步读取、回调、Buffer 排队和停止协同 | `TaskThread`、`SampleQueue`、`BlockQueue` |
| Plugin | 解耦 Source、Demuxer、Muxer、Codec、Sink 实现 | `interfaces/plugin/` |
| DFX | 记录日志、事件、Trace、Dump 和超时 | `services/dfx/` |

### 非功能设计

#### 可测试性设计

| 场景 | 方案 |
|---|---|
| API/服务单测 | `test/unittest/` 按 Codec、媒体对象、Filter、服务拆分目标 |
| 格式和解析器异常 | 使用 module test、unit test 和 fuzz 覆盖畸形媒体输入 |
| 条件能力 | 测试目标受 `av_codec_support_test`、codec feature 和产品依赖控制 |
| 网络 Source | 为 HTTP Source 提供独立 unit/fuzz 聚合目标 |

#### 可靠性设计

| 场景 | 方案 |
|---|---|
| 服务死亡 | DeathRecipient、客户端失效状态和资源回收 |
| 后端失败 | CodecBase/Plugin 返回状态，服务端向客户端转发稳定错误 |
| Stop/Flush/Reset | 先停止新任务和回调，再清理队列、Buffer、Surface 和后端 |
| 异常输入 | IPC、文件、网络、容器和 Codec 参数做范围/长度校验 |

#### 性能设计

| 场景 | 方案 |
|---|---|
| 高频样本处理 | AVBuffer、队列、回调和 Surface 通路减少拷贝 |
| 硬件加速 | 通过 Codec HDI 和 Surface/Buffer 使用硬件后端 |
| 大文件/网络流 | Source 使用缓冲、下载、流控和协议专用管理 |
| 诊断开销 | 日志和事件分级、限量，避免在热路径输出大块数据 |

#### 内存设计

| 场景 | 方案 |
|---|---|
| 跨进程对象 | 使用 IPC 可序列化数据和远端句柄，不共享裸地址 |
| 异步对象 | `shared_ptr`/`weak_ptr`、任务停止和队列清空配合使用 |
| Surface/AVBuffer | 明确生产者、消费者和释放责任，避免重复释放和悬挂引用 |

#### 安全与隐私设计

| 场景 | 方案 |
|---|---|
| IPC 输入 | 校验 Token、权限、Parcel 长度、句柄、枚举和索引 |
| DRM 数据 | 解密模块隔离，避免在日志和普通路径暴露密钥或敏感信息 |
| 网络/文件输入 | 防止路径、协议、尺寸、整数溢出和解析器异常 |

## 架构约束

- **what**：跨进程访问必须经 Proxy/Stub 和 SA 服务；**why**：保持进程隔离、权限和生命周期统一；**how**：遵循 `services/services/*/ipc/` 的接口、Parcel 和 DeathRecipient 模式。
- **what**：Codec 生命周期由公开 API 和服务状态机共同约束；**why**：编解码后端包含异步任务、Buffer 和硬件资源；**how**：修改前核对对应头文件和 `CodecServer` 状态/清理路径。
- **what**：能力选择必须受 feature、Capability 和后端实际可用性约束；**why**：不同产品的芯片和三方依赖不同；**how**：同步检查 `config.gni`、GN 条件和 `CodecList`。
- **what**：媒体输入输出通过统一插件契约接入；**why**：避免上层绑定具体 FFmpeg/MPEG4/HTTP 实现；**how**：遵守 `interfaces/plugin/` 版本和生命周期接口。
