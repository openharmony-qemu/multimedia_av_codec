# Part 4：软件 H.265/HEVC 实体

## 实体概念

软件 H.265 实体由 `HevcDecoderLoader` 和 `HevcDecoder` 构成：loader 动态加载 `libhevc_decoder.z.so`，解析创建和能力查询符号，管理库引用计数；decoder 提供统一 `CodecBase` 适配。

## 典型流程

```text
CodecServer/CodecList
 -> HevcDecoderLoader::CreateByName/GetCapabilityList
 -> dlopen libhevc_decoder.z.so
 -> CreateHevcDecoderByName/GetHevcDecoderCapabilityList
 -> HevcDecoder
```

## 约束

动态库不可用或导出符号不完整时必须返回明确错误；仍有实例时不能卸载动态库。能力结果不能绕过公共参数校验。
