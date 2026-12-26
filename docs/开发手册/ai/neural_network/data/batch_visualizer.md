# batch_visualizer

> 模块文件：include/AI/neural_network/data/batch_visualizer.h（声明）+ src/AI/neural_network/data/batch_visualizer.cpp（实现）
> 职责：训练批与推理批的可视化拼图，把 CHW float 图像与 GT/预测框（按类别着色）、GT 关键点画成 OpenCV 画布，并提供 Sample 到绘图格式的转换与预览关键点类型。
> 交叉链接：[../README.md](../README.md)、[dataset.md](./dataset.md)、[dswy_dataset.md](./dswy_dataset.md)、[../models/class_palette.md](../models/class_palette.md)、[../training/training_visualizer.md](../training/training_visualizer.md)、[../inference/post_processor.md](../inference/post_processor.md)、[../v3/train.md](../v3/train.md)（T4/T4B：v3 训练批次预览调用侧）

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
| 张量转绘图格式、拼图绘制 | 本模块 | USE_OPENCV 门控；框颜色与 GT 关键点也在本层绘制 |
| 类别颜色派生 | [../models/class_palette.md](../models/class_palette.md) | 按类别数确定性派生调色板；不读不写 class_name.txt |
| 训练预览触发 | [../training/dag_trainer.md](../training/dag_trainer.md)（v1）与 [../v3/train.md](../v3/train.md)（v3，T4） | v1 cfg.visualize / v3 TrainOptions.visualize 开关 |
| 预览关键点收集 | v3 Trainer（T4B） | 从 DswyDataset 元数据取所属关键点并换算到画布系，再交本模块绘制 |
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

实现文件追加引入 AI/neural_network/models/class_palette.h（取色）、<cmath>、<algorithm>，USE_OPENCV 时再加 <cstdio>、<opencv2/imgproc.hpp>。链接目标：静态库 mylib_ai_neural_network，绘制路径需要 OpenCV。

⚠️ 无 OpenCV 分支的桩函数仍以 cv::Mat 作返回类型，而 OpenCV 头只在 USE_OPENCV 分支引入，且桩的 inline 定义与 .cpp 的无宏分支定义重复。未在本环境编译验证，无 OpenCV 构建如何通过列入待确认清单。

## 3. 类型定义

命名空间 AI::neural_network::data，全部为自由函数，无类。

数据格式约定：

| 数据 | 格式 |
|---|---|
| batch_inputs[i] | 该图 CHW float [0,1] 展平，长度 3*img_size² |
| batch_targets[i] | 该图全部 GT 框展平，每 5 个一组 [cls, l, t, r, b]，画布系归一化 |
| batch_detections[i] | 每行 6 元 {l, t, r, b, class_id, confidence}，画布系归一化 |
| batch_keypoints[i] | 该图 GT 关键点列表（struct PreviewKeypoint）；与 batch_inputs[i] 对齐，缺省为空不画 |

PreviewKeypoint（定义在 batch_visualizer.h，USE_OPENCV 内外均可见）：

| 字段 | 类型 | 含义 |
|---|---|---|
| class_id | int | 所属 GT 框类别，决定绘制颜色；负值不画 |
| slot | int | 数据集关键点槽位；负值（无槽位/通识点）不画 |
| x, y | float | 画布系归一化坐标（与 GT 框同坐标系，0..1） |
| visibility | float | 可见性（数据侧 v：0=不存在 1=遮挡 2=准确）；<=0 不画 |
| valid | bool | 数据侧有效性标记；false 不画 |

绘制门禁统一在绘制层执行：valid 为真、visibility > 0、x/y 有限且在 0..1、class_id >= 0、slot >= 0；任一不满足即跳过，不影响其余点与框。保护类/无槽位类/无关键点通道类由数据侧（v3 Trainer + DswyDataset 元数据）不产出有效点。

⚠️ target 的坐标格式是 l,t,r,b（角点），历史注释里个别 cx,yc,w,h 写法已过时，以代码为准。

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

旧签名（无类别数、无关键点，v1 冻结调用方保持可编译）：

```cpp
cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int canvas_size = 1024);
```

v3 使用的带类别数与关键点重载：

```cpp
cv::Mat draw_batch_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints,
    int canvas_size = 1024);
```

| 参数 | 说明 |
|---|---|
| batch_inputs / batch_targets | 逐图 CHW 与 GT 框 |
| img_size | 单图边长（决定 CHW 解释与关键点像素换算） |
| num_classes | 类别数，用于派生调色板；<=0 时按整批 targets 最大 class_id + 1 派生 |
| batch_keypoints | 逐图 GT 关键点，按绘制门禁过滤；空列表等价不画关键点 |
| canvas_size | 拼图画布边长，默认 1024 |

