# Part 1：DFX 与资源治理机制

## 解决的问题

为服务实例和媒体任务提供可诊断、可统计、可超时检测且不会泄露敏感数据的运行治理能力。

## 机制组成

| 机制 | 代码入口 | 作用 |
|---|---|---|
| 日志/Trace | `services/dfx/include/avcodec_log*.h`、`avcodec_trace.h` | 记录状态、耗时和关键路径 |
| HiSysEvent | `avcodec_sysevent.*` | 错误、性能和业务统计 |
| XCollie | `avcodec_xcollie.*` | 检测长时间未完成任务 |
| Dump | `avcodec_dump_utils.*` | 输出服务/实例状态 |
| 事件管理 | `services/services/common/event_manager/` | 实例、内存、后台和统计事件 |
| 任务/队列 | `services/utils/task_thread.*`、`block_queue.h` | 异步任务和资源停止 |

## 约束

DFX 失败不应破坏主媒体流程；日志要限量、分级、脱敏；资源统计必须与实例创建、运行、Stop、Release 和服务死亡一致。
