# HTTP Source 技术机制

## 解决的问题

在不改变 Demuxer 读取接口的前提下，统一处理普通 HTTP 文件、HLS 和 DASH 网络媒体，并提供缓存、重试、Seek、流控、码率切换和加密分片处理。

## 协议路由

下载器选择遵循协议和 Source 信息的固定优先级：

1. DASH 特征匹配时选择 `DashMediaDownloader`；
2. 支持按时间 Seek 且 MIME 不是 M3U8 时选择 HLS；
3. URI 以 HTTP 协议开头时选择普通 `HttpMediaDownloader`；
4. MIME 为 `APPLICATION_M3U8` 时选择 HLS。

`StreamProtocolSniffer` 是独立工具，不应替代插件入口既有的路由判断。

## 缓冲区策略

| 场景 | 缓冲区 |
|---|---|
| 普通 HTTP 单文件 | `RingBuffer` |
| DASH 分片 | `RingBuffer` |
| HLS 分片 | `CacheMediaChunkBuffer` |
| HTTP 大文件缓存 | 按下载器和流控策略选择缓存缓冲区 |

协议、缓存和读取线程之间必须建立清晰的水位、阻塞、恢复和 EOS 关系。

## HLS/DASH 码率切换

码率或轨道切换应在分片边界执行：HLS 等当前分片完成后再切换 Variant；DASH 通过准备动作在分片边界切换。不得在分片下载中途切换，避免样本断裂、时间线不连续或解码失败。

## 安全机制

- `IsAllowedProtocol` 用于阻止不允许的本地协议，不应被误解为 HTTP/HTTPS 白名单。
- HLS AES-128-CBC 解密必须校验密钥、IV、分片长度和解密结果。
- URL、响应头、Playlist、MPD 和分片内容均属于外部输入，必须校验长度、编码、状态码和资源上限。
- 日志不得输出密钥、凭据、完整 URL 敏感信息或完整媒体内容。

## 下载监控与停止

所有 `MediaDownloader` 实例进入统一使用路径前应经过 `DownloadMonitor` 装饰，以获得重试和监控能力。停止或销毁时应先停止请求和后台任务，再唤醒/关闭缓存，最后释放网络客户端、解析器和协议对象。

## 代码关联

- `services/media_engine/plugins/source/http_source/http_source_plugin.cpp`
- `services/media_engine/plugins/source/http_source/http/http_media_downloader.cpp`
- `services/media_engine/plugins/source/http_source/hls/hls_media_downloader.cpp`
- `services/media_engine/plugins/source/http_source/hls/hls_segment_manager.cpp`
- `services/media_engine/plugins/source/http_source/dash/dash_media_downloader.cpp`
- `services/media_engine/plugins/source/http_source/download/downloader.cpp`
- `services/media_engine/plugins/source/http_source/monitor/download_monitor.cpp`
- `services/media_engine/plugins/source/http_source/BUILD.gn`

## 验证入口

部件构建和测试目标：

```text
//foundation/multimedia/av_codec:test:http_source_unit_test
//foundation/multimedia/av_codec:test:http_source_fuzz_test
```

应按改动覆盖普通 HTTP、HLS、DASH、Seek、重试、缓存水位、码率切换、AES 解密、异常输入、线程停止和资源释放。
