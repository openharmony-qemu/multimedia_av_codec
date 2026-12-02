# IPC 与 System Ability（Part 1 公共机制）

SA 3011、`av_codec_service`、Proxy/Stub、Parcel、DeathRecipient 和实例管理由Part 1 实现。Part 2至Part 5 的服务/后端通过这一公共边界接入，不在各自知识库中复制 IPC 服务实现。

代码入口：`services/services/sa_avcodec/`、`services/services/codec/ipc/`、`services/services/codeclist/`、`services/etc/`。

详细机制：[Part 1 SA/IPC 与实例管理](part1/sa-ipc-instance.md)。
