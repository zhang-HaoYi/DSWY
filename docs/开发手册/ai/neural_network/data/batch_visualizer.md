# batch_visualizer

> 模块文件：include/AI/neural_network/data/batch_visualizer.h（声明）+ src/AI/neural_network/data/batch_visualizer.cpp（实现）
> 职责：训练批与推理批的可视化拼图，把 CHW float 图像与 GT/预测框画成 OpenCV 画布，并提供 Sample 到绘图格式的转换。
> 交叉链接：[../README.md](../README.md)、[dataset.md](./dataset.md)、[../training/training_visualizer.md](../training/training_visualizer.md)、[../inference/post_processor.md](../inference/post_processor.md)、[../v3/train.md](../v3/train.md)（T4：v3 训练批次预览调用侧）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

batch_visualizer 是绘图辅助层。to_batch_inputs/to_batch_targets 把 [dataset.md](./dataset.md) 的张量摊平成绘图格式，draw_* 系列把整批图像排成一张预览图。[../training/dag_trainer.md](../training/dag_trainer.md) 的训练预览与推理可视化都调用这里，自身不含绘制逻辑。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 张量转绘图格式、拼图绘制 | 本模块 | USE_OPENCV 门控 |
| 训练预览触发 | [../training/dag_trainer.md](../training/dag_trainer.md)（v1）与 [../v3/train.md](../v3/train.md)（v3，T4） | v1 `cfg.visualize` / v3 `TrainOptions.visualize` 开关 |
| 推理结果生成 | [../inference/post_processor.md](../inference/post_processor.md) | detections 来源 |

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/data/batch_visualizer.h"
```

头文件引入树：

```text
batch_visualizer.h
├── #include "AI/neural_network/core/tensor.h"   → Tensor
└── <vector> <array> <cstddef>
    #ifdef USE_OPENCV → <opencv2/core.hpp> <opencv2/imgproc.hpp>
```

实现文件追加引入 `<cmath>`、`<algorithm>`，USE_OPENCV 时再加 `<opencv2/imgproc.hpp>`。链接目标：静态库 `mylib_ai_neural_network`，绘制路径需要 OpenCV。

⚠️ 无 OpenCV 分支的桩函数仍以 cv::Mat 作返回类型，而 OpenCV 头只在 USE_OPENCV 分支引入，且桩的 inline 定义与 .cpp 的无宏分支定义重复。未在本环境编译验证，无 OpenCV 构建如何通过列入待确认清单。

## 3. 类型定义

命名空间 `AI::neural_network::data`，全部为自由函数，无类。

数据格式约定：

| 数据 | 格式 |
|---|---|
| batch_inputs[i] | 该图 CHW float [0,1] 展平，长度 3*img_size² |
| batch_targets[i] | 该图全部 GT 框展平，每 5 个一组 `[cls, l, t, r, b]`，画布系归一化 |
| batch_detections[i] | 每行 6 元 `{l, t, r, b, class_id, confidence}`，画布系归一化 |

⚠️ 实现里两处旧注释把目标写成 cx,yc,w,h 或 xc,yc,w,h，绘制代码按 l,t,r,b 角点解释，以代码为准。

## 4. API 参考

### 4.1 to_batch_inputs

```cpp
std::vector<std::vector<float>> to_batch_inputs(const std::vector<Tensor>& inputs);
```

逐张量原样拷贝展平。无失败分支。

### 4.2 to_batch_targets

```cpp
std::vector<std::vector<float>> to_batch_targets(const std::vector<Tensor>& targets);
```

| 输入张量 | 输出 |
|---|---|
| 二维 [N,5] 且 N>0 | 全部元素展平 |
| 其他形状 | 空 vector（保留下标对齐） |

无失败分支。

### 4.3 draw_batch_preview

```cpp
cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int canvas_size = 1024);
```

| 参数 | 说明 |
|---|---|
| batch_inputs / batch_targets | 逐图 CHW 与 GT 框 |
| img_size | 单图边长（决定 CHW 解释） |
| canvas_size | 拼图画布边长，默认 1024 |

逐图 CHW→BGR、画绿色 GT 框（标签 `cls=N`），再拼进灰底画布。失败或跳过返回空 Mat。

### 4.4 draw_inference_preview

```cpp
cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int canvas_size = 1024);
```

等价于 render_inference_cells 加 compose_grid：GT 绿框、预测红框（标签 `cls=N xx%`）画完再拼图。

### 4.5 render_inference_cells

```cpp
std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size);
```

逐样本渲染原尺寸 BGR 格子，不拼图。CHW 元素不足的样本被跳过，返回数量可能少于 batch_inputs.size()，调用方自行对齐索引。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| 全部接口 | 无，空 Mat / 空列表表达失败或跳过 |

### 5.2 绘制口径

| 项 | 口径 |
|---|---|
| CHW→BGR | 通道反序，`clamp(值×255, 0, 255)` 截断后转 uint8 |
| 非法 CHW | 元素数 < 3*img_size² 时该样本跳过（返回空 Mat 或不入列） |
| GT 框 | 绿色 2px 矩形 + 顶部 `cls=N` 文字 |
| 预测框 | 红色 2px 矩形 + 顶部 `cls=N xx%`（置信度乘 100 取整显示） |
| 坐标 | 归一化值 × img_size 后取整，x1/y1 钳到 0 起，x2/y2 钳到 img_size-1 |

### 5.3 拼图布局

compose_grid 把 n 张图画进 canvas_size×canvas_size 灰底（114,114,114）：列数 = ceil(√n)，行数 = ceil(n/列数)，每格 `canvas/列 × canvas/行`，缩放后贴入，右下边缘裁剪。空图跳过但不补位，后续图顺序前移。

### 5.4 编译门控

USE_OPENCV 未定义时头文件提供空实现桩（to_* 返回空列表，draw_* 返回空 Mat，render 返回空列表）。调用方通常把调用点也包在 USE_OPENCV 里，见 [../training/dag_trainer.md](../training/dag_trainer.md) §5.5。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 训练批预览

```cpp
#include "AI/neural_network/data/batch_visualizer.h"
#include "AI/neural_network/data/dataset.h"

