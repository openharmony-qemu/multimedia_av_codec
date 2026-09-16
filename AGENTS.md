# AGENTS.md

This file provides guidance to AI agents when working with code in this repository. It applies to the repository root and all descendants unless a deeper agent instruction file provides more specific rules.

## 项目概述

`av_codec` 是 OpenHarmony Standard 系统中的媒体服务组件，向应用和上层媒体框架提供音视频编解码、媒体文件封装、解封装、媒体数据输入以及编解码能力查询等原子能力。组件以系统服务和媒体引擎为核心，通过 Native C API、内部 C++ API、IPC/SA 服务和插件机制连接上层调用者与软硬件媒体后端。

仓库知识按功能 Part 和 Block 组织，便于按模块加载相对独立的知识范围：

| Part/Block | 功能范围 | 关键代码范围 | 知识入口 |
|---|---|---|---|
| Part 1 | 视频编解码公共框架；Codec 内部视频前处理/后处理；SA/IPC 与实例管理；DFX 与资源治理；部件级构建与测试 | `frameworks/native/avcodec/`、`services/services/sa_avcodec/`、`services/services/codec/server/video/`、`services/dfx/`、`services/utils/`、`services/services/common/event_manager/` | `docs/knowledge/entities/part1/`、`docs/knowledge/technologies/part1/` |
| Part 2 | 音频编解码框架 | `services/services/codec/server/audio/`、`services/engine/codec/audio/`、音频 Codec 插件 | `docs/knowledge/entities/part2/`、`docs/knowledge/technologies/part2/` |
| Part 3 | 编解码能力查询；倍速播放；FCodec；H.264/AVC；ROI | `services/engine/codeclist/`、`services/services/codeclist/`、`services/engine/codec/video/fcodec/`、`services/engine/codec/video/avcencoder/` | `docs/knowledge/entities/part3/`、`docs/knowledge/technologies/part3/` |
| Part 4 | 软件 H.265/HEVC 编解码器 | `services/engine/codec/video/hevcdecoder/`、`services/engine/codec/video/hevc_decoder_loader.cpp` | `docs/knowledge/entities/part4/`、`docs/knowledge/technologies/part4/` |
| Part 5 | 硬件 HCodec | `services/engine/codec/video/hcodec/` | `docs/knowledge/entities/part5/`、`docs/knowledge/technologies/part5/` |
| Pending Block | Source、Demuxer、Muxer、媒体引擎与管线适配、媒体管线后处理与增强、DRM | `services/media_engine/`、`services/drm_decryptor/` | `docs/knowledge/entities/pending/`、`docs/knowledge/technologies/pending/` |

### 范围说明

- Part 1 的前处理/后处理特指视频 Codec 框架内部的编码图像预处理、编码帧丢弃、一入二出编码和解码色彩空间转换。
- `services/media_engine/` 中的通用媒体管线后处理与增强属于 Pending Block，不与 Codec 内部后处理混写。
- Part 3 的倍速播放文档只描述速度参数、解码策略和公共管线接口；Demuxer、Audio Sink、Video Sink、字幕和同步器的内部细节位于 Pending Block。
- DRM 当前只建立公共安全接口、代码地图和安全约束，具体内部实现位于 Pending Block。
- 具体能力始终以当前代码、产品配置、`config.gni` 和外部依赖为准。

## 技术栈

- **语言**：C++17 核心实现；C API 头文件和 ABI 面向 C 调用者。
- **构建系统**：GN + Ninja，使用 OpenHarmony `//build/ohos.gni`。
- **进程间通信**：OHOS IPC（`MessageParcel`、`IRemoteStub`、`IRemoteProxy`、DeathRecipient）和 System Ability。
- **服务框架**：SAFwk/Samgr；默认服务进程为 `av_codec_service`，SA ID 为 3011。
- **媒体基础设施**：`AVBuffer`、`Format`、`Meta`、Filter、Plugin、MediaSource、SampleQueue、Surface。
- **编解码后端**：硬件 Codec HDI、FFmpeg、OpenMAX，以及可选的 dav1d、libvpx、Opus、LAME、OpenCORE-AMR 等组件。
- **音频/图形**：`audio_framework`、Graphic Surface、EGL/OpenGL ES。
- **网络与安全**：curl、OpenSSL、DRM framework、CENC/媒体解密。
- **日志与诊断**：HiLog、HiTrace、HiSysEvent、HiCollie、HiDumper、HiAppEvent、API Metrics。
- **测试与加固**：`ohos_unittest`、模块测试、Fuzz、边界检查和 sanitizer 配置。

## 任务到代码路径

