# H.264 软解输出高度（AVFrame->height）来源分析

## 1. 问题背景

fcodec（H.264 软解）配置 `VIDEO_WIDTH=2176`、`VIDEO_HEIGHT=2901`。

实际现象：

- ffmpeg 输出的 `AVFrame` 尺寸是 **2176x2901**
- `AVFrame->crop_top/bottom/left/right` 全是 **0**

需要说明这个 2901 是怎么来的，以及它是否等于码流本身的显示高度。

## 2. 输入信息

### 2.1 上层配置

| 项 | 值 |
|---|---|
| `VIDEO_WIDTH` | 2176 |
| `VIDEO_HEIGHT` | **2901** |

### 2.2 码流 SPS

| 字段 | 值 |
|---|---|
| `pic_width_in_mbs_minus1` | 135 |
| `pic_height_in_map_units_minus1` | 181 |
| `frame_mbs_only_flag` | 1 |
| `frame_cropping_flag` | 1 |
| `crop_left_offset` | 0 |
| `crop_right_offset` | 0 |
| `crop_top_offset` | 0 |
| `crop_bottom_offset` | 5 |
| `chroma_format_idc` | 1（4:2:0） |

### 2.3 ffmpeg 配置

| 项 | 值 |
|---|---|
| `avctx->apply_cropping` | 1（默认） |

## 3. 结论速览

| 项 | 值 |
|---|---|
| SPS coded 高度 | 2912 |
| SPS 自身显示高度 | **2902**（2912 - 10） |
| 配置高度 | 2901 |
| container cropping | **生效**，用配置值覆盖 SPS |
| 最终 `crop_bottom` | 11（SPS 原本是 10） |
| 最终 `AVFrame->height` | **2901** |
| `AVFrame->crop_*` | 0（已被 `apply_cropping` 清零） |

**2901 是配置值，不是码流值。码流真实显示高度是 2902。**

## 4. 完整链路

### 第 1 步：fcodec 把配置写进 `avctx`

`services/engine/codec/video/fcodec/fcodec.cpp` `ConfigureThread()`：

```cpp
void FCodec::ConfigureThread(const Format &format)
{
    avCodecContext_->width = width_;      // 2176
    avCodecContext_->height = height_;    // 2901
    avCodecContext_->thread_count = DEFAULT_THREAD_COUNT;
    ...
}
```

### 第 2 步：ffmpeg 记录为 `from_caller`

`libavcodec/h264dec.c:290-298`：

```c
static int h264_init_context(AVCodecContext *avctx, H264Context *h)
{
    ...
    h->width_from_caller     = avctx->width;    // 2176
    h->height_from_caller    = avctx->height;   // 2901
    ...
}
```

### 第 3 步：SPS 计算 coded 高度

`libavcodec/h264_ps.c:447-457`：

```c
sps->mb_width  = get_ue_golomb(gb) + 1;     // 135 + 1 = 136
sps->mb_height = get_ue_golomb(gb) + 1;     // 181 + 1 = 182

sps->frame_mbs_only_flag = get_bits1(gb);   // 1

...
sps->mb_height *= 2 - sps->frame_mbs_only_flag;
// 182 * (2 - 1) = 182
```

所以：

```
coded_width  = 16 * 136 = 2176
coded_height = 16 * 182 = 2912
```

### 第 4 步：SPS crop 解析

`libavcodec/h264_ps.c:475-513`：

```c
if (sps->crop) {
    unsigned int crop_left   = get_ue_golomb(gb);   // 0
    unsigned int crop_right  = get_ue_golomb(gb);   // 0
    unsigned int crop_top    = get_ue_golomb(gb);   // 0
    unsigned int crop_bottom = get_ue_golomb(gb);   // 5
    int width  = 16 * sps->mb_width;                // 2176
    int height = 16 * sps->mb_height;               // 2912

    if (avctx->flags2 & AV_CODEC_FLAG2_IGNORE_CROP) {
        ...
    } else {
        int vsub   = (sps->chroma_format_idc == 1) ? 1 : 0;      // 1
        int hsub   = (sps->chroma_format_idc == 1 ||
                      sps->chroma_format_idc == 2) ? 1 : 0;      // 1
        int step_x = 1 << hsub;                                  // 2
        int step_y = (2 - sps->frame_mbs_only_flag) << vsub;     // (2-1)<<1 = 2
        ...
        sps->crop_left   = crop_left   * step_x;   // 0
        sps->crop_right  = crop_right  * step_x;   // 0
        sps->crop_top    = crop_top    * step_y;   // 0
        sps->crop_bottom = crop_bottom * step_y;   // 5 * 2 = 10
    }
}
```

