# Part 5：HCodec/HDI 实体

## 实体概念

HCodec 是视频硬件编解码后端，使用 Codec HDI、Display HDI、Surface、DMA Buffer、OpenMAX 等系统依赖，实现 HEncoder、HDecoder、状态机、消息循环和硬件资源管理。

## 典型流程

```text
CodecServer/CodecFactory
 -> HCodec/HEncoder/HDecoder
 -> HCodec StateMachine/MsgHandleLoop
 -> Codec HDI + Surface/DMA Buffer
 -> output callback
```

## 关键能力

- 硬件编码和解码。
- Buffer/Surface 模式。
- ROI、QoS、低功耗/资源调度等硬件相关扩展。
- HCodec 内部 DFX 和硬件异常处理。

## 约束

HDI 句柄、SurfaceBuffer、DMA Buffer 和硬件任务必须与公共 Codec 生命周期一致；驱动异常、超时和服务死亡必须可回收，不能遗留硬件资源。
