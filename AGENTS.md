# AGENTS.md

This file provides guidance to AI agents when working with code in this repository.

## 项目概述

`av_codec` 是 OpenHarmony Standard 系统中的媒体服务组件，向应用和上层媒体框架提供音视频编解码、媒体文件封装、解封装、媒体数据输入以及编解码能力查询等原子能力。组件以系统服务和媒体引擎为核心，通过 Native C API、内部 C++ API、IPC/SA 服务和插件机制连接上层调用者与软硬件媒体后端。

当前仓库可按以下业务模块理解：

1. **视频编解码框架**：视频编码/解码 API、服务端实例、AVBuffer/Surface 通路、硬件/软件 Codec 后端。
2. **音频编解码框架**：音频编码/解码 API、服务端实例、采样格式处理和 FFmpeg/专用音频插件。
3. **编解码能力查询**：CodecList、Capability、MIME/名称和格式能力查询。
4. **媒体数据源 Source**：文件、文件描述符、DataStream、HTTP/HLS/DASH 数据源。
5. **解封装 Demuxer**：容器识别、轨道管理、样本读取、Seek 和 SampleQueue。
6. **封装 Muxer**：轨道创建、样本写入以及 MP4/FLV 等容器输出。
7. **媒体引擎与管线适配**：Filter、MediaCodec、Sink、同步、PTS 和媒体模块。
8. **DRM 与安全媒体**：KeySession、CENC/解密、安全视频路径及硬件解码 DRM 接入。
9. **视频前处理/后处理与增强**：图像预处理、帧丢弃、Surface 处理、缩放、超分和流畅度能力。
10. **SA/IPC 与实例管理**：`av_codec_service`、SA 3011、Proxy/Stub、实例生命周期和服务死亡处理。
11. **DFX 与资源治理**：日志、Trace、HiSysEvent、HiCollie、Dump、统计、任务线程和资源管理。
12. **构建配置与测试**：GN feature、产品裁剪、组件依赖、单元测试、模块测试、Demo 和 Fuzz。

AVCodec Kit 以 C API 为主要应用侧接口；核心实现使用 C++17，公开 C API 头文件位于 `interfaces/kits/c/`。不要将某一个硬件或软件 Codec 实现视为整个 `av_codec` 的固定能力，最终能力由 `config.gni`、产品配置和外部依赖共同决定。

## 技术栈

- **语言**：C++17 核心实现；C API 头文件和 ABI 面向 C 调用者。
- **构建系统**：GN + Ninja，使用 OpenHarmony `//build/ohos.gni` 模板。
- **进程间通信**：OHOS IPC（`MessageParcel`、`IRemoteStub`、`IRemoteProxy`、DeathRecipient）和 System Ability。
- **服务框架**：SAFwk/Samgr；默认服务进程为 `av_codec_service`，SA ID 为 3011。
- **媒体基础设施**：`AVBuffer`、`Format`、`Meta`、Filter、Plugin、MediaSource、SampleQueue、Surface。
- **编解码后端**：硬件 Codec HDI、FFmpeg、OpenMAX，以及可选的 dav1d、libvpx、Opus、LAME、OpenCORE-AMR 等组件。
- **音频/图形**：`audio_framework`、Graphic Surface、EGL/OpenGL ES。
- **网络与安全**：curl、OpenSSL、DRM framework、CENC/媒体解密。
- **日志与诊断**：HiLog、HiTrace、HiSysEvent、HiCollie、HiDumper、HiAppEvent、API Metrics。
- **测试与加固**：`ohos_unittest`、模块测试、Fuzz、边界检查和 sanitizer 配置。

## 知识库使用规范

项目知识库位于 `docs/knowledge/`。`docs/knowledge-template/` 是模板目录，只作为格式参考，不作为运行时知识库入口。

### 启动时加载

- `glossary.md`：术语、缩写和文档入口。
- `business-context.md`：部件定位、上下文、外部依赖和边界。
- `architecture.md`：全局模块划分、数据流和架构约束。

### 按需加载

- 编写或审查代码：加载 `coding-standards.md`。
- 处理某个业务模块：从 `entities/` 加载对应实体文档。
- 处理 IPC、插件、Buffer、GN、测试等机制：从 `technologies/` 加载对应技术文档。
- 处理 HTTP/HLS/DASH：额外加载 `services/media_engine/plugins/source/http_source/AGENTS.md`。

### 查询流程

1. 遇到陌生术语，先查 `glossary.md`。
2. 若术语指向实体，按链接打开 `entities/` 对应文档。
3. 若问题是实现机制，再打开 `technologies/` 对应文档。
4. 最终以当前源代码、头文件、`BUILD.gn`、`config.gni` 和 `bundle.json` 为事实依据；知识库与代码不一致时，以代码为准并更新知识库。
5. 新增知识应写明关键路径、目标名、类名或方法名，避免只根据目录名推断行为。

## 知识索引

