# Part 3：编解码能力查询

## 实体概念

CodecList/Capability 用于发现系统实际可用的音视频 Codec，并返回 Codec 名称、MIME、类型、Profile/Level、分辨率、帧率、采样率和其他格式约束。

## 流程

```text
CodecList API
 -> Part 1 IPC/服务边界
 -> Part 3 CodecList Service/Engine
 -> CodecList Builder/Capability Singleton
 -> 各 Codec loader 或插件能力
 -> 返回 Capability
```

## 代码入口

- `interfaces/kits/c/native_avcapability.h`
- `interfaces/inner_api/native/avcodec_list.h`、`avcodec_info.h`
- `services/services/codeclist/`
- `services/engine/codeclist/`
- `services/engine/codec/video/*_loader.*`

## 约束

能力结果受产品 feature、外部库、动态库和硬件可用性影响；能力查询不等于实例创建成功，Configure 时仍必须进行最终参数校验。
