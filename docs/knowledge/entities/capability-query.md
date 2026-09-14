# 编解码能力查询（跨模块概要）

> CodecList/Capability 由Part 3 覆盖；本文只说明其依赖Part 1 公共 IPC 和各后端能力提供方的边界。

## 交互关系

```text
Capability API -> Part 1 IPC/服务边界 -> Part 3 CodecList
              -> FCodec/H.264（Part 3）
              -> 软件 H.265（Part 4）
              -> HCodec（Part 5）
              -> 音频 Codec（Part 2）
```

能力结果受 feature、第三方库、动态库和硬件状态影响；查询结果不替代实例创建时的最终参数校验。

详细文档：[Part 3能力查询](part3/capability-query.md)。
