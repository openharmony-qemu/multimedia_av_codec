# 测试与验证

## 解决的问题

用分层测试验证 API、服务状态机、媒体管线、格式解析、后端适配、边界输入、服务稳定性和产品 feature 组合。

## 测试层次

| 聚合目标 | 用途 |
|---|---|
| `av_codec_demo_test` | Native Demo 和基本调用路径 |
| `av_codec_unit_test` | API、服务、Filter、Source、Demuxer、Muxer、插件单元测试 |
| `av_codec_module_test` | 按音频/视频 Codec 和格式的模块级测试 |
| `av_codec_fuzz_test` | Codec、API、解析器、DRM 和异常输入 Fuzz |
| `http_source_unit_test` | HTTP/HLS/DASH Source 单元测试 |
| `http_source_fuzz_test` | HTTP Source 异常输入测试 |
| `video_codec_unit_test` | 视频 Codec 专项单元测试 |

## 使用方式

- 生命周期改动：覆盖合法顺序、非法顺序、EOS、Flush、Reset、Release 和服务死亡。
- Buffer/Surface 改动：覆盖空数据、边界大小、队列满、异步回调和释放竞态。
- Demuxer/Muxer 改动：覆盖截断容器、异常 box、轨道、时间戳、Seek 和写入失败。
- IPC/权限/DRM 改动：覆盖非法 Parcel、无效句柄、服务死亡、解密失败和敏感数据日志检查。
- feature 改动：至少验证启用和关闭两条 GN 路径。

## 代码关联

- 聚合入口：`test/BUILD.gn`
- 单元测试：`test/unittest/`
- 模块测试：`test/moduletest/`
- Fuzz：`test/fuzztest/`
- 基本检查：`git diff --check`、Markdown 相对链接检查、构建目标存在性检查。

## 约束与限制

完整部件构建需要在 OpenHarmony 根目录、具体 product 和依赖环境下执行；仅修改知识库时不应修改或生成业务代码构建产物。测试选择必须与实际 feature、产品和后端能力一致。