| 场景 | 首先阅读 | 重点入口 |
|---|---|---|
| 了解部件定位和边界 | `docs/knowledge/business-context.md` | `README_zh.md`、`bundle.json` |
| 了解模块关系和数据流 | `docs/knowledge/architecture.md` | `interfaces/`、`frameworks/`、`services/` |
| 查询术语 | `docs/knowledge/glossary.md` | CAPI、SA、Codec、Demuxer、Muxer、DRM |
| 编码前置规则 | `docs/knowledge/coding-standards.md` | API 头文件和服务实现 |
| 视频编解码 | `entities/video-codec-framework.md` | `services/services/codec/server/video/`、`services/engine/codec/video/` |
| 音频编解码 | `entities/audio-codec-framework.md` | `services/services/codec/server/audio/`、`services/media_engine/plugins/ffmpeg_adapter/audio_*` |
| 能力查询 | `entities/capability-query.md` | `services/services/codeclist/`、`services/engine/codeclist/` |
| Source/Demuxer/Muxer | `entities/media-io-framework.md` | `services/media_engine/modules/`、`plugins/` |
| DRM 和 DFX | `entities/drm-dfx.md` | `services/drm_decryptor/`、`services/dfx/` |
| IPC 与 SA | `technologies/ipc-system-ability.md` | `services/services/sa_avcodec/` |
| 插件与后端 | `technologies/plugin-backend.md` | `interfaces/plugin/`、`services/media_engine/plugins/` |
| Buffer 和生命周期 | `technologies/buffer-lifecycle.md` | `AVBuffer`、Codec API、`CodecServer` |
| GN 与 feature | `technologies/gn-feature-build.md` | `BUILD.gn`、`config.gni`、`bundle.json` |
| 测试和验证 | `technologies/test-verification.md` | `test/BUILD.gn`、`test/unittest/`、`test/fuzztest/` |

## 构建与验证

### 部件构建

在 OpenHarmony 根目录执行：

```bash
./build.sh --product-name <product_name> --ccache --build-target av_codec
./build.sh --product-name <product_name> --ccache --target-cpu arm64 --build-target av_codec
```

根目录 `BUILD.gn` 的 `av_codec_packages` 聚合客户端和服务。`bundle.json` 中的 framework group、service group 和 test group 进一步列出 CAPI、客户端、服务、媒体引擎和测试目标。

### 主要构建目标

| 类型 | 目标或路径 |
|---|---|
| 总入口 | `//foundation/multimedia/av_codec:av_codec_packages` |
| C API | `interfaces/kits/c:capi_packages` 及 `native_media_*` |
| 内部客户端 | `interfaces/inner_api/native:av_codec_client` |
| 服务 | `services/services:av_codec_service` |
| 引擎 | `services/engine:av_codec_engine_package` |
| 媒体引擎 | `services/media_engine:av_codec_media_engine_package` |
| 服务 DFX | `services/dfx:av_codec_service_dfx` |
| 单元测试 | `test:av_codec_unit_test` |
| 模块测试 | `test:av_codec_module_test` |
| Fuzz | `test:av_codec_fuzz_test` |

### 验证原则

- 接口/生命周期改动：构建部件并运行相关 Codec、CAPI、服务单测。
- Source/Demuxer/Muxer 改动：运行对应的 Source、Demuxer、Muxer 和媒体引擎测试。
- HTTP Source 改动：运行 `http_source_unit_test` 和相关 Fuzz 目标。
- 解析器、IPC、边界和安全改动：补充异常输入、Fuzz、sanitizer 或服务死亡场景验证。
- 仅文档改动：至少执行 `git diff --check`、Markdown 链接检查，并确认文档中的路径和目标存在。

## 项目宪法

1. **IPC 是进程边界**：跨进程调用必须使用既有 IPC Proxy/Stub、Parcel 和服务入口，严禁共享裸指针、引用或绕过服务端状态。
2. **公开接口契约优先**：生命周期顺序、前置条件、回调、错误码、Buffer flag 和线程语义以 `interfaces/kits/c/`、`interfaces/inner_api/native/` 为准。
3. **安全不可绕过**：必须执行权限、令牌、参数长度、句柄、索引、整数范围、文件/网络输入和 DRM 资源校验。
4. **能力由配置决定**：必须尊重 `config.gni`、产品 feature 和外部依赖；不可将条件能力写成无条件保证。
5. **Buffer 所有权明确**：输入、输出、Surface、AVBuffer 的生产者、消费者、释放时机和异步回调生命周期必须清晰。
6. **插件契约稳定**：插件必须遵循 `interfaces/plugin/` 的类型、版本、生命周期和注册约定，不得依赖未声明的具体插件实现。
7. **并发可证明**：停止、Flush、Reset、Release 和服务死亡必须与任务线程、队列、回调建立明确同步关系。
8. **DFX 不泄密不扰动**：日志和事件应可诊断、可限量、可脱敏，不得输出密钥、凭据或大块媒体数据。
9. **修改与验证匹配**：代码改动必须有对应构建/测试证据；知识库改动必须验证链接、路径和事实来源。
10. **只改授权范围**：本知识库任务只新增/维护 `AGENTS.md` 和 `docs/knowledge/`，不修改 `AGENTS-template.md`、`docs/knowledge-template/` 或任何业务代码文件。
