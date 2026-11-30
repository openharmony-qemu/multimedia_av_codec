# HttpSourcePlugin AGENTS.md

## 基本信息

本模块是 HarmonyOS 媒体引擎的 HTTP 网络数据源插件，为 Demuxer 提供 HTTP/HLS/DASH 协议的网络流数据读取能力。主要功能包括：
- 根据来源字节内容识别并路由协议类型，创建对应的 MediaDownloader
- 提供统一的 Read/Seek/码率切换接口，对上层 Demuxer 屏蔽协议差异
- 支持自适应码率切换（ABR），根据网络带宽动态选择最优画质
- 支持 HLS AES-128 加密分片解密和 DASH DRM 信息上报

## 架构及依赖

> 详细的架构设计及约束参见 [architecture.md](docs/knowledge/architecture.md)

### 核心架构

采用策略模式 + 装饰器模式的分层架构：

1. **插件入口层**：
- HttpSourcePlugin：继承 SourcePlugin，通过独立小数据嗅探判断协议类型，创建对应的 MediaDownloader

2. **监控层**：
- DownloadMonitor：装饰器，包装真实 MediaDownloader，透明添加重试和监控能力

3. **协议实现层**：
- HttpMediaDownloader：普通 HTTP/HTTPS 单文件流式下载
- HlsMediaDownloader：HLS 协议全流程（Playlist 解析、分片调度、AES 解密、码率切换）
- DashMediaDownloader：DASH 协议全流程（MPD 解析 、Period 切换、码率/轨切换）

4. **下载基础设施层**：
- Downloader：HTTP 请求执行器，管理 DownloadRequest 请求队列
- NetworkClient：网络客户端抽象（HttpCurlClient 封装 libcurl，AppClient 封装 MediaSourceLoader）

5. **工具层**：
- RingBuffer / CacheMediaChunkBuffer：双模式缓冲区
- AesDecryptor：AES-128-CBC 解密
- WriteBitrateCaculator：码率计算
- StreamProtocolSniffer：增量内容识别工具，参与内部路由
- StreamResourceParser：子资源解析

### 协议路由决策链

SetDownloaderBySource 先选择实际媒体资源，再独立嗅探其内容：

1. 网络 GET 或本地 FD 显式偏移预读，通常保留不超过 256B；长 XML 前缀最多 16KiB。
2. 识别 HLS、DASH 或 HTTP，并记录 HTTP 下的 FLV 特征。
3. 协调层统一计时并确定唯一终态；失败/超时/取消路径 ForceClose 释放探测请求、回调及缓冲，判型成功且未被中断时保留探测 Downloader（含活 RCP session），经 CancelCurrentRequest + TakeDownloader 移交给新建的协议下载器，成功才创建经 DownloadMonitor 装饰的协议下载器。dataReceive 主动返回 0 引发的 response=23 不覆盖已发布终态。
4. 配置回调、策略和媒体流信息，再由 Open() 从头正式下载。
5. IsHls、Seek 能力及 HLS 暂停/恢复使用实际识别类型，不再猜测 URL 后缀。

### 数据流

1. **HTTP 数据流**：libcurl → RxBodyData → SaveBodyData → DataSaveFunc → RingBuffer/CacheBuffer → HandleDownloadWaterLine 流控 → Read
2. **HLS 数据流**：libcurl → HlsSegmentManager::SaveData → (AES解密) → CacheBuffer → DownloadThrottle/Resume 流控 → Read
3. **DASH 数据流**：libcurl → DashSegmentDownloader::SaveData → RingBuffer → Read

## 目录结构

