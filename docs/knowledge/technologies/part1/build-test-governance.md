# Part 1：部件级构建与测试治理

## 解决的问题

在多模块实现的情况下，保证 `av_codec` 的总体构建、公共 feature、聚合测试和产品裁剪不破坏任一模块的内部目标。

## 构建层次

- 根 `BUILD.gn`：`av_codec_packages`。
- `config.gni`：公共开关、宏、sanitize、依赖根目录。
- `bundle.json`：部件依赖、framework/service/test 分组。
- `test/BUILD.gn`：部件级单元、模块、Fuzz、Demo 聚合。

## 范围模型

Part 1 实现聚合目标和总体验证；Part 2至Part 5 实现自身 target、依赖和测试实现；Pending Block实现自己覆盖的媒体引擎子目标。跨模块公共 feature 或目标变更必须在变更说明中列出影响模块。

## 验证

```bash
./build.sh --product-name <product_name> --ccache --build-target av_codec
git diff --check
```

关闭 feature、第三方依赖缺失、不同 target_cpu 和 user/non-user 构建路径应按变更风险验证。
