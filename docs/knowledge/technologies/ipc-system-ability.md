# IPC 与 System Ability

## 解决的问题

将应用侧客户端、媒体引擎和服务端 Codec/CodecList 实现隔离到不同进程，统一权限、实例、回调和资源生命周期，同时向上隐藏后端实现差异。

## 核心概念与角色

- **SA 3011**：`av_codec_service` 的系统能力注册项。
- **Proxy**：客户端远端对象代理，负责写 Parcel 并发起调用。
- **Stub**：服务端远端对象存根，负责解包、校验和调用服务对象。
- **DeathRecipient**：远端服务死亡监听。
- **Service Manager**：创建、销毁和管理 Codec/CodecList 等实例。

## 原理与流程

```text
C/C++ API
  -> Framework Client
  -> IPC Proxy
  -> MessageParcel
  -> IPC Stub
  -> Service Manager
  -> Codec/CodecList/Media Object
  -> Listener Proxy/Stub callback
```

服务配置见 `services/etc/sa_profile.json`、`process.cfg`；按需启动路径见 `services/etc/on_demand/`。

## 使用方式

- 修改接口前检查 `services/services/*/ipc/` 的接口声明、InterfaceCode、Proxy、Stub、Parcel 和客户端调用。
- 新增字段必须保证双方序列化顺序、长度、空值、枚举和错误分支一致。
- 长时任务转交服务任务线程，不在 IPC 线程执行阻塞 IO 或用户回调。

## 约束与限制

- 不共享裸指针、引用或进程内对象地址。
- Parcel 数据必须做长度、索引、句柄、权限和参数校验。
- 服务死亡后客户端不得继续使用失效 remote object。

## 代码关联

- SA：`services/services/sa_avcodec/`
- Codec IPC：`services/services/codec/ipc/`
- CodecList IPC：`services/services/codeclist/ipc/`
- 配置：`services/etc/`