```
http_source/
├── http_source_plugin.h          # 插件入口头文件
├── http_source_plugin.cpp        # 插件入口实现（含协议路由逻辑）
├── http_source_plugin_stream_protocol_sniffer.h   # 协议嗅探器（独立工具）
├── http_source_plugin_stream_protocol_sniffer.cpp
├── http_source_plugin_stream_resource_parser.h    # 子资源解析器
├── http_source_plugin_stream_resource_parser.cpp
├── media_downloader.h            # MediaDownloader 抽象基类
├── BUILD.gn                      # 构建配置
├── libmedia_plugin_HttpSource.map # 符号导出控制
├── docs/
│   └── knowledge/                # 知识库
│       ├── glossary.md           # 术语表
│       ├── business-context.md   # 业务背景
│       ├── architecture.md       # 架构设计及约束
│       ├── coding-standards.md   # 编码铁律
│       ├── entities/             # 实体知识
│       │   ├── http-source-plugin.md
│       │   ├── media-downloader.md
│       │   ├── http-media-downloader.md
│       │   ├── hls-media-downloader.md
│       │   └── dash-media-downloader.md
│       └── technologies/         # 技术知识
│           ├── protocol-sniffing-and-routing.md
│           ├── hls-segment-management.md
│           ├── cache-buffer-management.md
│           ├── download-retry-and-monitor.md
│           ├── adaptive-bitrate-switching.md
│           └── dash-mpd-parsing.md
├── http/                         # HTTP 单文件下载实现
│   ├── http_media_downloader.h
│   └── http_media_downloader.cpp
├── hls/                          # HLS 协议实现
│   ├── hls_media_downloader.h
│   ├── hls_media_downloader.cpp
│   ├── hls_segment_manager.h
│   ├── hls_segment_manager.cpp
│   ├── hls_playlist_downloader.h
│   ├── hls_playlist_downloader.cpp
│   ├── m3u8.h                    # M3U8 数据模型
│   └── hls_tags.h                # HLS 标签解析
├── dash/                         # DASH 协议实现
│   ├── dash_media_downloader.h
│   ├── dash_media_downloader.cpp
│   ├── dash_mpd_downloader.h
│   ├── dash_mpd_downloader.cpp
│   ├── dash_segment_downloader.h
│   ├── dash_segment_downloader.cpp
│   ├── dash_common.h             # DASH 公共数据结构
│   ├── include/
│   │   ├── mpd_parser/           # MPD 解析器头文件
│   │   └── utils/                # DASH 工具头文件
│   └── mpd_parser/               # MPD 解析器实现
├── download/                     # 下载基础设施
│   ├── downloader.h              # HTTP 请求执行器
│   ├── downloader.cpp
│   ├── media_source_loading_request.h
│   ├── media_source_loading_request.cpp
│   ├── app_client.h              # AppClient（MediaSourceLoader 适配）
│   └── network_client/           # NetworkClient 抽象及实现
├── monitor/                      # 下载监控装饰器
│   ├── download_monitor.h
│   └── download_monitor.cpp
├── utils/                        # 工具集
│   ├── media_cached_buffer.h     # CacheMediaChunkBuffer 缓冲区
│   ├── aes_decryptor.h           # AES 解密器
│   ├── storage_usage_util.h      # 存储空间检测
│   ├── thread_safe_container.h   # 线程安全容器
│   └── write_bitrate_caculator.h # 码率计算器
├── base64/                       # Base64 编解码
└── xml/                          # XML 解析辅助
```

### 在哪查找

| 任务类型 | 关键文件 |
|----------|----------|
| 协议路由逻辑 | http_source_plugin.cpp（SetDownloaderBySource / IsDash / CheckIsM3U8Uri） |
| HTTP 下载/缓冲/Seek | http/http_media_downloader.cpp |
| HLS 分片调度/AES 解密 | hls/hls_segment_manager.cpp |
| HLS Playlist 解析 | hls/hls_playlist_downloader.cpp |
| DASH MPD 解析 | dash/mpd_parser/ |
| DASH 分片下载 | dash/dash_segment_downloader.cpp |
| DASH Period/码率切换 | dash/dash_media_downloader.cpp |
| 下载重试/监控/错误码映射 | monitor/download_monitor.cpp |
| HTTP 请求执行/请求队列 | download/downloader.cpp |
| 缓冲区实现（RingBuffer/CacheBuffer） | utils/media_cached_buffer.cpp |
| AES 解密 | utils/aes_decryptor.h |
| 构建配置/依赖 | BUILD.gn |
| 符号导出控制 | libmedia_plugin_HttpSource.map |

