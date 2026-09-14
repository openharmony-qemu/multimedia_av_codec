# Part 1：SA/IPC 与实例管理

## 实体概念

该实体覆盖把应用/客户端请求转化为 `av_codec_service` 内的 Codec、CodecList 和相关实例，实现跨进程边界、远端对象、死亡通知、实例创建/销毁和公共服务状态。

## 主要流程

```text
Client API -> Proxy -> MessageParcel -> Stub
           -> AVCodecServerManager / Service Manager
           -> CodecServer、AudioCodecServer、CodecList 等实例
           -> Listener callback / DeathRecipient
```

## 代码入口

- `services/services/sa_avcodec/client/`
- `services/services/sa_avcodec/ipc/`
- `services/services/sa_avcodec/server/`
- `services/services/codec/client/`
- `services/services/codec/ipc/`
- `services/services/codeclist/`
- `services/etc/sa_profile.json`

## 约束

- Parcel 字段顺序、类型、长度和错误码必须在 Proxy/Stub 两侧一致。
- 服务死亡后必须阻止访问失效 remote object，并清理实例和回调。
- 不共享跨进程裸指针、引用或进程内对象地址。
