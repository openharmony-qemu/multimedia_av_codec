# GN、Feature 与组件构建（跨模块治理）

## 范围

Part 1 覆盖 `av_codec` 部件级入口、公共 feature、聚合目标和总体测试治理；Part 2至Part 5 覆盖各自组件 target、依赖和测试实现；Pending Block覆盖自己的媒体引擎子目标。

## 公共入口

- 根 `BUILD.gn`：`av_codec_packages`
- `config.gni`：`av_codec_support_*`、`av_codec_enable_*`、宏和 sanitize
- `bundle.json`：部件依赖、framework/service/test 分组
- `test/BUILD.gn`：聚合测试目标

模块文档：[Part 1构建治理](part1/build-test-governance.md)。
