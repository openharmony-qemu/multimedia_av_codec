# Part 4：软件 H.265 动态加载机制

## 解决的问题

将软件 HEVC 解码动态库接入统一 Video Codec 框架，同时支持能力查询、实例引用计数和安全卸载。

## 核心流程

`HevcDecoderLoader::CreateByName`/`GetCapabilityList` 初始化 loader，动态加载 `libhevc_decoder.z.so`，解析 `CreateHevcDecoderByName` 与 `GetHevcDecoderCapabilityList`，创建 `HevcDecoder` 或返回能力；实例计数归零后才关闭库。

## 代码关联

- `services/engine/codec/video/hevc_decoder_loader.cpp`
- `services/engine/codec/video/hevcdecoder/hevc_decoder.cpp`
- `services/engine/codec/video/hevcdecoder/hevc_decoder_api.cpp`
- `services/engine/codec/video/hevcdecoder/BUILD.gn`

## 约束

动态库、符号、输入参数或后端状态异常必须返回明确错误；仍有实例时不得卸载库；软件 HEVC 能力必须受产品依赖和 feature 控制。