此时码流自身显示高度：

```
2912 - 0 - 10 = 2902
```

### 第 5 步：`init_dimensions` 的 container cropping 覆盖

`libavcodec/h264_slice.c:914-953`：

```c
static void init_dimensions(H264Context *h)
{
    const SPS *sps = h->ps.sps;
    int cr = sps->crop_right;      // 0
    int cl = sps->crop_left;       // 0
    int ct = sps->crop_top;        // 0
    int cb = sps->crop_bottom;     // 10
    int width  = h->width  - (cr + cl);      // 2176
    int height = h->height - (ct + cb);      // 2912 - 10 = 2902
    ...
    /* handle container cropping */
    if (h->width_from_caller > 0 && h->height_from_caller > 0     &&   // 2176, 2901
        !sps->crop_top && !sps->crop_left                         &&   // 0, 0
        FFALIGN(h->width_from_caller,  16) == FFALIGN(width,  16) &&   // 2176 == 2176
        FFALIGN(h->height_from_caller, 16) == FFALIGN(height, 16) &&   // 2912 == 2912
        h->width_from_caller  <= width &&
        h->height_from_caller <= height) {                             // 2901 <= 2902
        width  = h->width_from_caller;     // 2176
        height = h->height_from_caller;    // 2901   ← 配置值覆盖 SPS 的 2902
        cl = 0;
        ct = 0;
        cr = h->width - width;             // 0
        cb = h->height - height;           // 2912 - 2901 = 11
    } else {
        h->width_from_caller  = 0;
        h->height_from_caller = 0;
    }

    h->avctx->coded_width  = h->width;     // 2176
    h->avctx->coded_height = h->height;    // 2912
    h->avctx->width        = width;        // 2176
    h->avctx->height       = height;       // 2901
    h->crop_right          = cr;           // 0
    h->crop_left           = cl;           // 0
    h->crop_top            = ct;           // 0
    h->crop_bottom         = cb;           // 11
}
```

关键变化：

```
height:       2902 → 2901
crop_bottom:    10 → 11
```

#### container cropping 生效条件逐项分析

`h264_slice.c:927-943` 的条件一共 8 项，逐项说明：

| # | 条件 | 含义 | 当前流的值 | 结果 |
|---|---|---|---|---|
| 1 | `width_from_caller > 0` | fcodec 配置了 `VIDEO_WIDTH` | 2176 | ✓ |
| 2 | `height_from_caller > 0` | fcodec 配置了 `VIDEO_HEIGHT` | 2901 | ✓ |
| 3 | `!sps->crop_top` | SPS 的 top crop 为 0 | 0 | ✓ |
| 4 | `!sps->crop_left` | SPS 的 left crop 为 0 | 0 | ✓ |
| 5 | `FFALIGN(width_from_caller,16) == FFALIGN(width,16)` | caller 宽度与 crop 后宽度在同一个 16 对齐区间 | 2176 == 2176 | ✓ |
| 6 | `FFALIGN(height_from_caller,16) == FFALIGN(height,16)` | caller 高度与 crop 后高度在同一个 16 对齐区间 | 2912 == 2912 | ✓ |
| 7 | `width_from_caller <= width` | caller 宽度不超过 crop 后宽度 | 2176 <= 2176 | ✓ |
| 8 | `height_from_caller <= height` | caller 高度不超过 crop 后高度 | 2901 <= 2902 | ✓ |

需要注意的两点：

1. **只检查 `crop_top` / `crop_left`，不检查 `crop_bottom` / `crop_right`**
   所以即使 SPS 有底部或右侧 crop，container cropping 仍可能生效，只是会被改写成 `cb` / `cr`。

