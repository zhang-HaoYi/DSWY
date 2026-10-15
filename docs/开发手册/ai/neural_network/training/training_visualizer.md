# training_visualizer

> 模块文件：include/AI/neural_network/training/training_visualizer.h（声明）+ src/AI/neural_network/training/training_visualizer.cpp（实现）
> 职责：把 TrainResult 里的训练曲线与评估数据落成 CSV、PNG 图表和 JSON 报告，OpenCV 缺席时降级为纯数据文件。
> 交叉链接：[../README.md](../README.md)、[dag_trainer.md](./dag_trainer.md)、[training_metrics_collector.md](./training_metrics_collector.md)、[confusion_matrix_calculator.md](./confusion_matrix_calculator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

TrainingVisualizer 是训练收尾的产出层。它读 TrainResult（[dag_trainer.md](./dag_trainer.md) 定义）里的曲线与评估数据，按 VisualizationConfig 的开关逐项出图，另出一份 JSON 报告。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 出图、出 CSV、出报告 | 本模块 | 全部 void 返回，错误内部消化 |
| 数据来源 | TrainResult | 由 [training_metrics_collector.md](./training_metrics_collector.md) 填充 |
| 曲线与矩阵计算 | [confusion_matrix_calculator.md](./confusion_matrix_calculator.md) | 本模块只画不算 |
| 绘图引擎 | CV::plot（CV/plot/plot.h） | 仅 USE_OPENCV 编译时参与 |

编译开关：OpenCV 相关代码全部包在 `#ifdef USE_OPENCV` 里。没有 USE_OPENCV 时仍会写 CSV 数据文件和 JSON 报告，不产 PNG。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/training_visualizer.h"
```

头文件引入树：

```text
training_visualizer.h
├── #include "AI/neural_network/training/dag_trainer.h"               → TrainConfig::VisualizationConfig / TrainResult
├── #include "AI/neural_network/training/training_metrics_collector.h"
├── #ifdef USE_OPENCV → <opencv2/opencv.hpp>
└── <string> <vector> <filesystem>
```

实现文件追加引入 message/print.hpp、`<fstream>`、`<iomanip>`、`<filesystem>`，USE_OPENCV 时再加 `<opencv2/highgui.hpp>` 与 `CV/plot/plot.h`（本库的绘图封装，返回 `mylib::result<T, CV::cv_error>`）。链接目标：静态库 `mylib_ai_neural_network`，USE_OPENCV 构建另需 OpenCV 与 CV::plot。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| TrainingVisualizer | 本模块 | 可视化器类 |
| TrainConfig::VisualizationConfig | [dag_trainer.md](./dag_trainer.md) | 六个图表开关，confusion_matrix 另带 normalized |
| TrainResult 及其嵌套结构 | [dag_trainer.md](./dag_trainer.md) | 数据源 |

构造函数：

```cpp
explicit TrainingVisualizer(const TrainConfig::VisualizationConfig& vis_cfg);
```

⚠️ vis_cfg_ 是 const 引用成员，不拷贝。VisualizationConfig 必须比 TrainingVisualizer 活得久，常规做法是栈上用训练配置构造、函数返回前一起销毁。

## 4. API 参考

### 4.1 generate_all

```cpp
void generate_all(const TrainResult& result,
                  const std::string& output_dir,
                  const std::string& model_name);
```

| 参数 | 说明 |
|---|---|
| result | 训练结果 |
| output_dir | 输出目录，不存在时 create_directories 创建 |
| model_name | 当前实现未使用 |

按开关逐项出图（文件名固定）：

| 开关 | 输出 | 额外条件 |
|---|---|---|
| vis_cfg_.loss_curve.enabled | loss_curve.png / loss_curve.csv | 无 |
| vis_cfg_.accuracy_curve.enabled | accuracy_curve.png / accuracy_curve.csv | train_accuracies 非空 |
| vis_cfg_.lr_curve.enabled | lr_curve.png / lr_curve.csv | learning_rates 非空 |
| vis_cfg_.confusion_matrix.enabled | confusion_matrix.png | 无（矩阵空则绘图函数自返） |
| vis_cfg_.pr_curve.enabled | pr_curve.png / pr_curve.csv | 无（数据空则绘图函数自返） |
| vis_cfg_.f1_curve.enabled | f1_curve.png / f1_curve.csv | 无 |

USE_OPENCV 时额外产出 summary.png：把本轮已成功落盘的曲线图拼成 1600x1000、两列的汇总图，图表结构重建后交给 CV::plot::draw_charts。收尾打印 `TrainingVisualizer: 可视化已生成到 <dir>`。

### 4.2 plot_loss_curve

```cpp
void plot_loss_curve(const std::vector<float>& train_losses,
                     const std::vector<float>& val_losses,
                     const std::vector<int>& val_epochs,
                     const std::string& output_path);
```

先写 CSV（表头 `epoch,train_loss`，epoch 从 1 起，只含训练序列）。USE_OPENCV 时 train_losses 非空才画 PNG（900x500），训练曲线用下标当 x，验证曲线按 val_epochs 定位，val_losses 与 val_epochs 取短者对齐。无失败分支。

### 4.3 plot_accuracy_curve

```cpp
void plot_accuracy_curve(const std::vector<float>& train_accuracies,
                         const std::vector<float>& val_accuracies,
                         const std::vector<int>& val_epochs,
                         const std::string& output_path);
```

CSV 表头 `epoch,accuracy`，只写训练序列。USE_OPENCV 时画 PNG（900x500）。⚠️ val_accuracies 与 val_epochs 在绘图路径里未被使用，准确率图只有 Train 一条线。无失败分支。

### 4.4 plot_lr_curve

```cpp
void plot_lr_curve(const std::vector<float>& learning_rates,
                   const std::string& output_path);
```

CSV 表头 `epoch,learning_rate`。USE_OPENCV 时画 PNG（900x400），单序列。无失败分支。

### 4.5 plot_confusion_matrix

```cpp
void plot_confusion_matrix(const TrainResult::ConfusionMatrix& cm,
                           const std::string& output_path,
                           bool normalized = true);
```

cm.matrix 为空直接返回，不产任何文件（混淆矩阵没有 CSV）。USE_OPENCV 时画热力图 PNG（700x600），class_names 非空则作行列标签。

⚠️ normalized 参数已失效：迁移到 CV::plot 后由绘图模块按全局最大值统一渐变着色，不再支持按行归一化，参数仅为接口兼容保留。

### 4.6 plot_pr_curve / plot_f1_curve

```cpp
void plot_pr_curve(const TrainResult::PrCurveData& pr_data, const std::string& output_path);
void plot_f1_curve(const TrainResult::F1CurveData& f1_data, const std::string& output_path);
```

| 方法 | 空数据判据 | CSV 表头 | PNG 尺寸 | 标题 |
|---|---|---|---|---|
| plot_pr_curve | precision 空则返回 | `recall,precision,threshold` | 700x600 | `Precision-Recall Curve (AP=…)` |
| plot_f1_curve | f1_scores 空则返回 | `threshold,f1_score` | 700x500 | `F1 Curve (Best F1=…)` |

标题里的数值取 std::to_string 后截前 5 个字符。无失败分支。

### 4.7 generate_report

```cpp
void generate_report(const TrainResult& result,
                     const TrainConfig& config,
                     const std::string& output_dir,
                     const std::string& model_name);
```

建目录后只调 save_json_report，输出 `output_dir + "/" + model_name + "_report.json"`。

⚠️ 头注释写"JSON + Markdown + CSV"，实现只产 JSON。save_markdown_report 是私有方法且没有任何调用点，Markdown 报告实际不可达，列入待确认清单。CSV 由各 plot_* 函数顺带产出。

## 5. 行为详解

### 5.1 错误码对照

| 接口 | 失败分支 |
|---|---|
| 全部公开方法 | 无，返回 void |

文件打不开静默返回；图表绘制失败由 save_chart_image 打一行 `TrainingVisualizer: <图表名> 绘制失败: <消息>` 警告后继续。头注释明确"全程无异常"。

### 5.2 输出文件矩阵

| 方法 | CSV | PNG（USE_OPENCV） | JSON |
|---|---|---|---|
| plot_loss_curve | loss 侧 | loss_curve.png | 否 |
| plot_accuracy_curve | accuracy 侧 | accuracy_curve.png | 否 |
| plot_lr_curve | lr 侧 | lr_curve.png | 否 |
| plot_confusion_matrix | 无 | confusion_matrix.png | 否 |
| plot_pr_curve | PR 侧 | pr_curve.png | 否 |
| plot_f1_curve | F1 侧 | f1_curve.png | 否 |
| generate_report | 无 | 无 | <model_name>_report.json |

CSV 路径由 output_path 去掉最后一个点之后的部分再加 ".csv"。output_path 不含点时取全串再追加 ".csv"。

### 5.3 CSV 与 JSON 的格式口径

CSV：首行表头逗号分隔，数值行 `std::fixed` 六位小数，不加引号、不转义逗号，表头都是固定 ASCII 字段名。

JSON 报告字段（手写文本，非序列化库）：

| 字段 | 来源 |
|---|---|
| model_name | config.model_name |
| epochs / batch_size / learning_rate / optimizer | config 同名字段 |
| final_loss | result.final_loss |
| timing.total_seconds / timing.avg_epoch_seconds | result.timing |
| exported_files | result.exported_files 字符串数组 |

⚠️ 字符串直接拼进 JSON，不转义引号和反斜杠。model_name 或导出路径含特殊字符会产出非法 JSON。

### 5.4 降级行为（无 USE_OPENCV）

CSV 与 JSON 照常产出，所有 PNG 跳过，generate_all 仍会打印"可视化已生成"。summary 拼版整体不编译。判空逻辑（train 空则不画、pr 空则返回等）都在 USE_OPENCV 块内或函数入口，降级时 CSV 为空表也照写。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 一键出图与报告

```cpp
#include "AI/neural_network/training/training_visualizer.h"

#include <string>

using AI::neural_network::training::TrainConfig;
using AI::neural_network::training::TrainResult;
using AI::neural_network::training::TrainingVisualizer;

void render_outputs(const TrainConfig& cfg,
                    const TrainResult& result,
                    const std::string& out_dir) {
    TrainingVisualizer visualizer(cfg.vis_cfg);   // vis_cfg 引用别悬空
    visualizer.generate_all(result, out_dir, "model_v1");
    visualizer.generate_report(result, cfg, out_dir, "model_v1");
}
```

### 6.2 单独画 PR 曲线

```cpp
#include "AI/neural_network/training/training_visualizer.h"

#include <string>

using AI::neural_network::training::TrainConfig;
using AI::neural_network::training::TrainResult;
using AI::neural_network::training::TrainingVisualizer;

void plot_pr_only(const TrainConfig::VisualizationConfig& vis_cfg,
                  const TrainResult::PrCurveData& pr,
                  const std::string& path) {
    TrainingVisualizer visualizer(vis_cfg);
    visualizer.plot_pr_curve(pr, path);   // precision 为空时什么都不产出
}
```

## 7. 常见问题

**Q：没装 OpenCV 能用吗？**

能。USE_OPENCV 未定义时只产 CSV 和 JSON 报告，PNG 全部跳过。要图就带上 OpenCV 与 CV::plot 重新编译。

**Q：generate_report 出的 Markdown 在哪？**

没有 Markdown。实现只写 JSON，save_markdown_report 没有调用点，注释里的"JSON + Markdown + CSV"与代码不符。

**Q：normalized=true 为什么矩阵配色没按行归一？**

该参数已不生效。CV::plot 统一按矩阵全局最大值渐变着色，想按行归一得在调用前自己缩放矩阵数据。

**Q：验证集曲线怎么进图？**

损失图支持：val_losses 与 val_epochs 都非空时画第二条线，按实际 epoch 定位。准确率图的两个 val 参数目前被忽略，只有训练曲线。

**Q：输出路径怎么定？**

PNG/CSV 用 output_path 原路径（CSV 换扩展名），报告用 `output_dir/model_name_report.json`。目录不存在会自动建，文件打不开静默跳过，留意日志里缺图的情况。

**Q：为什么 summary.png 有时少几张图？**

拼版只收本轮真正落盘的 PNG，逐项检查文件是否存在。某张图数据为空或绘制失败，summary 里就没有它。