| 任务类型 | 首先检查的代码 | 重点关注项 |
|---|---|---|
| 视频 Codec API/生命周期 | `interfaces/kits/c/native_avcodec_video*`、`interfaces/inner_api/native/avcodec_video*`、`frameworks/native/avcodec/` | 前置条件、状态、回调、Buffer/Surface、错误码 |
| 视频 Codec 公共服务/IPC | `services/services/sa_avcodec/`、`services/services/codec/` | Parcel、实例、DeathRecipient、资源清理 |
| 音频 Codec | `interfaces/kits/c/native_avcodec_audio*`、`services/services/codec/server/audio/`、`services/engine/codec/audio/` | 音频 Format、采样率、声道、后端和 EOS |
| CodecList/能力 | `frameworks/native/avcodeclist/`、`services/engine/codeclist/`、`services/services/codeclist/` | 能力来源、feature 裁剪、动态库可用性 |
| 倍速/帧率/ROI | `services/services/codec/server/video/features/`、`services/services/common/adaptive_framerate_controller/`、`services/engine/codec/video/avcencoder/` | PTS、丢帧策略、参数范围、编码后端差异 |
| 软件 H.265 | `services/engine/codec/video/hevcdecoder/`、`hevc_decoder_loader.cpp` | 动态库符号、引用计数、卸载时机 |
| 硬件 Codec | `services/engine/codec/video/hcodec/` | HDI、Surface/DMA Buffer、Fence、超时和硬件资源 |
| Source/Demuxer/Muxer/HTTP Source/媒体管线 | `services/media_engine/`、`services/media_engine/plugins/` | Plugin 契约、网络协议、队列、Seek、样本和停止路径 |
| DRM/安全 | `services/drm_decryptor/`、`interfaces/inner_api/native/drm_i_*` | 权限、KeySession、CENC、密钥和安全输出 |
| DFX/资源 | `services/dfx/`、`services/utils/`、`services/services/common/event_manager/` | 日志脱敏、事件、Dump、超时、实例资源 |
| 构建/测试 | `BUILD.gn`、`config.gni`、`bundle.json`、`test/BUILD.gn` | 条件编译、依赖、聚合目标和测试矩阵 |

## 指令作用域与优先级

本文件适用于仓库根目录及其下的全仓知识、构建和验证范围。进入其他子目录时，应根据目标目录实际存在的局部规则判断是否有额外约束；本文件不对其他目录的局部规则作内容假设。

如果引用的文档、命令或路径在当前仓库不存在，必须以实际仓库内容为准，并在最终报告中说明不一致；不得通过修改非授权文件来掩盖失效引用。

## 知识库使用规范

项目知识库位于 `docs/knowledge/`，按照“全仓概要 → Part/Block 入口 → 具体实体或技术机制”加载。

### 启动时加载

- `glossary.md`：术语、缩写和导航入口。
- `business-context.md`：部件定位、系统上下文和范围边界。
- `architecture.md`：全局分层、模块关系和数据流。
- `module-map.md`：Part/Block 地图和路径索引。

### 按任务和术语加载

| 任务或术语 | 必读知识 | 额外事实来源 |
|---|---|---|
| API、ABI、错误码、生命周期 | `docs/knowledge/coding-standards.md`、对应 Part/Block 实体文档 | `interfaces/kits/c/`、`interfaces/inner_api/native/` |
| IPC、SA、权限、服务死亡 | `docs/knowledge/technologies/part1/sa-ipc-instance.md` | `services/services/*/ipc/`、`services/etc/` |
| Buffer、Surface、回调、并发 | `docs/knowledge/technologies/buffer-lifecycle.md` | `AVBuffer`、`CodecServer`、对应后端代码 |
| Codec 后端、Plugin、动态库 | `docs/knowledge/technologies/plugin-backend.md`、对应 Part/Block 技术文档 | `interfaces/plugin/`、对应 `BUILD.gn` |
| DRM、密钥、CENC、安全输出 | `docs/knowledge/entities/drm-dfx.md`、`docs/knowledge/entities/pending/README.md` | `services/drm_decryptor/`、DRM 接口头文件 |
| DFX、资源、超时、统计 | `docs/knowledge/entities/part1/dfx-resource.md` | `services/dfx/`、`services/utils/`、事件管理器 |
| Source、Demuxer、Muxer、媒体管线 | `docs/knowledge/entities/pending/README.md`、`docs/knowledge/technologies/pending/media-pipeline-boundary.md` | `services/media_engine/` |
| 构建、feature、依赖、测试 | `docs/knowledge/technologies/gn-feature-build.md`、`docs/knowledge/technologies/test-verification.md` | `BUILD.gn`、`config.gni`、`bundle.json`、`test/BUILD.gn` |