逐图 CHW→BGR、画按类别着色的 GT 框（2px 实线，标签 GT cls=N）、画 GT 关键点（深色描边 + 类色实心圆），再拼进灰底画布。失败或跳过返回空 Mat。

### 4.4 draw_inference_preview

旧签名：

```cpp
cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int canvas_size = 1024);
```

带类别数与关键点重载：

```cpp
cv::Mat draw_inference_preview(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints,
    int canvas_size = 1024);
```

等价于 render_inference_cells 加 compose_grid。GT 框 2px 实线 + GT cls=N；预测框 1px 实线 + pred cls=N xx%（两者同为所属类别色，线宽/标签前缀/置信度用于区分）。旧签名类别数按 targets 与 detections 的最大 class_id + 1 派生。

### 4.5 render_inference_cells

旧签名：

```cpp
std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size);
```

带类别数与关键点重载：

```cpp
std::vector<cv::Mat> render_inference_cells(
    const std::vector<std::vector<float>>& batch_inputs,
    const std::vector<std::vector<float>>& batch_targets,
    const std::vector<std::vector<std::array<float, 6>>>& batch_detections,
    int img_size,
    int num_classes,
    const std::vector<std::vector<PreviewKeypoint>>& batch_keypoints);
```

逐样本渲染原尺寸 BGR 格子，不拼图。CHW 元素不足的样本被跳过，返回数量可能少于 batch_inputs.size()，调用方自行对齐索引。GT 关键点最后画（压在框线上也可见）。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| 全部接口 | 无，空 Mat / 空列表表达失败或跳过 |

### 5.2 绘制口径

| 项 | 口径 |
|---|---|
| CHW→BGR | 通道反序，clamp(值×255, 0, 255) 截断后转 uint8 |
| 非法 CHW | 元素数 < 3*img_size² 时该样本跳过（返回空 Mat 或不入列） |
| 类别颜色 | 调色板由 make_class_palette(class_count) 派生一次；按 class_id 取色，ClassColor(r,g,b) → cv::Scalar(b,g,r)；负 id 归 0；越界 id 用 class_color_at 兜底（上限 1024，超出回退首色） |
| 类别数 | 显式 num_classes 优先；num_classes<=0 时取 targets（推理图为 targets 与 detections）最大 class_id + 1；旧签名即此口径（确定性，同批次同色） |
| GT 框 | 类别色 2px 实线 + 顶部 GT cls=N 文字（同色） |
| 预测框 | 类别色 1px 实线 + 顶部 pred cls=N xx% 文字（置信度乘 100 取整；同色） |
| GT 关键点 | 类别色实心圆（半径 max(3, img_size/80)）+ 1px 深色描边；中心像素取整为 round(x*img_size)；只画通过门禁的点 |
| 关键点门禁 | valid、visibility>0、x/y 有限且 0..1、class_id>=0、slot>=0；不通过即跳过 |
| 坐标 | 归一化值 × img_size 后取整，x1/y1 钳到 0 起，x2/y2 钳到 img_size-1 |
| 颜色确定性 | 同一类别序 + 同一类别数恒同色；不读 class_name.txt、不写颜色到文件 |

> 颜色口径变更（T4B，2026-12-26）：人工验收指出「实时数据集预览仍然不绘制关键点且不同颜色的框没体现」。GT 不再固定绿、预测不再固定红，二者按类别调色板着色；同类别 GT/预测同色，用线宽（2px/1px）、标签前缀（GT / pred）与置信度文字区分。旧签名调用方（v1 dag_trainer 冻结）无需改源码，只随之改变绘制颜色，无关键点。

### 5.3 拼图布局

compose_grid 把 n 张图画进 canvas_size×canvas_size 灰底（114,114,114）：列数 = ceil(√n)，行数 = ceil(n/列数)，每格 canvas/列 × canvas/行，缩放后贴入，右下边缘裁剪。空图跳过但不补位，后续图顺序前移。

### 5.4 编译门控

USE_OPENCV 未定义时头文件提供空实现桩（to_* 返回空列表，draw_* 返回空 Mat，render 返回空列表；新增重载同样有空桩）。调用方通常把调用点也包在 USE_OPENCV 里，见 [../training/dag_trainer.md](../training/dag_trainer.md) §5.5。

### 5.5 关键点来源与训练预览接线（v3）