2. **`FFALIGN(..., 16)` 是 16 对齐比较，不是精确相等**
   配置高度只要落在同一个 16 对齐区间内（2897~2912），都能匹配上。

#### 生效后的行为

```c
width  = h->width_from_caller;    // caller 的宽
height = h->height_from_caller;   // caller 的高
cl = 0;
ct = 0;
cr = h->width - width;            // 剩余部分全部放到 right
cb = h->height - height;          // 剩余部分全部放到 bottom
```

即：**把 caller 的宽高当作最终显示尺寸，把左右/上下 crop 全部转成 right/bottom**。

#### 不生效后的行为

```c
h->width_from_caller  = 0;
h->height_from_caller = 0;
```

同时 `width` / `height` 保持 SPS crop 后的值（本流是 2176x2902），`cl` / `ct` / `cr` / `cb` 保持 SPS 原值（0/0/0/10）。

#### 对当前流的判断

8 项条件全部满足，**container cropping 一定生效**：

```
高度： 2902（SPS）→ 2901（配置）
crop_bottom：10（SPS）→ 11（2912 - 2901）
```

#### 确认方法

##### 方法 1：在 ffmpeg 的 `init_dimensions` 加日志（最直接）

```c
    int container_crop = h->width_from_caller > 0 && h->height_from_caller > 0 &&
                         !sps->crop_top && !sps->crop_left &&
                         FFALIGN(h->width_from_caller, 16) == FFALIGN(width, 16) &&
                         FFALIGN(h->height_from_caller, 16) == FFALIGN(height, 16) &&
                         h->width_from_caller <= width &&
                         h->height_from_caller <= height;

    av_log(h->avctx, AV_LOG_INFO,
           "container_crop=%d caller=%dx%d sps_display=%dx%d final=%dx%d "
           "crop(l=%d,t=%d,r=%d,b=%d) coded=%dx%d\n",
           container_crop, h->width_from_caller, h->height_from_caller,
           h->width - sps->crop_left - sps->crop_right,
           h->height - sps->crop_top - sps->crop_bottom,
           width, height, cl, ct, cr, cb, h->width, h->height);
```

预期输出：

```
container_crop=1 caller=2176x2901 sps_display=2176x2902 final=2176x2901 crop(l=0,t=0,r=0,b=11) coded=2176x2912
```

##### 方法 2：fcodec 侧对比 `avctx` 字段（不改 ffmpeg）

```cpp
AVCODEC_LOGI("crop check: configured=%dx%d coded=%dx%d display=%dx%d delta=%d",
    width_, height_,
    avCodecContext_->coded_width, avCodecContext_->coded_height,
    avCodecContext_->width, avCodecContext_->height,
    avCodecContext_->coded_height - avCodecContext_->height);
```

判断规则：

| 观察 | 结论 |
|---|---|
| `display_h == 配置的 height_`（2901） | container cropping **生效** |
| `display_h != 配置的 height_`（比如 2902） | container cropping **未生效** |
| `delta == 11`（不是 SPS 的 10） | 生效，且改写了 crop_bottom |
| `delta == 10` | 未生效，使用 SPS 的 crop |
| `display_h == coded_h`（2912） | `apply_cropping` 被关闭，或流本身没有 crop |

##### 方法 3：改变配置验证

| 配置 `VIDEO_HEIGHT` | 若 container cropping 生效 | 若未生效 |
|---|---|---|
| 0 | — | 2902 |
| 2901 | 2901 | 2902 |
| 2902 | 2902 | 2902 |
| 2912 | 2912 | 2902 |

只要配置非 0 且输出跟着配置值变化，就说明 container cropping 生效。

##### 方法 4：观察 `AVFrame` 现象

`apply_cropping = 1` 时：

- `AVFrame->height == 配置值` 且 `crop_* == 0`：可能是 container cropping 生效，也可能 SPS 恰好等于配置值
- `AVFrame->height == SPS 显示高度`（2902）且 `crop_* == 0`：container cropping 未生效

单看 `AVFrame` 不够，需要结合 `coded_height`。

##### 方法 5：直接看 `h->height_from_caller`

container cropping 生效时 `h->height_from_caller` 保持 2901；不生效时被清零为 0。但这是 ffmpeg 内部字段，只能在 ffmpeg 内部打印。