### 按 Part/Block 加载

1. 根据任务路径、目标名和需求描述确定对应 Part 或 Pending Block。
2. 先读取对应目录的 `README.md`，再按需读取该目录下的实体和技术文档。
3. 需要跨模块分析时，只读取相关公共接口、输入输出、依赖和生命周期说明。
4. Source、Demuxer、Muxer、HTTP Source、媒体管线、管线后处理与增强、DRM 统一从 Pending Block 开始查询。
5. 最终以当前源代码、头文件、`BUILD.gn`、`config.gni` 和 `bundle.json` 为事实依据；知识库与代码不一致时，以代码为准。
6. 新增知识必须写明关键路径、目标名、类名或方法名，避免只根据目录名称推断行为。

## 知识索引

| 场景 | 首先阅读 | 重点入口 |
|---|---|---|
| 全仓定位与模块地图 | `docs/knowledge/module-map.md` | Part 1~5、Pending Block |
| 部件定位与外部依赖 | `docs/knowledge/business-context.md` | `README_zh.md`、`bundle.json` |
| 全局架构与数据流 | `docs/knowledge/architecture.md` | `interfaces/`、`frameworks/`、`services/` |
| Part 1 | `docs/knowledge/entities/part1/README.md` | 视频公共框架、SA/IPC、DFX、构建测试 |
| Part 2 | `docs/knowledge/entities/part2/README.md` | 音频编解码 |
| Part 3 | `docs/knowledge/entities/part3/README.md` | 能力查询、倍速、FCodec、H.264、ROI |
| Part 4 | `docs/knowledge/entities/part4/README.md` | 软件 H.265 |
| Part 5 | `docs/knowledge/entities/part5/README.md` | HCodec |
| Pending Block | `docs/knowledge/entities/pending/README.md` | Source、Demuxer、Muxer、HTTP Source、媒体管线、DRM |
| 编码规范 | `docs/knowledge/coding-standards.md` | API 头文件和服务实现 |
| 构建与测试机制 | `docs/knowledge/technologies/part1/build-test-governance.md` | 部件级入口和验证目标 |

## 构建与验证

### 部件级构建与测试（build.sh）

在 OpenHarmony 根目录执行。该方式适用于已知目标产品、需要按产品名或 CPU 架构构建部件的场景：

```bash
# 32 位 ARM 产品构建
./build.sh --product-name <product_name> --ccache --build-target av_codec

# 64 位 ARM 产品构建
./build.sh --product-name <product_name> --ccache --target-cpu arm64 --build-target av_codec

# 编译单个测试用例：与下方 hb 单仓示例使用同一 GN target
./build.sh --product-name <product_name> --ccache \
  --build-target //foundation/multimedia/av_codec/test/unittest/video_test/vcodec_framework_test:videoenc_stable_unit_test

# 编译 64 位 ARM 的同一测试用例
./build.sh --product-name <product_name> --ccache --target-cpu arm64 \
  --build-target //foundation/multimedia/av_codec/test/unittest/video_test/vcodec_framework_test:videoenc_stable_unit_test
```

`<product_name>` 替换为实际产品名，例如 `rk3568`。当任务或产品环境已规定使用 `build.sh` 时，优先采用该方式；编译测试时，`--build-target` 使用 `path:target` 格式。

### 单仓编译与测试

以下 `hb` 命令均在 OpenHarmony 根目录执行，构建变体固定为 `standard`。`-i` 会执行预下载后再编译；已完成依赖预下载时，可改用 `--skip-download` 跳过预下载。

```bash
# 编译 av_codec 单仓：预下载并编译
hb build av_codec -i --variant standard

# 编译 av_codec 单仓：跳过预下载直接编译
hb build av_codec --skip-download --variant standard

# 编译 av_codec 测试用例：预下载并编译测试目标
hb build av_codec -t --variant standard

# 编译 av_codec 测试用例：跳过预下载直接编译测试目标
hb build av_codec -t --skip-download --variant standard
```

### 编译单个测试用例

使用 `--build-target <path>:<target>` 指定单个测试目标；目标格式为 GN 路径加 target 名称。示例：

```bash
# 预下载并编译 videoenc_stable_unit_test
hb build av_codec -t \
  --build-target //foundation/multimedia/av_codec/test/unittest/video_test/vcodec_framework_test:videoenc_stable_unit_test \
  --variant standard

# 跳过预下载并编译同一测试用例
hb build av_codec -t --skip-download \
  --build-target //foundation/multimedia/av_codec/test/unittest/video_test/vcodec_framework_test:videoenc_stable_unit_test \
  --variant standard
```

