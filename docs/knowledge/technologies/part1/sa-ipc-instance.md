# Part 1：SA/IPC 与实例管理机制

## 解决的问题

通过 SA 3011 和 OHOS IPC 将应用客户端与 Codec、CodecList 等服务实例隔离，统一创建/销毁、回调、权限、服务死亡和资源清理。

## 核心流程

```text
Client API -> Proxy -> MessageParcel -> Stub
           -> AVCodecServerManager / Service Manager
           -> CodecServer / AudioCodecServer / CodecList
           -> Listener callback / DeathRecipient
```

## 代码关联

- `services/services/sa_avcodec/client/`
- `services/services/sa_avcodec/ipc/`
- `services/services/sa_avcodec/server/`
- `services/services/codec/client/`
- `services/services/codec/ipc/`
- `services/services/codeclist/`
- `services/etc/sa_profile.json`

## 约束

Proxy/Stub 两侧必须保持 Parcel 顺序、类型、长度和错误码一致；IPC 线程不执行长时间阻塞任务；服务死亡后不能继续使用旧 remote object；实例销毁必须先停止回调和任务再释放后端资源。
