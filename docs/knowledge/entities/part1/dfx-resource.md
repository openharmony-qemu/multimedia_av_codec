# Part 1：DFX 与资源治理

## 实体概念

DFX 与资源治理为 Codec 服务、实例、任务线程和 Buffer 提供统一的日志、Trace、系统事件、超时检测、Dump、统计和资源使用管理。

## 主要能力

- 日志与 Trace：`services/dfx/include/avcodec_log*.h`、`avcodec_trace.h`。
- 事件与统计：`avcodec_sysevent.*`、`services/services/common/event_manager/`。
- Dump 与超时：`avcodec_dump_utils.*`、`avcodec_xcollie.*`。
- 任务与资源：`services/utils/task_thread.*`、`block_queue.h`、实例内存/操作事件处理器。
- 实例内存/操作/后台/统计事件：`services/services/common/event_manager/`；倍速和自适应帧率特性由Part 3 实现其特性策略。

## 约束

DFX 不应改变主媒体流程；日志必须脱敏、限量，禁止输出密钥、凭据和完整媒体数据。资源治理必须与 Stop、Flush、Reset、Release 和服务死亡路径一致。