#### 如何让 container cropping 不生效

| 方式 | 对应条件 |
|---|---|
| 不配置 `VIDEO_HEIGHT`（或配 0） | 条件 2 不满足 |
| 配置高度超出 16 对齐区间 | 条件 6 不满足 |
| 配置高度大于 SPS 显示高度 | 条件 8 不满足 |
| SPS 有 top/left crop | 条件 3/4 不满足 |

### 第 6 步：crop 写入 AVFrame

`libavcodec/h264_slice.c:514-517`：

```c
pic->f->crop_left   = h->crop_left;      // 0
pic->f->crop_right  = h->crop_right;     // 0
pic->f->crop_top    = h->crop_top;       // 0
pic->f->crop_bottom = h->crop_bottom;    // 11
```

### 第 7 步：`apply_cropping` 实际裁剪

入口 `libavcodec/decode.c:823-838`：

```c
int ff_decode_receive_frame(AVCodecContext *avctx, AVFrame *frame)
{
    ...
    if (avctx->codec_type == AVMEDIA_TYPE_VIDEO) {
        ret = apply_cropping(avctx, frame);
        if (ret < 0)
            goto fail;
    }
    ...
}
```

`libavcodec/decode.c:760-784`：

```c
static int apply_cropping(AVCodecContext *avctx, AVFrame *frame)
{
    ...
    if (!avctx->apply_cropping)          // 1，不跳过
        return 0;

    return av_frame_apply_cropping(frame, avctx->flags & AV_CODEC_FLAG_UNALIGNED ?
                                          AV_FRAME_CROP_UNALIGNED : 0);
}
```

`libavutil/frame.c:1071-1133`：

```c
int av_frame_apply_cropping(AVFrame *frame, int flags)
{
    ...
    desc = av_pix_fmt_desc_get(frame->format);
    ...
    calc_cropping_offsets(offsets, frame, desc);

    /* adjust the offsets to avoid breaking alignment */
    if (!(flags & AV_FRAME_CROP_UNALIGNED)) {
        int log2_crop_align = frame->crop_left ? ff_ctz(frame->crop_left) : INT_MAX;
        int min_log2_align = INT_MAX;
        ...
    }

    for (int i = 0; frame->data[i]; i++)
        frame->data[i] += offsets[i];

    frame->width      -= (frame->crop_left + frame->crop_right);
    frame->height     -= (frame->crop_top  + frame->crop_bottom);
    frame->crop_left   = 0;
    frame->crop_right  = 0;
    frame->crop_top    = 0;
    frame->crop_bottom = 0;

    return 0;
}
```

代入数值：

```
frame->height = 2912 - (0 + 11) = 2901
frame->crop_* = 0
```

## 5. 最终结果

```
AVFrame->width  = 2176
AVFrame->height = 2901
AVFrame->crop_top/bottom/left/right = 0
```

## 6. 汇总图

```
fcodec 配置 VIDEO_HEIGHT = 2901
        │
        ▼
avctx->height = 2901
        │  h264dec.c:297-298
        ▼
h->height_from_caller = 2901
        │
        │  SPS: mb_height=182, coded_height=2912
        │       crop_top=0, crop_bottom=10
        │       → SPS 显示高度 = 2902
        │
        ▼  h264_slice.c:927-943 container cropping
FFALIGN(2901,16)==FFALIGN(2902,16)==2912
2901 <= 2902
crop_top==0 && crop_left==0
        │
        ▼
height = 2901
crop_bottom = 2912 - 2901 = 11
avctx->height = 2901
avctx->coded_height = 2912
        │  h264_slice.c:517
        ▼
frame->crop_bottom = 11
        │  decode.c:835 → frame.c:1129
        ▼
frame->height = 2912 - 11 = 2901
frame->crop_bottom = 0
```

## 7. 三种配置对比

| 配置 `VIDEO_HEIGHT` | container cropping | `crop_bottom` | `AVFrame->height` |
|---|---|---|---|
| 不配置 / 0 | 不生效 | 10（SPS） | 2902 |
| 2902 | 生效，与 SPS 一致 | 10 | 2902 |
| **2901（当前）** | 生效，覆盖 | **11** | **2901（奇数）** |

