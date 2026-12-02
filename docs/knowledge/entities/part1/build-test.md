# Part 1：部件级构建与测试治理

## 实体概念

Part 1 覆盖 `av_codec` 部件级构建入口、公共 feature 约束、聚合目标和整体测试治理；各模块覆盖自己代码范围内的具体目标、测试实现和后端验证。

## 主要入口

- 根 `BUILD.gn`：`av_codec_packages`。
- `config.gni`：公共 feature、编译宏、sanitize 和依赖路径。
- `bundle.json`：部件、SystemCapability、组件依赖、framework/service/test 分组。
- `test/BUILD.gn`：`av_codec_unit_test`、`av_codec_module_test`、`av_codec_fuzz_test` 等聚合目标。

## 模块织原则

- Part 1保证部件级目标可聚合、公共配置不破坏各模块目标，并实现总体验证矩阵。
- Part 2至Part 5 实现自身 `BUILD.gn`、内部依赖、单测、模块测试和 Fuzz。
- Pending Block 组件由其对应模块实现构建/测试；归类前不在知识库中指定具体实现。
