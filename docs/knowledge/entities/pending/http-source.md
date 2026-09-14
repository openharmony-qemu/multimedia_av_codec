# HTTP Source 实体

## 实体概念

HTTP Source 是媒体引擎中的网络数据源插件，为 Demuxer 提供 HTTP/HTTPS、HLS 和 DASH 媒体流的统一读取能力。插件根据 URI 特征、MIME 类型和协议能力创建对应的下载器，并对上层屏蔽协议差异。

## 核心对象

| 对象 | 作用 |
|---|---|
| `HttpSourcePlugin` | 插件入口，负责根据 Source 信息选择下载器 |
| `MediaDownloader` | 下载器抽象基类，提供 Read、Seek、停止和资源管理接口 |
| `HttpMediaDownloader` | 普通 HTTP/HTTPS 单文件下载 |
| `HlsMediaDownloader` | HLS Playlist、分片、AES 解密和码率切换 |
| `DashMediaDownloader` | DASH MPD、Period、分片和码率/轨道切换 |
| `DownloadMonitor` | 下载监控和重试装饰层 |
| `Downloader`/`NetworkClient` | 请求调度和网络客户端抽象 |
| `RingBuffer`/`CacheMediaChunkBuffer` | 网络数据缓存和流控 |

## 典型数据流

```text
HTTP: libcurl -> RxBodyData -> RingBuffer/CacheBuffer -> Read
HLS:  Playlist/segment -> AES-128 decrypt -> CacheBuffer -> Read
DASH: MPD/segment -> RingBuffer -> Read
```

## 代码入口

- 插件入口：`services/media_engine/plugins/source/http_source/http_source_plugin.*`
- 抽象下载器：`services/media_engine/plugins/source/http_source/media_downloader.h`
- HTTP：`services/media_engine/plugins/source/http_source/http/`
- HLS：`services/media_engine/plugins/source/http_source/hls/`
- DASH：`services/media_engine/plugins/source/http_source/dash/`
- 下载基础设施：`services/media_engine/plugins/source/http_source/download/`
- 监控：`services/media_engine/plugins/source/http_source/monitor/`
- 工具：`services/media_engine/plugins/source/http_source/utils/`
- 构建：`services/media_engine/plugins/source/http_source/BUILD.gn`

## 边界与异常

HTTP Source 向 Demuxer 输出统一的读取、Seek 和数据状态；网络超时、连接失败、分片损坏、Playlist/MPD 解析失败、缓存压力和解密失败必须转换为明确的读取错误或流结束状态。停止、Seek、码率切换和销毁必须与后台下载线程、请求队列和缓存释放同步。

## 关联知识

- 公共媒体管线边界：[媒体输入输出与管线边界](../../technologies/pending/media-pipeline-boundary.md)
- 全局架构：[architecture.md](../../architecture.md)
- HTTP Source 技术机制：[http-source.md](../../technologies/pending/http-source.md)
