# GN、Feature 与组件构建

## 解决的问题

用 GN target、产品 feature 和外部组件依赖组织 C API、客户端、服务、引擎、插件和测试，保证不同产品只编译和安装实际具备的能力。

## 原理

根 `BUILD.gn` 的 `av_codec_packages` 聚合客户端与服务；`bundle.json` 描述部件、SystemCapability、组件依赖、framework/service/test 分组。`config.gni` 的 `av_codec_support_*` 和 `av_codec_enable_*` 控制条件构建，并可能根据 `global_parts_info` 二次修正。

```text
bundle.json / product config
        -> config.gni feature
        -> BUILD.gn conditional target
        -> shared/static library, service, plugin, or test
```

## 主要开关类别

- C API、Codec、CodecList、HCodec、Source、Demuxer、Muxer。
- 软件 Codec、AVC/HEVC/AV1/VP8/VP9 及音频格式。
- DRM、视频处理、预处理、MEMC、按需启动。
- 测试、XCollie、bitstream dump、API metrics。

## 使用方式

- 修改模块前先找到所属 `BUILD.gn`、聚合 group 和 `config.gni` feature。
- 新增依赖同步检查 `bundle.json`、`external_deps`、`deps`、安装目标和关闭 feature 的编译路径。
- 测试目标受 `av_codec_support_test`、`use_libfuzzer` 和具体格式开关影响。

## 约束与限制

- 默认值不等于所有产品的最终值。
- 外部依赖不存在时，部分 feature 会被自动关闭，例如 dav1d/libvpx 影响 AV1/VP8/VP9。
- `services/etc/` 的 SA/process 配置必须与 `av_codec_enable_start_stop_on_demand` 保持一致。
