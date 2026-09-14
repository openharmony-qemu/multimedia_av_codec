# Part 3：能力发现与 CodecList

## 解决的问题

让调用者在创建 Codec 前发现当前产品真实可用的 Codec 和参数能力，避免用固定名称或格式假设替代运行时能力查询。

## 核心机制

`CodecList` 服务通过Part 1 IPC 边界访问Part 3 的 `CodecAbilitySingleton`、`CodecListBuilder` 和各后端 loader 的能力列表，聚合为 CAPI/Inner API 可消费的 Capability。

## 代码关联

- `services/engine/codeclist/codec_ability_singleton.*`
- `services/engine/codeclist/codeclist_builder.*`
- `services/engine/codeclist/codeclist_core.*`
- `services/services/codeclist/`
- 各后端 `*_loader.*`

## 约束

Capability 只表示发现阶段能力；实例创建、Configure、Surface、DRM、资源和运行时错误仍需再次校验。feature 和外部动态库缺失时，能力列表必须与实际结果一致。