### 最小验证命令

按改动范围选择构建或测试目标；以下命令均在 OpenHarmony 根目录执行：

```bash
# 部件编译
hb build av_codec -i --variant standard

# 聚合测试编译
hb build av_codec -t --variant standard

# HTTP Source 专项测试编译
hb build av_codec -t \
  --build-target //foundation/multimedia/av_codec/test:http_source_unit_test \
  --variant standard
hb build av_codec -t \
  --build-target //foundation/multimedia/av_codec/test:http_source_fuzz_test \
  --variant standard
```

已完成预下载时，在以上命令中加入 `--skip-download`；不得把未执行的构建或测试描述为通过。

### 主要构建目标

| 类型 | 目标或路径 |
|---|---|
| 总入口 | `//foundation/multimedia/av_codec:av_codec_packages` |
| C API | `interfaces/kits/c:capi_packages` 及 `native_media_*` |
| 内部客户端 | `interfaces/inner_api/native:av_codec_client` |
| 服务 | `services/services:av_codec_service` |
| 引擎 | `services/engine:av_codec_engine_package` |
| 媒体引擎 | `services/media_engine:av_codec_media_engine_package` |
| DFX | `services/dfx:av_codec_service_dfx` |
| 单元测试 | `test:av_codec_unit_test` |
| 模块测试 | `test:av_codec_module_test` |
| Fuzz | `test:av_codec_fuzz_test` |

### 验证原则

- 接口、生命周期或 IPC 改动：构建部件并运行相关 Codec、CAPI、服务和服务死亡场景测试。
- Codec 后端改动：运行对应 Part 的单测、模块测试和 Fuzz。
- Source/Demuxer/Muxer/媒体管线改动：运行对应媒体引擎测试，并确认公共插件契约。
- 解析器、边界和安全改动：补充异常输入、Fuzz、sanitizer 或设备验证。
- 仅文档改动：至少执行 `git diff --check`、Markdown 相对链接检查，并确认引用路径存在。

### 最小静态检查

在仓库目录执行文档和范围检查：

```bash
git diff --check -- AGENTS.md docs
find docs/knowledge -type f -name "*.md" -print | sort
find . -type f \( -name "AGENTS.md" -o -name "CLAUDE.md" -o -name "GEMINI.md" -o -name "CODEX.md" \) -print | sort
```

Markdown 相对链接、引用路径和 instruction 作用域检查不能用“文件存在”替代：发现链接或命令无法执行时，按“验证无法执行时”的规则报告。

## 完成定义与最终报告

### 完成定义

代码任务只有同时满足以下条件才可视为完成：

1. 修改范围符合用户要求，未改变未授权文件；
2. 已执行与改动范围匹配的最小构建或静态检查；
3. 已执行与风险匹配的单元测试、模块测试、Fuzz、sanitizer 或设备验证；
4. `git diff --check` 通过，未引入调试文件、构建产物、凭据或完整媒体样本；
5. 公开 API、IPC、插件、feature、权限、硬件后端和资源生命周期改动完成影响检查；
6. 所有失败、跳过或无法执行的验证均已记录。

仅文档任务还必须满足：

- Markdown 相对链接全部有效；
- 引用的代码路径、类名、方法名和 GN target 存在，或明确标注为历史/待补充；
- 文档中的模块范围、事实来源和未验证项清晰可追溯。

### 验证无法执行时

如果无法执行完整构建、设备测试、网络测试或 Fuzz，不能将任务标记为全部通过。最终报告必须说明未执行命令、阻塞原因、已完成的替代检查和剩余风险；需要区分环境失败、依赖缺失和代码失败。

### 最终响应要求

最终响应必须列出：

- 修改文件和每项修改目的；
- 执行的验证命令及结果；
- 未执行的验证、原因和剩余风险；
- 涉及公开 API、IPC、权限、插件 ABI、硬件后端或跨模块边界时的影响范围；
- 不得只写“已完成”或“测试通过”。

## 项目宪法