> **高频修改路径**：http_source_plugin.cpp（协议路由）、http/http_media_downloader.cpp（HTTP 下载逻辑）、hls/hls_segment_manager.cpp（HLS 分片调度）、monitor/download_monitor.cpp（下载监控重试）。修改这些文件时需格外谨慎，优先运行对应单元测试。

## 构建

本模块以动态库形式构建（media_plugin_HttpSource），由媒体引擎插件框架加载。

## 验证与构建

### 构建命令

```bash
# 单独构建本模块
./build.sh --product-name rk3568 --build-target media_plugin_HttpSource

# 全量构建（如需验证集成）
./build.sh --product-name rk3568
```

### 单元测试

单元测试位于 `av_codec/test/unittest/` 下，按组件覆盖：

| 测试文件 | 覆盖组件 |
|----------|----------|
| `http_source_test/http_source_plugin_unit_test.cpp` | HttpSourcePlugin 协议路由、SetSource、redirect |
| `http_source_test/http_source_plugin_unittest.cpp` | HttpSourcePlugin 补充测试 |
| `http_source_test/http_media_downloader_unit_test.cpp` | HttpMediaDownloader 双缓冲、Seek、码率切换 |
| `http_source_test/downloader_unit_test.cpp` | Downloader 请求队列、重试 |
| `http_source_test/media_cached_buffer_unit_test.cpp` | CacheMediaChunkBuffer 读写、LRU 淘汰、Fragment 管理 |
| `http_source_test/aes_decryptor_unit_test.cpp` | AesDecryptor AES-128-CBC 解密 |
| `http_source_test/app_client_unit_test.cpp` | AppClient MediaSourceLoader 适配 |
| `http_source_test/thread_safe_container_unit_test.cpp` | ThreadSafeContainer 线程安全 |
| `dash_mpd_downloader_unittest/` | DASH MPD 下载器 |
| `dash_mpd_util_unittest/` | DASH MPD 工具 |
| `dash_mpd_parser_unittest/` | DASH MPD 解析器 |
| `dash_media_downloader_unittest/` | DASH 媒体下载器 |

### 测试覆盖缺口

以下核心方法目前无覆盖测试，修改时需格外谨慎并手动验证：
- `SetDownloaderBySource`、`IsDash`、`CheckIsM3U8Uri` — 协议路由核心方法
- `DownloadMonitor` 的重试和错误码映射逻辑
- `HlsSegmentManager` 的分片调度和 AES 解密流水线

### 静态检查

```bash
# 编译告警检查（构建时自动执行）
./build.sh --product-name rk3568 --build-target media_plugin_HttpSource 2>&1 | grep -E "warning|error"

# C++ 代码规范检查（使用 cpp-code-review skill）
# 在 CodeAgentCLI 中执行 /cpp-code-review 对修改文件进行规范检查
```

### 符号导出兼容性检查

```bash
# 构建后检查导出符号是否与 .map 文件一致
nm -D out/rk3568/media_plugin_HttpSource.so | grep ' T ' | sort > /tmp/exported_symbols.txt
# 与 libmedia_plugin_HttpSource.map 中的导出列表对比，确认无新增/缺失符号
diff <(grep -oP '(?<=\s)\w+(?=\s*;)' libmedia_plugin_HttpSource.map | sort) /tmp/exported_symbols.txt
# 若修改了 .map 文件，必须确认下游消费者（媒体引擎插件框架）兼容
```

### 完成定义

代码修改完成的判定标准：

1. 编译通过，无新增告警
2. 相关单元测试通过（修改哪个组件就跑哪个测试）
3. 若修改了协议路由逻辑，手动验证 HTTP/HLS/DASH 三种协议的播放路径
4. 若修改了 .cpp 文件的核心方法，同步更新引用该方法的 entity/technology 文档中的行号
5. 若新增/删除/重命名核心类或函数，同步更新 glossary.md 术语表和对应 entity 文档

