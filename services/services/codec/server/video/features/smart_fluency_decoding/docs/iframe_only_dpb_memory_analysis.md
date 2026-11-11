# 全 I 帧解码下 ffmpeg H.264 DPB 内存行为调研

## 1. 背景

`fcodec`（H.264 软解）通过 ffmpeg 实现全 I 帧解码：

```cpp
// services/engine/codec/video/fcodec/fcodec.cpp, ConfigureThread()
if (codecName_ == AVCodecCodecName::VIDEO_DECODER_AVC_NAME && onlyIFrame != 0) {
    avCodecContext_->skip_frame = AVDISCARD_NONINTRA;
}
```

需要回答两个问题：

1. DPB 队列是否影响 ffmpeg 解码器的内存占用？
2. 在保证只给解码器送 I 帧的前提下，DPB 队列是否可以通过缩小来降低内存占用？

## 2. 结论速览

| 结论 | 说明 |
|---|---|
| DPB **数组本身**不是内存大头 | `H264Picture DPB[36]`，实测 **26 KB**，固定开销 |
| 真正影响内存的是**像素 buffer** | 每帧 1080p NV12 ≈ 3 MB，由 `alloc_picture()` 实际分配 |
| `skip_frame` 已经省掉了 P/B 的 buffer | 被 skip 的帧不进入 `h264_field_start`，不分配像素 buffer |
| 但 `delayed_pic` 重排序仍会保留多个 I 帧 | 最多 `has_b_frames + 1` 帧，这是当前 I-frame-only 下尚未省掉的部分 |
| 推荐优化：`output_decode_order = 1` | 走 OHOS ffmpeg 补丁路径，绕过 `delayed_pic`，像素 buffer 降到 1 帧 |
| 不建议修改 `H264_MAX_PICTURE_COUNT` | 收益仅 26 KB 级别，需要改 ffmpeg 源码，风险大 |

## 3. ffmpeg H.264 内存模型

### 3.1 DPB 数组（固定小开销）

定义在 `libavcodec/h264dec.h`：

```c
#define H264_MAX_PICTURE_COUNT 36

typedef struct H264Context {
    ...
    H264Picture DPB[H264_MAX_PICTURE_COUNT];
    ...
};
```

`H264Picture` 只持有指针和元数据（`AVFrame *f`、`ThreadFrame`、POC/参考帧信息等），**不直接持有像素数据**。像素数据在 `AVFrame->buf[]` 里。

实测大小（验证方法见第 5 节）：

```
sizeof(H264Picture)      = 760 bytes
H264_MAX_PICTURE_COUNT   = 36
sizeof(H264Context)      = 754104 bytes  (~736 KB)
sizeof(DPB array)        = 27360 bytes   (~26 KB)
```

即 DPB 数组约 **26 KB**，占 `H264Context` 的约 3.6%，与一帧 1080p NV12（约 3 MB）相比可以忽略。

`H264Picture` 的完整字段类型与实测布局（`h264dec.h:114-171`）：

| 字段 | 类型 | size (bytes) | offset |
|---|---|---|---|
| `f` | `AVFrame *` | 8 | 0 |
| `tf` | `ThreadFrame` | 32 | 8 |
| `f_grain` | `AVFrame *` | 8 | 40 |
| `qscale_table_base` | `int8_t *` | 8 | 48 |
| `qscale_table` | `int8_t *` | 8 | 56 |
| `motion_val_base[2]` | `int16_t (*[2])[2]` | 16 | 64 |
| `motion_val[2]` | `int16_t (*[2])[2]` | 16 | 80 |
| `mb_type_base` | `uint32_t *` | 8 | 96 |
| `mb_type` | `uint32_t *` | 8 | 104 |
| `hwaccel_picture_private` | `void *` | 8 | 112 |
| `ref_index[2]` | `int8_t *[2]` | 16 | 120 |
| `field_poc[2]` | `int[2]` | 8 | 136 |
| `poc` | `int` | 4 | 144 |
| `frame_num` | `int` | 4 | 148 |
| `mmco_reset` | `int` | 4 | 152 |
| `pic_id` | `int` | 4 | 156 |
| `long_ref` | `int` | 4 | 160 |
| `ref_poc[2][2][32]` | `int[2][2][32]` | **512** | 164 |
| `ref_count[2][2]` | `int[2][2]` | 16 | 676 |
| `mbaff` | `int` | 4 | 692 |
| `field_picture` | `int` | 4 | 696 |
| `reference` | `int` | 4 | 700 |
| `recovered` | `int` | 4 | 704 |
| `invalid_gap` | `int` | 4 | 708 |
| `sei_recovery_frame_cnt` | `int` | 4 | 712 |
| `needs_fg` | `int` | 4 | 716 |
| `pps` | `const PPS *` | 8 | 720 |
| `mb_width` | `int` | 4 | 728 |
| `mb_height` | `int` | 4 | 732 |
| `mb_stride` | `int` | 4 | 736 |
| `decode_error_flags` | `atomic_int *` | 8 | 744 |
| `gray` | `int` | 4 | 752 |