如果 `avctx->apply_cropping = 0`：

| 配置 | `AVFrame->height` | `crop_bottom` |
|---|---|---|
| 2901 | 2912 | 11 |
| 2902 | 2912 | 10 |
| 不配置 | 2912 | 10 |

## 8. 奇数高度带来的风险

SPS 通过 crop 得到的显示高度一定是偶数（4:2:0 的 `step_y = 2`）。2901 是 container cropping 直接套用配置值造成的，属于 ffmpeg 有意保留的「容器裁剪」能力，但会引入两个下游问题：

### 8.1 UV 拷贝

fcodec 的 `WriteYuvDataStride`（`services/engine/common/codec_utils.cpp:133`）已经做了向上取整：

```c
height = ((height + UV_SCALE_FACTOR - 1) / UV_SCALE_FACTOR) * UV_SCALE_FACTOR;
// 2901 → 2902

// Y: 2901 行
MemWritePlaneDataStride(memory, scaleData[0], scaleLineSize[0], stride, height);

// UV: 2902 / 2 = 1451 行
MemWritePlaneDataStride(memory, scaleData[1], scaleLineSize[1], stride,
    static_cast<int32_t>(height / UV_SCALE_FACTOR));
```

所以拷贝层面 UV 不会少一行。

### 8.2 buffer size 计算

`fcodec.cpp::CalculateBufferSize()`（`fcodec.cpp:743-746`）：

```cpp
const int64_t stride = AlignUp(width_, VIDEO_ALIGN_SIZE);
size = stride * height_ * VIDEO_PIX_DEPTH_YUV / UV_SCALE_FACTOR;
```

代入 `height_ = 2901`：

```
stride * 2901 * 3 / 2 = stride * 4351（整数除法）
```

而 `WriteYuvDataStride` 实际需要：

```
Y  = 2901 行
UV = 1451 行
合计 = 4352 行 × stride
```

**buffer size 少算一个 stride**，buffer 模式下可能出现最后一行 UV 写入越界或失败。

建议按 Y + ceil(height/2) 分开计算：

```cpp
const int64_t stride = AlignUp(width_, VIDEO_ALIGN_SIZE);
size = stride * height_ + stride * ((height_ + 1) / 2);
```

## 9. 参考代码位置

| 内容 | 位置 |
|---|---|
| fcodec 配置 `avctx` 尺寸 | `services/engine/codec/video/fcodec/fcodec.cpp` `ConfigureThread()` |
| ffmpeg 记录 caller 尺寸 | `third_party/ffmpeg/libavcodec/h264dec.c:290-298` |
| `mb_height` / `frame_mbs_only_flag` | `third_party/ffmpeg/libavcodec/h264_ps.c:447-457` |
| SPS crop 解析 | `third_party/ffmpeg/libavcodec/h264_ps.c:475-513` |
| container cropping | `third_party/ffmpeg/libavcodec/h264_slice.c:914-953` |
| `frame->crop_*` 设置 | `third_party/ffmpeg/libavcodec/h264_slice.c:514-517` |
| `apply_cropping` 入口 | `third_party/ffmpeg/libavcodec/decode.c:823-838` |
| `apply_cropping` 实现 | `third_party/ffmpeg/libavcodec/decode.c:760-784` |
| `av_frame_apply_cropping` | `third_party/ffmpeg/libavutil/frame.c:1071-1133` |
| `apply_cropping` 默认值 | `third_party/ffmpeg/libavcodec/options_table.h:384` |
| fcodec UV 拷贝 | `services/engine/common/codec_utils.cpp:133-163` |
| fcodec buffer size 计算 | `services/engine/codec/video/fcodec/fcodec.cpp:741-767` |

## 10. 结论

- 2901 是 **fcodec 配置的 `VIDEO_HEIGHT`**，通过 ffmpeg 的 container cropping 直接透传成输出高度
- 码流本身的显示高度是 **2902**（SPS: 2912 - 10）
- 配置 2901 后，`crop_bottom` 从 10 被覆盖成 11，`apply_cropping` 裁掉 11 行，得到奇数高度 2901
- 2901 是奇数，YUV420 场景下需要关注 buffer size 和 UV 平面的处理