### 最终响应期望

完成任务后，回复必须包含：
1. 修改的文件列表和变更摘要
2. 验证结果（编译是否通过、测试是否通过）
3. 未验证项及原因（如无法运行测试时标注）
4. 文档同步状态（是否更新了行号/术语表/entity 文档）

### 验证无法运行时的处理

若环境无法执行构建或测试：
1. 标注"未验证"并说明原因
2. 列出建议用户手动执行的验证命令
3. 不得声称"已验证"或"测试通过"

## 知识库使用规范

项目知识存放在 `docs/knowledge/` 目录下，按以下规则加载：

### 启动时加载

- **glossary.md** — 术语表，提供所有业务术语的简要定义和 entity 文件指引
- **business-context.md** — 业务背景，涵盖产品定位、核心场景、系统上下文、外部依赖

### 按需加载

- **architecture.md** — 架构设计及约束，在涉及模块设计、架构变更、新增功能开发时加载
- **coding-standards.md** — 编码铁律，在编写或审查代码时加载

### 术语查询流程

遇到不了解的术语词汇时：

1. 优先在 **glossary.md** 中查询
2. 若 glossary 提供了 entity 链接，按需从 **entities/** 目录加载术语的详细介绍
3. 若 glossary 和 entities 中均无该术语，查阅 `docs/` 下的参考文档

## 知识索引

| 场景 | 先读 |
|------|------|
| 理解业务术语 | docs/knowledge/glossary.md |
| 理解模块定位与外部依赖 | docs/knowledge/business-context.md |
| 模块设计 / 架构变更 / 新增功能开发 | docs/knowledge/architecture.md |
| 编码前必读 | docs/knowledge/coding-standards.md |
| HttpSourcePlugin 插件入口细节 | docs/knowledge/entities/http-source-plugin.md |
| MediaDownloader 抽象基类设计 | docs/knowledge/entities/media-downloader.md |
| HTTP 单文件下载实现 | docs/knowledge/entities/http-media-downloader.md |
| HLS 协议下载实现 | docs/knowledge/entities/hls-media-downloader.md |
| DASH 协议下载实现 | docs/knowledge/entities/dash-media-downloader.md |
| 协议路由与嗅探机制 | docs/knowledge/technologies/protocol-sniffing-and-routing.md |
| HLS 分片管理机制 | docs/knowledge/technologies/hls-segment-management.md |
| 缓冲区管理机制 | docs/knowledge/technologies/cache-buffer-management.md |
| 下载重试与监控机制 | docs/knowledge/technologies/download-retry-and-monitor.md |
| 自适应码率切换（ABR） | docs/knowledge/technologies/adaptive-bitrate-switching.md |
| DASH MPD 解析与 Period 管理 | docs/knowledge/technologies/dash-mpd-parsing.md |
| 验证与构建 | AGENTS.md "验证与构建"章节 |

### 编辑前置检查

修改代码前，必须先完成以下声明（在开始编辑前输出）：

1. **任务类别**：协议路由 / HTTP 下载 / HLS 分片 / DASH 解析 / 缓冲区 / 码率切换 / 下载监控 / 其他
2. **已读知识库文档**：列出已加载的 entity / technology / coding-standards 文档
3. **已发现约束**：列出项目宪法和编码铁律中与本次修改相关的条目

### 路径路由

修改以下目录时，必须先读对应知识库文档：

| 修改路径 | 必读文档 |
|----------|----------|
| http_source_plugin.cpp | entities/http-source-plugin.md + technologies/protocol-sniffing-and-routing.md |
| http/ | entities/http-media-downloader.md + technologies/cache-buffer-management.md |
| hls/ | entities/hls-media-downloader.md + technologies/hls-segment-management.md |
| dash/ | entities/dash-media-downloader.md + technologies/dash-mpd-parsing.md |
| monitor/ | technologies/download-retry-and-monitor.md |
| download/ | entities/media-downloader.md |
| utils/media_cached_buffer* | technologies/cache-buffer-management.md |
| utils/aes_decryptor* | coding-standards.md（安全编码铁律） |
| download/network_client/ | coding-standards.md（安全编码铁律）+ architecture.md（安全与隐私章节） |
| 修改 HiLog/HiTrace 调用 | architecture.md（基础设施章节）+ 项目宪法 #10（DFX 约束） |
| 修改 BUILD.gn / .map 文件 | 项目宪法 #7（修改前需询问）+ #11（符号导出兼容性） |

## 项目宪法

1. **内容嗅探是协议路由的唯一决策方式**：SnifferCoordinator 独立读取少量数据（初始目标 256B、上限 16KiB、总预算 5s）判断 HLS/DASH/HTTP 和 FLV 特征，结束探测并丢弃数据，正式 MediaDownloader 通过 Open() 从头下载。禁止下载会话或缓冲数据移交；移交方案延期单独设计。IsAllowedProtocol 保留前置校验，不得恢复 URL 字符串匹配路由。详见 [协议嗅探与路由](docs/knowledge/technologies/protocol-sniffing-and-routing.md)。
2. **DownloadMonitor 是必经装饰层**：所有 MediaDownloader 实例必须被 DownloadMonitor 装饰后才存入 downloader_，由 CreateXxxDownloader 内部自动完成，严禁绕过装饰器直接使用裸 MediaDownloader。
3. **IsAllowedProtocol 是黑名单机制**：仅阻止 file:// 等本地协议，不是白名单，严禁将其理解为仅允许 http/https/ftps。
4. **缓冲区选择由协议决定**：HTTP 单文件和 DASH 分片用 RingBuffer，HLS 分片和 HTTP 大文件用 CacheMediaChunkBuffer，严禁混用。
5. **码率切换必须平滑**：HLS 等待当前分片完成再切换 Variant，DASH 通过 PreparedAction 机制在分片边界切换，严禁在分片下载中途切换导致数据断裂。
6. **编码规范强制遵守**：编写或修改代码时必须遵守 `docs/knowledge/coding-standards.md` 中的编码铁律。
7. **修改前需询问**：变更 BUILD.gn 依赖、升级第三方库版本、修改 .map 符号导出文件时，必须先询问用户确认，严禁自行修改构建配置或导出符号。
8. **第三方依赖约束**：libcurl / OpenSSL / libxml2 版本升级需确认许可证兼容性和 API 兼容性，严禁引入 GPL 等传染性许可证依赖。
9. **生成代码边界**：本模块无自动生成代码，但 mpd_parser/ 中的部分头文件由 DASH 规范模板派生，修改时需对照 DASH ISO/IEC 23009-1 规范。
10. **DFX 约束**：禁止移除错误路径上的 HiLog 日志，禁止修改 HiTrace 打点名称而不验证下游看板，禁止将 HiLog 日志级别降级（ERROR→INFO 等）而不确认故障归因影响。
11. **符号导出兼容性**：修改 libmedia_plugin_HttpSource.map 中已导出的符号签名时，必须确认下游消费者（媒体引擎插件框架）不受影响，严禁删除或重命名已导出符号。
12. **Agent 失败模式清单**：
    - 禁止在路由决策中引入 StreamProtocolSniffer（宪法 #1 已覆盖，但 agent 高频犯错，此处强调）
    - 禁止绕过 DownloadMonitor 直接创建裸 MediaDownloader（宪法 #2 已覆盖）
    - 禁止在 RingBuffer 和 CacheMediaChunkBuffer 之间混用（宪法 #4 已覆盖）
    - 禁止在下载回调中执行阻塞操作（coding-standards.md 通用铁律 #1，agent 易忽略）
    - 禁止硬编码缓冲区大小（coding-standards.md 通用铁律 #4，agent 易用魔术数字）