合计 **760 bytes**（含 padding）。

要点：

- 所有成员都是**指针、整数或小型元数据数组**，不持有像素数据
- 唯一占比较大的是 `ref_poc[2][2][32]` = **512 bytes**（占 760 的 67%），它只是「参考帧 POC 的索引表」
- 像素数据在 `AVFrame *f` 指向的 `AVFrame->buf[]` 里，是独立分配的，不在 `H264Picture` 结构体内

### 3.2 像素 buffer（真正的大头）

`h264_frame_start()`（`libavcodec/h264_slice.c:477`）在每帧开始解码时：

```c
static int h264_frame_start(H264Context *h)
{
    release_unused_pictures(h, 1);      // 释放非参考帧的 buffer
    ...
    i = find_unused_picture(h);         // 找 !f->buf[0] 的 DPB slot
    ...
    pic = &h->DPB[i];
    ...
    if ((ret = alloc_picture(h, pic)) < 0)   // 分配像素 buffer
        return ret;
    ...
}
```

`alloc_picture()`（`h264_slice.c:188`）：

```c
static int alloc_picture(H264Context *h, H264Picture *pic)
{
    ...
    ret = ff_thread_get_ext_buffer(h->avctx, &pic->tf,
                                   pic->reference ? AV_GET_BUFFER_FLAG_REF : 0);
    ...
}
```

所以真正占用内存的是 `ff_thread_get_ext_buffer()` 分配的 `AVFrame` 像素 buffer，数量取决于「同时活跃的帧」。

`release_unused_pictures()`（`h264_slice.c:118`）：

```c
static void release_unused_pictures(H264Context *h, int remove_current)
{
    for (i = 0; i < H264_MAX_PICTURE_COUNT; i++) {
        if (h->DPB[i].f->buf[0] && !h->DPB[i].reference &&
            (remove_current || &h->DPB[i] != h->cur_pic_ptr)) {
            ff_h264_unref_picture(&h->DPB[i]);
        }
    }
}
```

只有 `reference == 0` 且不是当前帧的 slot 才会被释放，所以「被 `delayed_pic` 引用的帧」会一直占着 buffer。

### 3.3 `delayed_pic` 重排序（关键影响因素）

`h264_select_output_frame()`（`h264_slice.c:1287`）：

```c
h->delayed_pic[pics++] = cur;
if (cur->reference == 0)
    cur->reference = DELAYED_PIC_REF;
...
if (out_of_order || pics > h->avctx->has_b_frames) {
    out->reference &= ~DELAYED_PIC_REF;   // 真正输出，释放引用
    ...
}
```

也就是说，`delayed_pic` 中最多保留 **`has_b_frames + 1`** 个帧的 buffer，直到数量超过 `has_b_frames` 才开始输出。

而 `has_b_frames` 会被 SPS 抬高（`h264_slice.c:1300`）：

```c
if (sps->bitstream_restriction_flag || h->avctx->strict_std_compliance >= FF_COMPLIANCE_STRICT) {
    h->avctx->has_b_frames = FFMAX(h->avctx->has_b_frames, sps->num_reorder_frames);
}
```

例如 `num_reorder_frames = 4` 时，`delayed_pic` 最多保留 5 帧 → 1080p 下约 **15 MB**。

## 4. I-frame-only 模式下的实际行为

### 4.1 被 skip 的 P/B 帧不分配 buffer

`decode_slice_header()`（`h264_slice.c:2136`）的 skip 判断位于 `h264_field_start()`（`h264_slice.c:2164`）之前：

```c
if (h->current_slice == 0 && !h->first_field) {
    if (
        (skip_frame >= AVDISCARD_NONREF && !h->nal_ref_idc) ||
        (skip_frame >= AVDISCARD_BIDIR  && sl->slice_type_nos == AV_PICTURE_TYPE_B) ||
        (skip_frame >= AVDISCARD_NONINTRA && sl->slice_type_nos != AV_PICTURE_TYPE_I) ||
        ...) {
        return 0;   // 不进入 h264_field_start
    }
}
```