| 项 | 口径 |
|---|---|
| 数据来源 | DswyDataset::keypoints_for_image(样本下标)，仅 pose 训练（Trainer 持有 dswy_ 指针） |
| 收集时机 | show_batch_preview 触发时才收集（批化与逐样本逃生两条节拍都传本批样本下标）；关态零分配、零窗口 |
| 所属框过滤 | kp.annotation_index 指向 target 行 g，class_id 取 target[g] 的 cls；只取所属点，不取通识点（from_generic） |
| 可见性过滤 | v=absent 跳过；v=1（遮挡）与 v=2（准确）均画 |
| 类别过滤 | 保护类、keypoint_slot<0 的无槽位类、无关键点通道类跳过；slot<0 跳过 |
| 坐标换算 | 与 build_kpt_target 同一 letterbox：scale=img_size/max(iw,ih)，pad_x=(img_size-iw*scale)/2，pad_y 同理；画布像素=x*scale+pad_x；再除以 img_size 归一化 |
| 非 Dswy 数据集 | 纯 det 训练 dswy_ 为空，keypoints 为空，只画按类着色的 GT 框 |
| 验证图 | artifacts 的 draw_inference_preview 已传 trainer.num_classes() 保持多色一致；ValPreviewItem 未携带样本下标，验证图暂不画 GT 关键点（挂账，不改验证图数据面） |

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 训练批预览（带 GT 关键点）

```cpp
#include "AI/neural_network/data/batch_visualizer.h"
#include "AI/neural_network/data/dataset.h"

#ifdef USE_OPENCV
#include <opencv2/highgui.hpp>
#endif

using AI::neural_network::data::Batch;

void preview(const Batch& batch, int img_size, int num_classes,
             const std::vector<std::vector<AI::neural_network::data::PreviewKeypoint>>& kpts) {
#ifdef USE_OPENCV
    auto inputs = AI::neural_network::data::to_batch_inputs(batch.inputs);
    auto targets = AI::neural_network::data::to_batch_targets(batch.targets);
    auto canvas = AI::neural_network::data::draw_batch_preview(
        inputs, targets, img_size, num_classes, kpts, 1024);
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
                  int img_size, int num_classes) {
    auto canvas = draw_inference_preview(inputs, targets, dets, img_size, num_classes, {}, 1024);
    (void)canvas;
}
```

## 7. 常见问题

**Q：target 和 detections 的坐标格式？**

都是画布系归一化 l,t,r,b（0~1）。target 每 5 个一组带类别，detections 每 6 个一组带类别与置信度。

**Q：框为什么不是固定绿/红了？颜色从哪来？**

T4B 起框按类别调色板着色（[../models/class_palette.md](../models/class_palette.md)）：class_id 查表，类别数由调用方传入（旧签名按最大 class_id + 1 派生）。颜色只依赖类别 id 与类别数，确定性派生，不落文件。

**Q：同类的 GT 框和预测框同色，怎么区分？**

GT 为 2px 实线、标签带 GT 前缀；预测为 1px 实线、标签带 pred 前缀与置信度百分比。需要更强区分可看 [../inference/post_processor.md](../inference/post_processor.md) 的数据侧来源。

**Q：关键点为什么没画？**

检查五项门禁：valid、visibility>0、x/y 在 0..1、class_id>=0、slot>=0；另检查数据集是否有 Dswy 关键点元数据、类别是否保护类/无槽位类。纯 det 训练没有 dswy_，不画关键点。

**Q：返回的图数量为什么比样本少？**

CHW 元素数不足的样本被跳过。render_inference_cells 明确返回数量可能缩水，索引对齐要靠调用方记录（[../training/dag_trainer.md](../training/dag_trainer.md) 的 run_inference_vis_ 用 used_indices 同步）。

**Q：没有 OpenCV 会怎样？**

调用点一般同宏短路。头文件的桩分支以 cv::Mat 为返回类型，无宏构建的兼容性已列入待确认清单。

**Q：拼图尺寸固定吗？**

canvas_size 可传，默认 1024。格子大小由样本数自动决定，样本越多每格越小。

**Q：能单独拿一张原尺寸图吗？**

用 render_inference_cells，它跳过拼图直接返回逐样本 Mat。

**Q：旧签名还能用吗？**

能。draw_batch_preview(inputs, targets, img_size, canvas_size)、draw_inference_preview(..., img_size, canvas_size)、render_inference_cells(..., img_size) 保持可编译；v1 冻结调用方无需修改，只是框颜色变为按类多色、无关键点。
