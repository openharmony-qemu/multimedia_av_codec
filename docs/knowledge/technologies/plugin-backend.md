# 插件与编解码后端适配（跨模块边界）

公共 Plugin API、CodecBase、Loader/Factory 和 AVBuffer/Surface 契约由Part 1 实现；具体后端分别由Part 3（FCodec/H.264）、Part 4（软件 H.265）和Part 5（HCodec）实现；音频插件由Part 2 实现。Source、Demuxer、Muxer 插件 暂未归类。

详细入口：

- [Part 3 FCodec/H.264/ROI](part3/fcodec-h264-roi.md)
- [Part 4软件 H.265](part4/software-h265.md)
- [Part 5 HCodec/HDI](part5/hcodec-hdi.md)
- [Pending Block 媒体管线](pending/media-pipeline-boundary.md)
