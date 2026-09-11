# av_codec 部件总览

## 实体概念

| 子维度 | 内容 |
|---|---|
| 实体名称 | av_codec（OpenHarmony Multimedia Codec Component） |
| 实体定义 | 为 OpenHarmony Standard 系统提供音视频 Codec、媒体封装/解封装、数据输入和能力查询的媒体服务组件。 |
| 核心特征 | C API 面向应用；C++/IPC/SA 面向系统内部；插件和 feature 支持多后端、多产品裁剪。 |
| 类型/分类 | 接口层、客户端层、服务层、媒体引擎层、插件/后端层、横切基础设施和测试层。 |

## 上下文边界

### 典型流程

```text
应用 C API
  -> Frameworks Native Client
  -> av_codec_client / IPC Proxy
  -> av_codec_service SA 3011
  -> Codec/CodecList/Media object service
  -> Media Engine / Plugin / Codec backend
```

### 异常处理路径

客户端调用失败时返回稳定错误状态；服务端、插件或硬件后端失败时由服务对象停止相关任务、回收 Buffer/Surface/句柄并通过回调或 IPC 返回错误。服务死亡由 DeathRecipient 触发客户端失效和重建路径。

## 规格与约束

- 目标系统是 OpenHarmony Standard；部件能力受产品配置和外部组件影响。
- 应用侧使用 C API，不应依赖内部 C++ 实现或具体插件库。
- 跨进程访问必须经 IPC；跨模块能力必须遵守接口、插件和 GN feature 契约。

## 知识关联

- 上层依赖：应用、Native 媒体框架、SAFwk、IPC。
- 下游依赖：Codec HDI、FFmpeg、audio framework、graphic surface、DRM framework。
- 平级关联：视频/音频 Codec、CodecList、Source、Demuxer、Muxer、Media Engine、DFX。

## 代码与符号

| 内容 | 路径/符号 |
|---|---|
| 部件构建入口 | `BUILD.gn:av_codec_packages` |
| 部件描述 | `bundle.json` |
| C API | `interfaces/kits/c/` |
| 内部 API | `interfaces/inner_api/native/` |
| 服务入口 | `services/services:av_codec_service` |
| SA 配置 | `services/etc/sa_profile.json` |