结果：

- 不调用 `h264_frame_start()` → **不分配像素 buffer**
- 不更新 POC、不执行 MMCO、不进入 DPB

另外，非参考 NAL 在 `decode_nal_units()`（`h264dec.c:632`）里直接 `continue`，更早被跳过。

### 4.2 IDR 会清空 DPB

`decode_nal_units()`（`h264dec.c:642`）：

```c
case H264_NAL_IDR_SLICE:
    ...
    if (!idr_cleared) {
        idr(h);            // ← 清空 DPB
    }
    idr_cleared = 1;
    h->has_recovery_point = 1;
case H264_NAL_SLICE:
    ...
    ff_h264_queue_decode_slice(h, nal);
```

`idr(h)`（`h264dec.c:445`）：

```c
static void idr(H264Context *h)
{
    ff_h264_remove_all_refs(h);
    h->poc.prev_frame_num        = 0;
    h->poc.prev_frame_num_offset = 0;
    h->poc.prev_poc_msb          = 1<<16;
    h->poc.prev_poc_lsb          = -1;
    for (i = 0; i < FF_ARRAY_ELEMS(h->last_pocs); i++)
        h->last_pocs[i] = INT_MIN;
}
```

这一步与 `skip_frame` 无关，IDR 一到就执行。

### 4.3 当前内存占用的构成

| 项 | 大小（1080p NV12） |
|---|---|
| DPB 数组 | ~26 KB（固定） |
| 当前 IDR 的像素 buffer | ~3 MB |
| `delayed_pic` 保留的 I 帧 | 最多 `has_b_frames` 帧，每帧 ~3 MB |
| `H264Context` 其它固定结构 | ~736 KB（固定） |

所以 I-frame-only 下：

- P/B 的 buffer 已经省掉
- 剩余可优化的大头是 **`delayed_pic` 保留的 I 帧**

## 5. DPB 数组大小的验证方法

### 5.1 编译期验证（已实测）

写一个最小 C 程序：

```c
// sizeof_h264pic.c
#include <stdio.h>
#include "libavcodec/h264dec.h"

int main(void)
{
    printf("sizeof(H264Picture)      = %zu bytes\n", sizeof(H264Picture));
    printf("H264_MAX_PICTURE_COUNT   = %d\n", H264_MAX_PICTURE_COUNT);
    printf("sizeof(H264Context)      = %zu bytes\n", sizeof(H264Context));
    printf("sizeof(DPB array)        = %zu bytes (%zu KB)\n",
        sizeof(H264Picture) * H264_MAX_PICTURE_COUNT,
        sizeof(H264Picture) * H264_MAX_PICTURE_COUNT / 1024);
    return 0;
}
```

编译并运行（在 `ohos_compile` 根目录）：

```bash
gcc -I third_party/ffmpeg \
    -I out/standard/src/gen/third_party/ffmpeg/include \
    -I third_party/ffmpeg/libavcodec \
    sizeof_h264pic.c -o sizeof_h264pic

./sizeof_h264pic
```

实测输出：

```
sizeof(H264Picture)      = 760 bytes
H264_MAX_PICTURE_COUNT   = 36
sizeof(H264Context)      = 754104 bytes
sizeof(DPB array)        = 27360 bytes (26 KB)
```

> 说明：`out/standard/src/gen/third_party/ffmpeg/include/config.h` 是构建生成的配置头，编译时需要一起加入 include 路径。

#### 字段级布局验证

如需查看每个字段的类型、大小和偏移：

```c
#include <stdio.h>
#include <stddef.h>
#include "libavcodec/h264dec.h"

#define P(field) printf("%-28s type-size=%-4zu offset=%-4zu\n", #field, \
                        sizeof(((H264Picture *)0)->field), offsetof(H264Picture, field))

int main(void)
{
    printf("sizeof(H264Picture) = %zu bytes\n\n", sizeof(H264Picture));
    P(f);
    P(tf);
    P(ref_poc);   /* 最大的字段: int[2][2][32] = 512 bytes */
    P(reference);
    P(poc);
    P(gray);
    return 0;
}
```

编译方式同上（在 `ohos_compile` 根目录）：

```bash
gcc -I third_party/ffmpeg \
    -I out/standard/src/gen/third_party/ffmpeg/include \
    -I third_party/ffmpeg/libavcodec \
    layout_h264pic.c -o layout_h264pic

./layout_h264pic
```

完整字段布局见 3.1 节。

### 5.2 运行时验证

