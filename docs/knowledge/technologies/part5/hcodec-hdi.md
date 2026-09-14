# Part 5：HCodec/HDI 适配机制

## 解决的问题

通过 Codec HDI、Display HDI、Surface、DMA Buffer 和消息循环，把芯片硬件编解码能力适配到Part 1 公共 CodecBase/CodecServer。

## 核心组成

- `HCodec`：公共硬件 Codec 控制和状态。
- `HEncoder`/`HDecoder`：硬件编码/解码实现。
- `StateMachine`/`MsgHandleLoop`：异步状态和消息处理。
- `type_converter`/`param_bundle`：公共 Format 与 HDI 参数转换。
- `hcodec_dfx`：硬件路径诊断。

## 代码关联

`services/engine/codec/video/hcodec/` 及 `BUILD.gn`；依赖 `drivers_interface_codec`、`drivers_interface_display`、`graphic_surface`、`memory_utils`、`openmax` 等。

## 约束

HDI 句柄、DMA Buffer、SurfaceBuffer、Fence 和硬件任务必须与 Codec 生命周期绑定；超时、驱动错误、服务死亡和 QoS 变化必须有可回收路径。公共 API、错误码和 Buffer 所有权以Part 1契约为准。
