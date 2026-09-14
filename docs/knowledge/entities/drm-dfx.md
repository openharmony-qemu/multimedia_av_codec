# DRM 与 DFX（跨模块概要）

## DFX

DFX 与资源治理属于Part 1，入口为 `services/dfx/`、`services/utils/`、`services/services/common/`。它向所有模块提供日志、Trace、HiSysEvent、HiCollie、Dump、统计和任务/资源协同。

## DRM

DRM/媒体解密涉及 `interfaces/inner_api/native/drm_i_*`、`services/drm_decryptor/`、CodecServer 和硬件/媒体框架。当前暂未单独归类，因此本知识库不将 DRM 实现归入Part 1至Part 5；只记录跨模块接口和安全约束。

## 约束

DRM 资源必须跟随 Codec 生命周期，密钥和敏感媒体信息不得进入日志；所有模块使用 DFX 时应遵循Part 1 的诊断契约。详细 DFX 文档见 [Part 1 DFX](part1/dfx-resource.md)，Pending Block 安全边界见 [Pending Block](pending/README.md)。