| 方法 | 命令/观察点 |
|---|---|
| 进程内存 | `adb shell dumpsys meminfo <pid>`，对比开启/关闭 I-frame-only |
| 堆明细 | `adb shell cat /proc/<pid>/smaps`，观察 `libavcodec` 相关匿名映射 |
| 帧 buffer 数 | 在 `alloc_picture()` / `release_unused_pictures()` 加临时日志，统计并发 buffer 数 |
| `delayed_pic` 深度 | 在 `h264_select_output_frame()` 打印 `pics` 和 `has_b_frames` |

## 6. 可优化点

### 6.1 方案 A（推荐）：I-frame-only 时设置 `output_decode_order = 1`

OHOS 对 ffmpeg 打了补丁，宏 `OHOS_H264_OUTPUT_DECODE_ORDER` 已在 `third_party/ffmpeg/BUILD.gn:207` 启用。

`h264_select_output_frame()`（`h264_slice.c:1296`）：

```c
#ifdef OHOS_H264_OUTPUT_DECODE_ORDER
    if (h->output_in_decode_order) {
        h->next_output_pic = h->cur_pic_ptr;
        if (h->cur_pic_ptr->poc != INT_MIN) {
            h->next_outputed_poc = h->cur_pic_ptr->poc;
        }
        av_log(h->avctx, AV_LOG_DEBUG, "Output in decode order: poc=%d\n", h->cur_pic_ptr->poc);
        return 0;   // ← 绕过 delayed_pic
    }
#endif
```

设置方式与现有 `ConfigureThread()` 里的写法一致：

```cpp
av_opt_set(avCodecContext_.get(), "output_decode_order", "1", AV_OPT_SEARCH_CHILDREN);
```

效果：

- `delayed_pic` 不参与，每帧立即输出
- 像素 buffer 降到 1 帧
- I-frame-only 下只有 IDR，显示顺序 = 解码顺序，不影响正确性
- 同时规避 non-IDR I 帧 POC 异常导致的输出顺序问题

### 6.2 方案 B：`has_b_frames = 0`（不推荐）

会被 SPS 的 `num_reorder_frames` 覆盖（`h264_slice.c:1300`），不可靠。

### 6.3 方案 C：减少 fcodec output buffer 池

`fcodec.cpp:50-51`：

```cpp
constexpr int32_t DEFAULT_OUT_SURFACE_CNT = 4;
constexpr int32_t DEFAULT_OUT_BUFFER_CNT = 3;
```

I-frame-only 输出帧率低，理论上可以减到 2，但属于 fcodec 层，需要评估上层消费速度，收益不如方案 A 直接。

### 6.4 不建议：修改 `H264_MAX_PICTURE_COUNT`

- 收益仅 26 KB 级别
- 需要改 ffmpeg 源码，影响所有 H.264 场景
- 不会减少已分配的像素 buffer

## 7. 验证清单

采用方案 A 后建议验证：

1. 输出帧数与 PTS 顺序与修改前一致
2. 1080p 流下解码器内存下降幅度
3. non-IDR I 帧场景下的输出顺序
4. Stop → Start 后 `skip_frame` / `output_decode_order` 是否仍然生效
5. 与 SFD `ShouldDropFrame` 的 pre-drop 是否叠加正常（多帧同包场景）

## 8. 参考代码位置

| 内容 | 位置 |
|---|---|
| DPB 数组定义 | `third_party/ffmpeg/libavcodec/h264dec.h:49`、`:349` |
| `H264Picture` 结构 | `third_party/ffmpeg/libavcodec/h264dec.h:114` |
| 像素 buffer 分配 | `third_party/ffmpeg/libavcodec/h264_slice.c:188`、`:477` |
| 非参考帧释放 | `third_party/ffmpeg/libavcodec/h264_slice.c:118` |
| `delayed_pic` 重排序 | `third_party/ffmpeg/libavcodec/h264_slice.c:1287` |
| `has_b_frames` 抬高 | `third_party/ffmpeg/libavcodec/h264_slice.c:1300` |
| skip 判断 | `third_party/ffmpeg/libavcodec/h264_slice.c:2136` |
| IDR 清空 DPB | `third_party/ffmpeg/libavcodec/h264dec.c:445`、`:642` |
| `output_decode_order` 选项 | `third_party/ffmpeg/libavcodec/h264dec.c:1115` |
| OHOS 补丁宏 | `third_party/ffmpeg/BUILD.gn:207` |
| fcodec skip_frame 配置 | `services/engine/codec/video/fcodec/fcodec.cpp`（`ConfigureThread`） |