#ifdef USE_OPENCV
#include <opencv2/highgui.hpp>
#endif

using AI::neural_network::data::Batch;

void preview(const Batch& batch, int img_size) {
#ifdef USE_OPENCV
    auto inputs = AI::neural_network::data::to_batch_inputs(batch.inputs);
    auto targets = AI::neural_network::data::to_batch_targets(batch.targets);
    auto canvas = AI::neural_network::data::draw_batch_preview(
        inputs, targets, img_size, 1024);
    if (!canvas.empty()) {
        cv::imshow("训练样本", canvas);
        cv::waitKey(1);
    }
#endif
}
```

### 6.2 推理对照图

```cpp
#include "AI/neural_network/data/batch_visualizer.h"

#include <array>
#include <vector>

using AI::neural_network::data::draw_inference_preview;
using AI::neural_network::data::to_batch_inputs;
using AI::neural_network::data::to_batch_targets;

// dets[i] 为第 i 张图的 {l,t,r,b,class_id,confidence}（画布系归一化）
void draw_compare(const std::vector<std::vector<float>>& inputs,
                  const std::vector<std::vector<float>>& targets,
                  const std::vector<std::vector<std::array<float, 6>>>& dets,
                  int img_size) {
    auto canvas = draw_inference_preview(inputs, targets, dets, img_size, 1024);
    (void)canvas;
}
```

## 7. 常见问题

**Q：target 和 detections 的坐标格式？**

都是画布系归一化 l,t,r,b（0~1）。target 每 5 个一组带类别，detections 每 6 个一组带类别与置信度。

**Q：返回的图数量为什么比样本少？**

CHW 元素数不足的样本被跳过。render_inference_cells 明确返回数量可能缩水，索引对齐要靠调用方记录（[../training/dag_trainer.md](../training/dag_trainer.md) 的 run_inference_vis_ 用 used_indices 同步）。

**Q：没有 OpenCV 会怎样？**

调用点一般同宏短路。头文件的桩分支以 cv::Mat 为返回类型，无宏构建的兼容性已列入待确认清单。

**Q：拼图尺寸固定吗？**

canvas_size 可传，默认 1024。格子大小由样本数自动决定，样本越多每格越小。

**Q：能单独拿一张原尺寸图吗？**

用 render_inference_cells，它跳过拼图直接返回逐样本 Mat。