1. **模块边界优先**：每篇知识只描述所属 Part/Block 的范围和公共接口，不混入其他模块的内部实现。
2. **IPC 是进程边界**：跨进程调用必须使用既有 IPC Proxy/Stub、Parcel 和服务入口，严禁共享裸指针、引用或绕过服务端状态。
3. **公开接口契约优先**：生命周期、回调、错误码、Buffer flag 和线程语义以 C API、Inner API 与 IPC 契约为准。
4. **安全不可绕过**：必须执行权限、令牌、参数长度、句柄、索引、整数范围、文件/网络输入和 DRM 资源校验。
5. **能力由配置决定**：必须尊重 `config.gni`、产品配置和外部依赖，不将条件能力写成无条件保证。
6. **Buffer 所有权明确**：输入、输出、Surface、AVBuffer 的生产者、消费者、释放时机和异步回调生命周期必须清晰。
7. **插件契约稳定**：插件必须遵循 `interfaces/plugin/` 的类型、版本、生命周期和注册约定。
8. **并发可证明**：停止、Flush、Reset、Release 和服务死亡必须与任务线程、队列、回调建立明确同步关系。
9. **DFX 不泄密不扰动**：日志和事件应可诊断、可限量、可脱敏，不得输出密钥、凭据或大块媒体数据。
10. **修改与验证匹配**：代码改动必须有对应构建/测试证据；知识库改动必须验证链接、路径和事实来源。

## 局部指令与高风险操作

进入或修改任意子目录前，必须从仓库根到目标目录逐级查找 `AGENTS.md`、`CLAUDE.md`、`GEMINI.md`、`CODEX.md` 及其他 agent instruction 文件。路径更深的文件只对其目录树生效，并优先于上层文件；不能假设只存在根目录指令。

当前仓库已发现的局部指令：


如果局部指令中的路径、知识文档或命令不存在，必须以当前仓库实际内容为准，并在最终报告中指出该不一致；不得为了满足失效引用而修改非授权文件。

### 修改前检查

修改以下内容前，必须先阅读对应源文件和现有调用方，并检查相关构建目标与测试：

- `interfaces/kits/c/`：公开函数、枚举、结构体、错误码、符号导出和 ABI；
- `interfaces/inner_api/native/`：内部接口、生命周期、回调、Format/Meta 和 Buffer 契约；
- `services/services/*/ipc/`：InterfaceCode、MessageParcel 序列化、Proxy/Stub、权限和 DeathRecipient；
- `services/etc/`：SA、进程、权限、启动和按需回收配置；
- `config.gni`、`bundle.json` 和公共 GN 聚合目标：feature、依赖、安装产物和产品裁剪；
- `services/drm_decryptor/`、Surface、AVBuffer、跨线程回调和动态库加载路径：安全、资源所有权和兼容性。

公开 API、IPC 协议、SA 配置、权限、DRM、插件 ABI、硬件 HDI、持久化/安装配置或生成文件相关变更，必须在变更说明中列出兼容性影响、调用方影响和验证结果。不能把生成文件当作唯一事实来源；若发现生成文件或自动产物，应先定位其源文件和生成流程。涉及公开 ABI、IPC 序列化、权限/Token、DRM、硬件 HDI 或协议兼容性时，若无法确认兼容性，必须暂停修改并请求明确确认。

### 禁止操作

- 禁止执行未获明确要求的破坏性操作，例如 `git reset --hard`、覆盖用户已有修改、批量删除文件或清空构建目录。
- 禁止将构建产物、临时文件、凭据、密钥或完整媒体样本提交到仓库。
- 禁止为了通过构建而删除测试、关闭安全检查、绕过权限校验或无条件打开 feature。

## 完成定义与最终报告

### 完成定义

代码任务至少满足：

1. 修改范围符合用户要求，未改变未授权文件；
2. 已执行与改动范围匹配的最小构建或静态检查；
3. 已执行与风险匹配的单元测试、模块测试、Fuzz、sanitizer 或设备验证；
4. `git diff --check` 通过，且没有引入未说明的调试文件、构建产物或凭据；
5. 公开 API、IPC、插件、feature 和资源生命周期改动均完成影响检查；
6. 所有失败、跳过或无法执行的验证均已明确记录。

仅文档任务至少满足：

1. Markdown 相对链接全部有效；
2. 引用的代码路径、类名、方法名和 GN target 存在或明确标注为历史/待确认；
3. `git diff --check` 通过；
4. 未修改代码、构建配置或未授权文档；
5. 文档范围、事实依据和未验证项清晰可追溯。

### 验证失败或无法执行时

如果无法执行完整构建、设备测试或某个特定测试，不能将任务标记为全部通过。必须记录未执行命令、阻塞原因、已执行的替代检查和剩余风险；若失败由环境、缺失产品或外部依赖导致，应区分环境失败与代码失败。

### 最终响应要求

最终响应必须简要列出：

- 修改的文件和每项修改目的；
- 执行的验证命令及结果；
- 未执行的验证、原因和剩余风险；
- 若涉及公共 API、IPC、权限、插件 ABI、硬件后端或跨模块边界，说明影响范围；
- 不得只写“已完成”或“测试通过”。
