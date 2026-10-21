# letterbox

> 模块文件：include/AI/neural_network/data/letterbox.h（声明）+ src/AI/neural_network/data/letterbox.cpp（实现）
> 职责：YOLOv8 letterbox 正向变换（BGR 图 → NCHW float）与检测框逆变换（画布系 → 原图像素），训练推理共用。
> 交叉链接：[../README.md](../README.md)、[detect_dataset.md](./detect_dataset.md)、[../inference/post_processor.md](../inference/post_processor.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

letterbox 把任意尺寸的 BGR 图等比缩放进正方形画布，四周补 114 灰边，输出网络要的 NCHW float。逆变换把网络输出的归一化框还原回原图像素坐标。数值口径与 [detect_dataset.md](./detect_dataset.md) 原 load_and_letterbox 逐位一致。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 正向 letterbox、逆变换 | 本模块 | 纯函数 + 元数据结构 |
| 数据集内图像预处理 | [detect_dataset.md](./detect_dataset.md) | 调用本模块 |
| 检测框解码 | [../inference/post_processor.md](../inference/post_processor.md) | 解码后用本模块还原坐标 |

不依赖 OpenCV，输入输出都是裸指针与标准容器，USE_OPENCV 未启用也能编译。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/data/letterbox.h"
```

头文件引入树：

```text
letterbox.h
├── #include "mylib/result.hpp"
├── #include "AI/neural_network/core/aligned_allocator.h"   → core::aligned_vector<float>
└── <cstddef> <cstdint>
```

实现文件追加引入 `<algorithm>`（std::min/max）。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::data`。

### 3.1 letterbox_meta

| 字段 | 默认值 | 说明 |
|---|---|---|
| scale | 1.0f | 等比缩放系数（画布像素 / 原图像素） |
| pad_x / pad_y | 0.0f | 水平/垂直 padding 像素（画布系） |
| orig_w / orig_h | 0 | 原图宽高（像素） |
| canvas_size | 0 | 画布边长（img_size） |

### 3.2 pixel_box

| 字段 | 默认值 | 说明 |
|---|---|---|
| l / t / r / b | 0.0f | 原图像素坐标框（逆变换输出，已钳制） |

## 4. API 参考

### 4.1 letterbox_bgr_to_nchw

```cpp
mylib::result<core::aligned_vector<float>> letterbox_bgr_to_nchw(
    const uint8_t* bgr, int width, int height, size_t img_size,
    letterbox_meta& meta);
```

| 参数 | 说明 |
|---|---|
| bgr | HWC 布局 uint8 BGR 像素，长度 width*height*3 |
| width / height | 原图尺寸（像素） |
| img_size | 画布边长（如 640） |
| meta | 输出参数，回填变换元数据 |

成功值：长度 3*img_size*img_size 的 NCHW float 数组，通道序 RGB，值域 [0,1]。失败值：

| 失败点 | 返回 |
|---|---|
| bgr 为空、宽或高 <=0、img_size==0 | `invalid_argument`，消息 `letterbox_bgr_to_nchw: 非法输入（空指针或宽高/目标尺寸 <= 0）` |

### 4.2 compute_letterbox_meta

```cpp
letterbox_meta compute_letterbox_meta(int width, int height, size_t img_size);
```

纯算术推导画布映射 meta（不触碰像素），2026-10-20 为「letterbox 移入 worker」场景新增：`AsyncInferenceEngine::submit_frame` 消费方（如 run_yolov8）在主线程用它拿到与 worker 内实际变换完全一致的 meta 画框，无需持有 letterbox 输出。**与 `letterbox_bgr_to_nchw` 回填的 meta 构成单一事实源、位级一致契约**（正向函数内部即调用本助手）。非法输入（宽高 <=0 或 img_size==0）返回占位默认 meta（scale=1、pad=0、orig/canvas=0），不报错。无失败分支。

### 4.3 unletterbox

```cpp
pixel_box unletterbox(const letterbox_meta& meta,
                      float l, float t, float r, float b);
```

| 参数 | 说明 |
|---|---|
| meta | 正向变换回填的元数据 |
| l/t/r/b | 画布系归一化框（各 0~1） |

还原公式（与实现一致）：`原图坐标 = (归一化值 × canvas_size − pad) / scale`，随后钳制到 [0,orig_w]×[0,orig_h]。scale <= 0 时按 1.0 处理。无失败分支。

### 4.4 map_box_back

```cpp
void map_box_back(const letterbox_meta& meta,
                  float l, float t, float r, float b,
                  int& x1, int& y1, int& x2, int& y2);
```

unletterbox 的整数版：四舍五入（+0.5 后截断）输出 x1/y1/x2/y2。无失败分支。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| letterbox_bgr_to_nchw | `invalid_argument`（非法输入） |
| compute_letterbox_meta | 无（非法输入返回占位默认 meta） |
| unletterbox / map_box_back | 无 |

### 5.2 正向变换数值口径

| 步骤 | 口径 |
|---|---|
| 缩放 | `scale = img_size / max(width, height)`（**几何三行由 `compute_letterbox_meta` 单源推导**） |
| 有效区 | `new_w = int(width × scale)`、`new_h = int(height × scale)`，截断取整 |
| 居中 | `pad_x = int((img_size − new_w) / 2)`、pad_y 同理，截断取整 |
| padding | 预填 114/255 灰色 |
| 采样 | 最近邻：源行 `nh × height / new_h`、源列 `nw × width / new_w`（整数除法） |
| 通道 | BGR → RGB（源通道 2−c） |
| 归一 | 像素值 / 255.0f |

奇数差值时多余像素留在画布的下边与右边。采样区为 0（极端宽高比导致 new_w/new_h 截断成 0）时不算错误，返回纯灰底图。

### 5.3 逆变换与钳制

unletterbox 先乘 canvas_size 还原画布像素，减 pad、除 scale 回原图系，最后钳制到原图边界。画布系归一化值超出 [0,1] 也不会越出原图范围。meta 必须来自同一次正向变换，混用不同图的 meta 会得到错误坐标。

### 5.4 内存与边界

输出 buffer 用 core::aligned_vector<float>。写入目标下标由 c、nh+pad_y、nw+pad_x 组合，合法输入下恒在界内；源下标带 `< width*height*3` 守卫，越界格保持灰底值。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 正向变换

```cpp
#include "AI/neural_network/data/letterbox.h"

#include <cstdint>
#include <vector>

using AI::neural_network::data::letterbox_bgr_to_nchw;
using AI::neural_network::data::letterbox_meta;

int preprocess(const std::vector<uint8_t>& bgr, int w, int h) {
    letterbox_meta meta;
    auto out = letterbox_bgr_to_nchw(bgr.data(), w, h, 640, meta);
    return out.ok() ? static_cast<int>(out.value().size()) : -1;
}
```

### 6.2 检测框还原原图坐标

```cpp
#include "AI/neural_network/data/letterbox.h"

using AI::neural_network::data::letterbox_meta;
using AI::neural_network::data::map_box_back;
using AI::neural_network::data::pixel_box;
using AI::neural_network::data::unletterbox;

pixel_box to_original(const letterbox_meta& meta,
                      float l, float t, float r, float b) {
    return unletterbox(meta, l, t, r, b);   // 已钳制到原图边界
}

void to_int_box(const letterbox_meta& meta,
                float l, float t, float r, float b,
                int& x1, int& y1, int& x2, int& y2) {
    map_box_back(meta, l, t, r, b, x1, y1, x2, y2);
}
```

## 7. 常见问题

**Q：padding 为什么是 114？**

YOLOv8 的约定灰底值 114（uint8），归一化后写入输出的是 114/255。

**Q：meta 从哪来？**

letterbox_bgr_to_nchw 的输出参数。逆变换必须配同一次正向的 meta，换图要重新回填。只想拿 meta 不做像素变换时用 `compute_letterbox_meta`（与正向变换位级一致）；letterbox 在异构线程执行（如 AsyncInferenceEngine worker 内）时，绘制侧可用它独立推导映射。

**Q：输入必须是 BGR 吗？**

是。函数名与实现都按 OpenCV 的 HWC BGR 输入，内部交换成 RGB。传 RGB 会得到通道颠倒的图。

**Q：坐标会超出原图吗？**

不会。unletterbox 输出前钳制到 [0,orig_w]×[0,orig_h]，检测框越出画布的部分在原图侧被裁掉。

**Q：img_size 能传非方形尺寸吗？**

不能。img_size 是正方形画布边长，接口不支持宽高不等的画布。
