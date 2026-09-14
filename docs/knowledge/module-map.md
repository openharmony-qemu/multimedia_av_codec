# 模块地图

## 说明

`av_codec` 的知识按功能 Part 和 Block 组织。每个目录聚焦一组稳定的代码路径、实体和技术机制；公共接口只记录必要的输入、输出、依赖和生命周期。

## 功能地图

| Part/Block | 功能范围 | 主要代码范围 | 知识入口 |
|---|---|---|---|
| Part 1 | 视频编解码公共框架；Codec 内部视频前处理/后处理；SA/IPC 与实例管理；DFX 与资源治理；部件级构建与测试 | `frameworks/native/avcodec/`、`services/services/sa_avcodec/`、`services/services/codec/server/video/`、`services/dfx/`、`services/utils/`、`services/services/common/event_manager/` | `entities/part1/`、`technologies/part1/` |
| Part 2 | 音频编解码框架 | `services/services/codec/server/audio/`、`services/engine/codec/audio/`、音频 Codec 插件 | `entities/part2/`、`technologies/part2/` |
| Part 3 | 编解码能力查询；倍速播放；FCodec；H.264/AVC；ROI | `services/engine/codeclist/`、`services/services/codeclist/`、`services/engine/codec/video/fcodec/`、`services/engine/codec/video/avcencoder/` | `entities/part3/`、`technologies/part3/` |
| Part 4 | 软件 H.265/HEVC 编解码器 | `services/engine/codec/video/hevcdecoder/`、`services/engine/codec/video/hevc_decoder_loader.cpp` | `entities/part4/`、`technologies/part4/` |
| Part 5 | 硬件 HCodec | `services/engine/codec/video/hcodec/` | `entities/part5/`、`technologies/part5/` |
| Pending Block | Source、Demuxer、Muxer、媒体引擎与管线适配、媒体管线后处理与增强、DRM | `services/media_engine/`、`services/drm_decryptor/` | `entities/pending/`、`technologies/pending/` |

## 判定规则

1. 先按代码路径、GN target 和功能入口定位 Part/Block，再按文档索引深入阅读。
2. `services/services/codec/server/video/` 的公共服务、实例状态和资源边界归入 Part 1；具体后端分别阅读 Part 3、Part 4、Part 5 文档。
3. Codec 内部视频前处理/后处理包括编码图像预处理、编码帧丢弃、一入二出编码和解码色彩空间转换；`services/media_engine/` 的通用管线后处理/增强单独放入 Pending Block。
4. 倍速播放涉及 Codec、Demuxer、Audio Sink、Video Sink 和同步链路；Part 3描述速度参数、解码策略和公共接口，媒体管线内部实现放入 Pending Block。
5. DRM 当前只记录公共接口、代码地图和安全约束，详细内部实现放入 Pending Block。
6. Part 1记录部件级构建/测试规则，Part 2至 Part 5和 Pending Block分别记录其代码范围内的目标与验证入口。

## 文档组织规则

- `entities/partN/`：记录对应 Part 的业务实体、场景、状态、数据模型和代码符号。
- `technologies/partN/`：记录对应 Part 的机制、流程、配置、约束和验证方式。
- `entities/pending/`、`technologies/pending/`：只记录公共地图、接口契约和未归类项。
- 根目录文档记录全仓通用内容，不复制 Part 内部实现细节。
