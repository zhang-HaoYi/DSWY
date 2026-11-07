# dag_trainer

> 模块文件：include/AI/neural_network/training/dag_trainer.h（声明）+ src/AI/neural_network/training/dag_trainer.cpp（实现）
> 职责：DAG 训练流水线，build 构建算子图与损失，run 执行训练循环并串起混合精度、学习率调度、验证测试、可视化与模型导出。
> 交叉链接：[../README.md](../README.md)、[../runtime/dag_builder.md](../runtime/dag_builder.md)、[optimizer.md](./optimizer.md)、[lr_scheduler.md](./lr_scheduler.md)、[grad_scaler.md](./grad_scaler.md)、[model_exporter.md](./model_exporter.md)、[../loss/yolov8_loss.md](../loss/yolov8_loss.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

DAGTrainer 是训练侧的总装层。build() 用 [../runtime/dag_builder.md](../runtime/dag_builder.md) 把 NetworkConfig 变成可执行 DAG 并创建损失；run() 驱动逐 epoch 训练，顺带处理验证、测试、指标、图表与导出。训练循环里前向走 DAG，反向手动逆序调 op->backward()，不走 DAG 的 backward。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| DAG 构建、训练循环、评估编排 | 本模块 | run 内串联各组件 |
| 拓扑、算子实例化、前向路由 | [../runtime/dag_builder.md](../runtime/dag_builder.md)、[../runtime/tensor_router.md](../runtime/tensor_router.md) | 本模块消费其产物 |
| 参数更新 / 学习率 | [optimizer.md](./optimizer.md)、[lr_scheduler.md](./lr_scheduler.md) | 每批 step、每 epoch 调度 |
| 混合精度 loss scaling | [grad_scaler.md](./grad_scaler.md) | 缩放点与解除点由本模块按时序调用 |
| 损失与分配器 | [../loss/yolov8_loss.md](../loss/yolov8_loss.md) | 经 LossRegistry 创建 |
| 指标与图表 | [training_metrics_collector.md](./training_metrics_collector.md)、[training_visualizer.md](./training_visualizer.md) | 训练收尾调用 |
| 导出 | [model_exporter.md](./model_exporter.md) | best/final 两次语义 |

⚠️ 名称冲突：trainer.h 与 dag_trainer.h 在同一命名空间各定义一套 TrainConfig/TrainResult。本手册是 dag_trainer.h 版本（带 ExportConfig、VisualizationConfig 嵌套结构），两个头文件不能进同一编译单元，详见 [trainer.md](./trainer.md) §1。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/training/dag_trainer.h"
```

头文件引入树：

```text
dag_trainer.h
├── #include "mylib/result.hpp"
├── #include "AI/neural_network/core/config.h"        → NetworkConfig / Connection
├── #include "AI/neural_network/core/loss.h"          → LossBase / LossConfig
├── #include "AI/neural_network/data/dataset.h"       → data::Dataset / DataLoader / Batch
├── #include "AI/neural_network/compute/compute_device.h"
├── #include "AI/neural_network/common/nms_config.h" → NMSConfig（using 引入）
└── #include "AI/neural_network/registry/loss_registry.h"
```

头文件注明：loss_registry.h 必须先于任何引入 `AI::neural_network::runtime` 命名空间的头，避免与 loss_registry 里的 runtime::registry 命名空间解析冲突；dag_builder.h 因此只在 .cpp 出现，DAGState 用 PIMPL 前向声明。实现还依赖 runtime（DAGBuilder/DAGBuildResult/TensorRouter）、checkpoint_io、model_exporter、model_manager、optimizer、lr_scheduler、grad_scaler、loss::Yolov8Loss、推理后处理与诊断接口。链接目标：静态库 `mylib_ai_neural_network`。

## 3. 类型定义

命名空间 `AI::neural_network::training`。

| 类型 | 定义位置 | 说明 |
|---|---|---|
| NMSConfig | common/nms_config.h，本头 using 引入 | NMS 配置统一定义 |
| TrainConfig | 本模块 | DAG 训练配置 |
| TrainResult | 本模块 | 训练结果 |
| DAGTrainer | 本模块 | 训练器，禁拷贝，PIMPL 持 DAGState |

### 3.1 TrainConfig（训练基本与优化）

| 字段 | 默认值 | 说明 |
|---|---|---|
| epochs | 100 | 训练轮数 |
| batch_size | 16 | 批大小，DataLoader 用 |
| device | compute::compute_device::CPU | 计算设备，RHI 走 GPU 路径 |
| log_every | 10 | 每 N 批打印，0 关闭 |
| save_every | 0 | 每 N epoch 存检查点，0 关闭 |
| checkpoint_dir | 空 | 检查点目录，空则不存 |
| seed | 42 | 权重初始化与 shuffle 种子 |
| optimizer | "sgd" | sgd/adam/adamw，未识别值按 SGD |
| learning_rate | 0.01f | 初始学习率 |
| momentum | 0.937f | SGD 动量 |
| weight_decay | 0.0005f | 权重衰减 |
| max_grad_norm | 10.0f | 梯度裁剪阈值 |
| lr_scheduler_type | "cosine" | cosine/step/exponential/none |
| warmup_epochs | 3 | 热身轮数 |
| warmup_lr | 0.001f | 热身起始学习率 |
| final_lr | 0.0001f | 余弦退火终点 |
| autocast | false | fp16 混合精度，仅 GPU 生效 |
| loss_scale_init | 0.0f | 0 取默认 65536，见 [grad_scaler.md](./grad_scaler.md) |
| loss_scale_growth_interval | 0 | 0 取默认 2000 |

### 3.2 TrainConfig（分配器覆盖与数据可视化）

| 字段 | 默认值 | 说明 |
|---|---|---|
| assigner | 空 optional | 分配器类型显式覆盖 |
| assigner_params | 空 map | 分配器参数，最高优先 |
| top_boost_negmax / top_boost_ema / top_boost_gtmin / boost_ema / soft_gamma / soft_floor / align_ema / falloff_boost | 空 optional | 对应 [cqglw_taa_assigner.md](./cqglw_taa_assigner.md) 键的显式覆盖 |
| nms | NMSConfig | NMS 配置 |
| visualize / visualize_every / visualize_count | false / 1 / 4 | 训练中 batch 预览 |
| val_interval | 0 | 每 N epoch 做 val 评估与可视化 |
| val_samples / val_conf | 4 / 0.25f | val 抽样数与置信度阈值 |
| test_on_finish / test_samples / test_conf | false / 0 / 0.25f | 训练后 test 评估 |
| vis_dir | 空 | 可视化目录，空取 ModelManager 标准路径 |
| model_name | 空 | 空取 NetworkConfig.name |

嵌套配置三组：

| 嵌套结构 | 关键字段 |
|---|---|
| ExportConfig export_cfg | enabled、formats、export_best、export_last、export_on_finish |
| VisualizationConfig vis_cfg | enabled、output_dir、loss_curve/accuracy_curve/lr_curve（CurveConfig：enabled、smooth、smooth_window、save_csv）、confusion_matrix（enabled、normalized、iou_threshold）、pr_curve/f1_curve（enabled、num_thresholds）、batch_vis、val_vis/test_vis、explainability |
| ReportConfig report_cfg | enabled、save_json、save_markdown、include_config/metrics/timing |

### 3.3 TrainResult

| 字段 | 说明 |
|---|---|
| ok | 是否走完训练（run 成功收尾置 true） |
| final_loss / losses | 最后一轮平均损失 / 逐 epoch 平均损失 |
| val_losses / val_epochs | 各验证点的 val 平均损失与对应 epoch（1 起） |
| test_loss | test 集平均损失，未评估为 0 |
| message | 错误或状态信息 |
| train_accuracies / val_accuracies / learning_rates | 曲线数据，learning_rates 每 epoch 记录 |
| confusion_matrix / pr_curve / f1_curve | 嵌套结构定义见 [confusion_matrix_calculator.md](./confusion_matrix_calculator.md) §3 |
| timing | total_seconds、avg_epoch_seconds、avg_batch_seconds、epoch_times |
| exported_files | 本次训练导出的文件路径列表 |

## 4. API 参考

### 4.1 构造与析构

```cpp
DAGTrainer();
~DAGTrainer();
DAGTrainer(const DAGTrainer&) = delete;
DAGTrainer& operator=(const DAGTrainer&) = delete;
```

DAGState 完整类型只在 .cpp 可见，析构与构造在 .cpp 定义。禁拷贝（unique_ptr 成员）。

### 4.2 build

```cpp
mylib::result<void> build(const NetworkConfig& config,
                          const data::Dataset* dataset = nullptr);
```

| 参数 | 说明 |
|---|---|
| config | 网络配置（算子、连接、loss） |
| dataset | 可选，用于 num_classes="auto" 推断 |

处理流程（与实现一致）：

1. 保存 config_ 副本。dataset 是 DetectDataset 且 num_classes()>0 时，把 detect_head 的 `num_classes="auto"`（或 -1、负 double）替换成实际类别数。
2. 仍无法解析（<=0）的 detect_head 连同其 connections 一起移除，打告警。
3. DAGBuilder::build 构建 DAG；connections 与 name→index 取构建产物里的生效边（融合后）。
4. config.loss.type 为空报错；LossRegistry::create 创建损失。
5. 把 detect_head 的 num_classes、reg_max 注入 loss 参数，调 loss_fn_->setup。

失败值：

| 失败点 | 返回 |
|---|---|
| 数据集类别数为 0 | `invalid_argument` |
| 损失函数类型为空 | `invalid_argument` |
| DAG 构建失败 | 转发 DAGBuilder 错误码，消息前缀 `DAGTrainer::build: DAG 构建失败（…）` |
| 损失创建失败 | 转发 LossRegistry 错误码（通常 not_found） |
| 损失 setup 失败 | 转发损失实现错误码 |

### 4.3 run(dataset, cfg)

```cpp
mylib::result<TrainResult> run(const data::Dataset& dataset, const TrainConfig& cfg);
```

⚠️ 返回约定与 [trainer.md](./trainer.md) 相同：外层 result 恒为 success，TrainResult::ok 才是成败。失败点全部转成 `ok=false` 加 message 提前返回，包括：DAG 未构建、损失未初始化、DAG 无算子、权重初始化失败、参数注册失败、批次加载失败、数据集为空、整批输出无法按样本边界切分、损失/梯度计算失败、样本梯度尺寸不匹配、优化器 step 失败、检查点保存失败。val 与 test 评估失败只写 message 不中断。

主流程（与实现一致）：

1. 混合精度：autocast 且非 CPU 才激活 precision_scope 与 [grad_scaler.md](./grad_scaler.md)；autocast 且 CPU 打告警并按 no-op 处理。
2. 分配器覆盖注入 Yolov8Loss（见 §5.4）。
3. `std::mt19937(cfg.seed)` 逐算子 init_params 随机初始化权重（setup 只建结构不填值）。
4. device_ = cfg.device，GPU 算子 set_compute_device。
5. 建 Optimizer（kind 按 cfg.optimizer 映射）与 LRScheduler（total_epochs=cfg.epochs，warmup 三键直通），注册全部参数并同步收集 train_params 供 scaler 解除点使用。
6. DataLoader(batch_size, shuffle=true, seed) 加载 train split（无标记回退全集）。
7. 逐 epoch：lr_scheduler.step → 逐批训练（§5.2）→ epoch 平均损失入 losses → 周期检查点 → val 评估与可视化 → best 导出。
8. 收尾：指标计算与 fill_result、图表生成、result.ok=true、test 评估与可视化、final 导出、耗时统计。

### 4.4 run(cfg)

```cpp
mylib::result<TrainResult> run(const TrainConfig& cfg);
```

从 config_.dataset 经 DatasetRegistry 自动建数据集，detect_head 的 num_classes 为 auto/-1 时用数据集类别数重建 DAG，随后转调 run(dataset, cfg)。失败点（同为 success 加 message）：DAG 未构建、config.dataset.type 为空、数据集创建失败、重建 DAG 失败。

### 4.5 私有方法

| 方法 | 说明 |
|---|---|
| forward_impl_ | 纯推理前向（no_grad），按拓扑执行，GPU 路径失败回退 CPU，返回终端算子名 |
| evaluate_loss | 逐样本前向 + loss_fn_->compute 求平均；空索引或无有效样本返回 `invalid_argument` |
| run_inference_vis_ | 检测数据集推理可视化：前向 → yolov8_decode 解码 → 画图保存，可选收集检测指标 |

## 5. 行为详解

### 5.1 错误码对照

| 通道 | 取值 |
|---|---|
| build | `invalid_argument`（类别数 0、loss.type 空），其余转发 |
| run 的外层 result | 恒 success |
| run 的 TrainResult::ok | true 表示完成，false 看 message |
| evaluate_loss | `invalid_argument`（空索引、无有效样本） |
| val/test 评估失败 | 写 message，训练继续，ok 仍 true |
| best 导出失败 | 仅 `_err` 日志，训练继续 |
| final 导出失败 | 仅丢弃返回值，不写 message |

### 5.2 训练循环

按 loss 类型分两条路径：

| 路径 | 前向 | 损失与梯度 | 反向 |
|---|---|---|---|
| 检测（loss_fn_->type()=="yolov8"） | 整批堆 [B,C,H,W] 一次前向 | 逐样本切片 compute/gradient，梯度清洗（非有限置 0）后乘 1/nb 批均值 | 整批一次 backward_once |
| 通用/回归 | 逐样本前向（3D 输入补 batch 维） | 逐样本 compute/gradient，输出梯度乘 1/nb | 逐样本 backward_once |

检测路径的 denom_scope="batch"（Yolov8Loss）时走两遍协议：pass1 逐样本 compute 收集批分母（每样本恰好一次真实 assign），pass2 逐样本 gradient 消费缓存，样本序严格一致。nb==1 时跳过 1/nb 乘法，保持单样本位级。

每批收尾：scaler 解除点（unscale_and_check）→ optimizer.step()（丢步则跳过）→ optimizer.zero_grad()。日志每 log_every 批一行，epoch 结束固定一行汇总，每 100 epoch 额外落一条 _log 副本。

### 5.3 混合精度与 GPU 编排

混合精度 OFF 轨（autocast=false，缺省）全程 S≡1、分支短路，与不接 scaler 逐位一致。ON 轨仅 GPU：缩放点在梯度清洗与 1/nb 之后、store 之前；解除点在 optimizer.step 之前，顺序不可换，理由见 [grad_scaler.md](./grad_scaler.md) §1。

GPU 路径（device=RHI）按 T-P1A 三段式组织前向：Prologue 在开批前完成输入与权重上行，Compute 段只做 GPU↔GPU 数据交换、禁止 PCIe IO，Epilogue 在关批后取终端预测。中间层需要 CPU 数据时先关批下载再重开批（拆批计数进诊断），前层只有 CPU 时支持关批窗口内批量预上传。GPU 算子失败自动回退 CPU forward。

反向段（`backward_once` 内）三条 GPU 路径按序择一，**2026-10-20 P1-A 收口后**的完整语义：

1. **GPU 常驻首选（`bwd_gpu_core`）**：`deps_g.size() <= 1 && supports_gpu && GpuOperator` 即进入——P1-A G1 起 **deps==0 的源算子也走本路径**（dX 无上游可写，与旧通道 deps==0 分支同为直接丢弃；参数梯度同为 pending→Epilogue 读回；源层旧 `run_gpu_backward` 的 dy 往返上传与「算完即弃」dX 下载因此纯删除）。`backward_gpu_tensor` 成功即 GPU 权威写回（`store_gpu_authoritative`）并 `continue`。
2. **旧通道（`bwd_old_channel`）**：仅剩「常驻失败后的 `run_gpu_backward`」型残留——GPU 算 dX 下载回 CPU 后与上游 add 再 store（deps==0 只跑参数梯度、dX 丢弃）。**P1-A G2 起本段不再包含 `sync_cpu_backward_cache_from_gpu`**（见 3）。生产全 GPU 命中时本键趋 0。
3. **CPU 回退（`bwd_cpu_compute`，`!gpu_multi_done` 内）**：`backward_gpu_multi_tensor` 未命中/失败才到达；**`sync_cpu_backward_cache_from_gpu` 固定在此、`backward_multi` 之前执行**——落实 `gpu_operator.h` 契约「仅在真正回退 CPU backward 时才发生这一次下载」（旧位置在 gpu_multi 尝试**之前**无条件执行，多输入算子每步白下载整棵子树 CPU 缓存而随后 multi 成功根本不用）。sync 失败 = war + 回退台账 + `continue` 跳过该算子反向；sync 计入新键 `bwd_cpu_sync_cache`（嵌套于 `bwd_cpu_compute` 自动扣除）。

### 5.4 分配器注入优先级

仅对 loss::Yolov8Loss 生效，优先级从高到低：

1. cfg.assigner_params（程序注入，最高）。
2. cfg 的 optional 显式覆盖（assigner、top_boost_*、boost_ema、soft_gamma、soft_floor、align_ema、falloff_boost），仅本次生效。
3. 网络 JSON 的 loss.params（build 期已 setup，配置权威）。
4. 模块内建默认。

optional 全空时注入 map 为空，Yolov8Loss::setup 的累积语义保证 JSON 配置不被结构体默认值反向覆盖。

### 5.5 评估、指标与可视化

val：每 val_interval epoch 取 indices_by_split("val")（空回退 train），打乱后按 val_samples 截断，evaluate_loss 求平均写入 val_losses/val_epochs。evaluate_loss 期间 Yolov8Loss 进 eval 模式（分配器浅拷贝，评估不推进状态机），inference_mode_ 置位不清 router，收尾恢复。**`eval_training_guard`（RAII，2026-10-18）**：`evaluate_loss` 与 `run_inference_vis_` 入口对全部 DAG 算子 `set_training(false)`、析构恢复 true——验证前向改用 BN running 统计，与生产推理（run_yolov8/InferenceEngine）同口径；此前验证吃 BN training+batch=1 统计、系统性低估泛化（val_loss 虚高/VAL-VIS conf 被压）。训练前向路径不套守卫（FNV 金标原值不动）；`inference_mode_` 与守卫职责不同（no_grad vs 算子模式）并存。已知暖机：小数据集 running 洗 0/1 初值需数十轮，早期 val 数字仍可能偏怪（BN 标准语义，随训练收敛）。检测损失按 nGT 分层打 `[VAL-STRATA]` 日志（nGT=1、2-4、>=5 三桶）。

val/test 的推理可视化只对 DetectDataset 生效：PostProcessor 用 "yolov8_decode"（conf_threshold 取 val_conf/test_conf，IoU 0.45，max_detections 300），保存路径 val 优先 vis_dir，空则 ModelManager 的验证目录；test 保存到模型根目录。metrics_collector 非空时同步收集检测结果供混淆矩阵/PR/F1 使用。

收尾按 vis_cfg 开关计算混淆矩阵、PR、F1 并 fill_result，随后 TrainingVisualizer::generate_all 出图。

### 5.6 检查点与导出

| 产物 | 触发 | 命名 | 失败处理 |
|---|---|---|---|
| 检查点 | save_every>0 且整除且目录非空 | `checkpoint_dir/epoch_<N>.json`（固定 json，带 CheckpointMetadata{N, avg_loss}） | 中断训练，message 返回 |
| best 导出 | export_cfg.enabled 且 metric 创新低 | `<name>_best`，全 formats，目录空取 ModelManager 默认基目录 | 仅告警 |
| final 导出 | enabled 且 export_on_finish | `<name>_final` | 静默 |

best 的 metric 口径：本轮成功拿到 val_loss 就只看 val_loss，否则回退训练 avg_loss。磁盘上的 _best 是历史最优快照，导出路径只在首次成功时记入 exported_files，避免重复行。

**类别标签落盘（2026-10-14，r1）**：train_yolov8 demo 在训练启动后把数据集类别名写入 `checkpoint_dir/class_name.txt`（每行一个、按 class id 升序，来源 `DetectDataset::class_names()`——NDJSON/COCO 两路、稠密 id 对齐；数据集无元数据则该表为空不写）。加载侧 `ModelManager::load_class_names(model_name)` 逐行读取（去行尾 `\r`、保留名内空格），文件缺失返回空表→调用方回退显示 `cls<id>` 数值，文件存在但打不开报 `io_error`。

**_best/_final 扫描优先级（2026-10-14，r1）**：`ModelManager::list_models()` 除 `<name>.<ext>` 外也识别训练产出的 `<name>_best.<ext>`/`<name>_final.<ext>`（onnx/json/bin 同理），同目录同扩展名多候选按 **_best > 无后缀 > _final** 取首个（`ModelInfo.path`/`file_size`/`file_name` 均体现该优先级）；`resolve_model_file(model_name, format)` 提供同样优先级的单文件解析，全缺返回 `not_found`。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 自动数据集训练

```cpp
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/core/config.h"

using AI::neural_network::NetworkConfig;
using AI::neural_network::training::DAGTrainer;
using AI::neural_network::training::TrainConfig;
using AI::neural_network::training::TrainResult;

int train_auto(const NetworkConfig& net_cfg) {
    DAGTrainer trainer;
    auto built = trainer.build(net_cfg);          // num_classes="auto" 待 run(cfg) 解析
    if (!built.ok()) return 1;

    TrainConfig cfg;
    cfg.epochs = 50;
    cfg.batch_size = 16;
    cfg.optimizer = "adamw";
    cfg.lr_scheduler_type = "cosine";
    cfg.val_interval = 5;
    cfg.test_on_finish = true;
    cfg.export_cfg.enabled = true;
    cfg.export_cfg.formats = {"json"};

    auto result = trainer.run(cfg);               // 外层恒 success
    if (!result.ok()) return 2;
    const TrainResult& r = result.value();
    return r.ok ? 0 : 3;                          // false 时看 r.message
}
```

### 6.2 显式数据集与导出覆盖

```cpp
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/dataset.h"

#include <any>
#include <string>

using AI::neural_network::NetworkConfig;
using AI::neural_network::data::Dataset;
using AI::neural_network::training::DAGTrainer;
using AI::neural_network::training::TrainConfig;

int train_with_dataset(const NetworkConfig& net_cfg, const Dataset& ds) {
    DAGTrainer trainer;
    if (!trainer.build(net_cfg, &ds).ok()) return 1;   // 显式传数据集解析类别数

    TrainConfig cfg;
    cfg.autocast = false;                              // CPU 训练保持默认轨
    cfg.assigner = std::string("cqglw_taa");           // 显式覆盖分配器
    cfg.soft_floor = 0.5f;
    cfg.assigner_params["topk"] = 13;                  // 最高优先

    auto result = trainer.run(ds, cfg);
    return (result.ok() && result.value().ok) ? 0 : 2;
}
```

## 7. 常见问题

**Q：run 返回 ok() 为 true，为什么还要看 TrainResult::ok？**

外层 result 恒 success，所有训练期错误都折成 `ok=false` 加 message。两个都查才不会漏。

**Q：num_classes="auto" 什么时候生效？**

build 传入 DetectDataset 时当场解析；用 run(cfg) 时先建数据集再重建 DAG 解析。解析不出来（<=0）的 detect_head 会被连同连接一起移除，网络少了检测头要留意告警。

**Q：为什么训练前要 init_params？**

算子 setup 只分配结构不填随机值，权重全 0 会让 backbone 输出全 0、DFL 恒 uniform。run 入口统一按 cfg.seed 随机初始化。

**Q：val 集为空或评估失败会中断训练吗？**

不会。val 为空回退 train 抽样；评估失败只写 message。best 判定在没有 val_loss 的轮次回退训练 avg_loss。

**Q：_best 和 _final 有什么区别？**

_best 是历史最优 metric 的快照，创新低就覆盖；_final 是训练结束时的权重。两者都按 export_cfg.formats 全格式导出，路径记入 exported_files。

**Q：autocast 在 CPU 上会怎样？**

打一条告警后按 no-op 处理，precision_scope 与 GradScaler 都不激活，训练结果与 autocast=false 一致。

**Q：导出失败为什么有时中断有时只告警？**

检查点保存失败中断（保证训练状态可恢复性），best/final 导出失败不中断（导出是增量产物，后续轮次还能覆盖出正确结果）。

## 8. 变更记录（2026-10-16 · GPU 负载与显存优化 T1–T6）

- **`TrainConfig::on_epoch_end`（`dag_trainer.h`）**：`std::function<void(int)>`，缺省 nullptr 零语义。每个 epoch 循环体末尾（checkpoint/验证/导出之后、下一 epoch 之前）调用一次，参数 = 已完成轮数（1-based）。纯观测钩子；回调不得抛异常（抛出会中断 run）；epoch 中途 early-return 会跳过当轮钩子。典型消费：探针逐 epoch 采显存水位/池统计（`test_vram_pool_baseline`）。
- **分段计时扩展（R8 之外全部为叠加，既有 7 键位置不变）**：T2-D 11 个独占口径键、T4 算子分桶与 detect_head 内部 `t4_dh_*` 四阶段、T5 `split_<site>`（不入 segment_ms）、T6 epoch 四细键；键语义详见 `compute/gpu_path_telemetry.md` §8。
- **detect_head 反向 6 链并行（`detect_head_operator.cpp`，非本文件但强相关）**：`backward_multi` 三段式 = 串行 split → `thread::get_pool().submit()`×6 + `task_token::get()` 顺序收割屏障 → 逐尺度串行 sum 原序装配；位级等价前提 = 链体不动、sum 同序、`sync_cpu_backward_cache` 预同步在并行区之前；兜底（链数≤1/池未初始化/TLS 重入）走原串行。branch_bwd 两端 −60%。
- **空验证集行为**：`val_interval` 命中但 val 集为空时**回退 train 抽样**（不早退，`dag_trainer.cpp:2666-2669` 附近），配置层建议 val_interval≥5 控制周期事件成本。

## 9. 变更记录（2026-10-20 · Phase 1-P1-A 旧通道收口）

方案：`docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md` §4.1 P1-A；基线：`2026-10-20-cpu-hotpath-rebaseline.md`（`bwd_old_channel` A 轨锚 870.96 ms/步）。

- **根因取证（动态分段桶，改后保留为观测面）**：fb=0（回退台账全 0）下旧通道客源仅两类——`bwd_oc_sync_detect_head` = 463.8 ms/步（A 轨，窗口 70.5%，多输入算子在 gpu_multi 尝试**之前的提前 sync**）+ `bwd_oc_run_conv2d` = 186.5 ms/步（28.4%，deps==0 源算子被 gpu_core `deps==1` 守卫排除）+ 父键残差 7.2。见 `compute/gpu_path_telemetry.md` 键登记。
- **G1（常驻守卫放宽，`dag_trainer.cpp` gpu_core 条件 `==1`→`<=1`）**：源算子（deps==0）改走 `backward_gpu_tensor` 常驻反向；`deps_g[0]` 两处消费点补 `size()==1`/`empty()` 守卫，dX 无上游直接丢弃（与旧通道 deps==0 分支同语义）。位级依据：`Conv2dOperator::backward_gpu_impl` 本就是「upload dy + backward_gpu_tensor + download dX」包装 ⇒ 源层改常驻 = 纯删 dy 往返与 dX 下载，同核同参（参数梯度两侧均 pending→Epilogue）。旧 T-P3-1 的 `==1` 排除解除，`test_gpu_c2f` fan-out 计数门期望 64→**96**（源层 c1 也进新块，精确值断言语义不变）。
- **G2（sync 迁至真回退点）**：`sync_cpu_backward_cache_from_gpu` 从旧通道（gpu_multi **之前**无条件执行）迁入 `if (!gpu_multi_done)` 内、`backward_multi` 之前；前置 `end_batch_for_cpu_b("bwd_cpu_sync")` 关批（C2 批内禁 IO）。gpu_multi 成功 ⇒ sync 整段不执行（消灭 100% 白传）；失败语义（war + 台账 + continue）原样保持；新键 `bwd_cpu_sync_cache`。
- **验收（同协议 test_fp16_perf_ab：batch=8、DX12、apple、seed=42、epochs=1、窗 6..25、reps=1）**：`bwd_old_channel` A 轨 **870.96 → 0**（−100%，门 ≥−50% 达标）；`bwd_gpu_core` A 270.4（M1）→ 369.6（源层反向常驻录制 + 终末批等待归位，vs Phase0 358.2 持平）；Σ_all A 4214.7→4152.3；fb_delta 三臂全 0；三臂 final loss 与改前逐位同值（30.6378/29.7169/30.3190）。**注意口径**：源层关批点从 `bwd_grad_in`（close_drain）改由 Epilogue 收尾（compute_batch）——compute_batch↑/close_drain↓ 为同键域内搬运（均观测键，无黑洞）。
- **OFF 轨回归**：test_gpu_c2f 28/28（fan-out 96/96、回退台账 conv2d=0、CPU vs RHI loss 轨迹 <1e-4）、test_dag_trainer 11/11、test_gpu_training_e2e 1/1、test_yolov8_e2e 6/6、test_yolov8_loss_targeted 38/38（FNV）。
- **残留**：`bwd_old_channel` 保留 run-fail 回退型残余路径（deps==1 常驻失败→run→CPU 合并）未动；`bwd_oc_run_*`/`bwd_cpu_sync_cache` 键保留观测；无 `TrainConfig` 新字段、无 RHI 公有接口改动（C5/C7 合规）。

## 10. 变更记录（2026-10-20 · Phase 1-P1-B merge 去深拷贝）

方案：`docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md` §4.2 P1-B。CPU 合并点（`bwd_cpu_merge` 与旧通道 deps==1 成功路径）语义修订一句：upstream 已在 CPU map 时由 `get_as_cpu(upstream).add(part) → store` 改为 `get_cpu_mut → add_inplace` **原地累加**（map 条目即权威，省 get_as_cpu 拷贝 + add 临时分配 + store 回写；D2 `store_compute` 权威标记原样保留）；位级前提 = `add_inplace` 守卫收紧至与 `add` 同条件、逐元素同序累加，失败（形状不符）零变异、静默丢本份贡献同旧；未命中（仅 compute 侧 / 空条目）走原值语义路径。GPU 常驻路径 / gpu_multi 写回 / D2 标记语义零改动；生产 GPU 轨该段 P1-A 后 fb=0 ⇒ 本刀为结构清理 + 回退路径健壮性（非吞吐刀）。单测：`tests/ai/neural_network/test_tensor_add_inplace.cpp` 4 用例；回归 test_dag_trainer 11/11、test_gpu_c2f 28/28。

## 11. 变更记录（2026-10-21 · Phase 3-P3-A 批预取双缓冲）

方案：`docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md` §6.1；接续 `2026-10-21-cpu-mixed-precision-handoff.md` §3 T-next-3。目标：批循环内把「批 N+1 的整批堆叠」与「批 N 的计算」重叠。

### 11.1 双缓冲形态与插桩点

- **插桩点裁决（实读）**：`DataLoader::load_batches` 在 epoch 循环**之前**一次性把全部批次深拷贝进内存（`std::vector<Batch>`；shuffle 仅在加载期按 `cfg.seed` 发生一次），批循环内唯一可预取的工作 = **整批堆叠段**（`stack_batch_inputs`，[B,C,H,W] 打包拷贝，仅 `is_detect`（yolov8）路径存在）。dataset IO / 解码 / 增强 / shuffle **不在预取面**；非检测逐样本路径直接消费 `batch.inputs[si]`，无可预取工作，预取器对其构造为关闭态。
- **形态**：`BatchPrefetcher`（`dag_trainer.h` 公开，实现 PIMPL 在 `dag_trainer.cpp`）——单影子槽双缓冲，同刻至多一个在途任务：批 N 计算期间工作线程堆叠批 N+1 进影子 `Tensor`；批循环在 `wait_take(bi)` 收割后立即 `submit(bi+1)`。收割用 `task_token` 阻塞取（future 的 happens-before 保证 worker 写 shadow/err 与主线程读之间无竞争）。
- **单源位级同源**：检查 + 拷贝体下沉 `stack_batch_core`（文件内匿名命名空间），同步 `stack_batch_inputs` lambda 与预取 worker 共用 ⇒ 两路产物逐位一致；worker 失败信息经 err 返回主线程消费（**worker 绝不并发改写 run() 的共享 result**）。
- **epoch 边界**：不跨轮预取——末批 `submit(bi+1)` 越界被拒，下一 epoch 首批同步堆叠。

### 11.2 线程安全论证

- worker 只读 `batches[bi+1]`（load 后 run() 全程只读、与主循环读互不冲突）+ 写自有影子 Tensor/err；不触碰 dataset/loader/loss/optimizer/diagnostics/TAA 任何共享状态。
- `Dataset` 接口本身（`get()` 为 const）不进 worker——预取完全不读 dataset（batches 已全量在内存），数据集实现无需线程安全承诺。
- 嵌套防护（同 gemm_mt 降级先例）：`batch_prefetch_allowed()` 在 `in_pool_task()`（run() 被包在池任务内）或池未初始化时整段关闭；预取任务体为纯拷贝，**不向池再提交任何任务**（零嵌套面）。

### 11.3 确定性契约（C1）

- 堆叠是确定性拷贝（无 RNG、无共享状态消费）；消费序仍 bi=0..N−1；TAA/assign 调用序与样本序零扰动（C6）；同 seed 输入张量与同步路径**位级一致** ⇒ OFF/ON autocast 轨训练轨迹均逐位不变。单测门：`test_batch_prefetch`（单元臂逐元素 memcmp + e2e 臂 ON 两跑 vs OFF 两跑 losses/learning_rates/final_loss 逐位一致）。

### 11.4 开关与配置面（C1b）/ 回退路径

- **零新增 TrainConfig/NetworkConfig 键**。缺省开（内部启发式 = 线程池已初始化且不在池任务上下文）；env 故障回退键 `MYLIB_BATCH_PREFETCH` **精确匹配** `{"0","off","OFF"}` 才关闭（`on`/未知值/未设一律不干预；精确匹配口径同 `RHI_*`，仅故障回退面，不进 TrainConfig；每次 run() 现读不缓存）。
- 回退优先级：env 关 → 池未初始化 → in_pool_task → 提交/收割异常 → 任一失败调用方**同步堆叠兜底**（错误语义与改前逐字面量一致：非 3D 输入 / 批内形状不一致时 result.message 不变、run() 照旧失败返回）。
- 观测：新增分段键 `batch_prefetch`（wait_take 收割等待，嵌套于 `batch_cpu_misc` 内、独占口径自动扣除；C7 纯增量，既有键零挪位）。

### 11.5 覆盖面边界与性能观测（如实）

- **覆盖面**：仅 is_detect 路径的整批堆叠段（含每 epoch 首批与末批之后的同步兜底路径）。非检测路径、可视化预览绘制、dataset IO/解码（本就发生在加载期）均**不在**预取面。
- **性能**：本机无 GPU 显示环境，DX12 性能臂（batch=8，方案 C9）未跑，收益未实测；`batch_cpu_misc` 中堆叠段的理论重叠窗口 = 单批 memcpy（相对 fwd/bwd 量级小）。如需取证，须在 GPU 真机按同 exe 同构建（C8）复测 `batch_prefetch` 与 `batch_cpu_misc` 两键。
- 单测：`tests/ai/neural_network/test_batch_prefetch.cpp`（位级/确定性/边界/回退/env/e2e 六组）。

## 12. 变更记录（2026-10-22 · Phase 3-P3-B 批内 TAA 前半流水）

方案：`docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md` §6.2；接续 `2026-10-21-cpu-mixed-precision-handoff-r2.md` §3.1。目标：批内 `cpu_taa_loss` 段的**无状态前半**（pred 切片拷贝、isfinite+×1/nb 清洗）与主线程 compute/assign 重叠；**assign/compute/gradient/Σ 累加保持主线程串行**（C6 红线）。

### 12.1 选型（先测量后动手）与形态

- **测量（MYLIB_TAA_PIPELINE_DEBUG=1 门控 stderr，不新增分段键——C7）**：真实 e2e 负载（YOLOv8N 64×64，nb=2，total_per=5460）实测无状态段占比：**copy ≈ 0.3–2.2 µs/批、clean ≈ 3.9–6.3 µs/批 vs loss 环 loop ≈ 125–590 µs/批** ⇒ 无状态段合计 ≈ **1–3.5%** 环内占比（clean ≈ 10× copy）。
- **选型 A（最小）**：仅清洗段（isfinite+×1/nb）池化流水——per-sample 梯度所有权移交（`gradient()` 实读确认返回**新分配 Tensor**，缓冲归调用方所有，任务读之无共享风险）；pred 切片拷贝保持串行（占比 0.3–2µs，池任务开销即吞掉收益，不值得并行/不引入 per-sample pred 缓存的 +1 份 pred_all 峰值内存）。方案 B（per-sample pred 缓冲 + pass2 免二次 copy）被否：其收益面（拷贝段）恰是测量中最小的一段，且需审计 compute/gradient 是否保留 pred 指针（R2a 缓存判据 = pred/target 指针——缓冲生命周期须覆盖到槽消费终点），风险/收益不成比例。
- **形态**：清洗循环体抽单源 `taa_clean_grad_slot()`（同步串行路径与池任务**共用同一份源码形态**，保 codegen 一致；逐元素表达式形状不变：无重结合、无 FMA 改写）。流水态：主线程逐样本 gradient → 梯度按槽移交 `taa_grads[s]` → 清洗任务异步（只读该槽 + 写 `grad_all` 不相交区间）→ 循环后**按样本序** `token->get()` 收割（future happens-before ⇒ grad_all 全槽写完才进 scaling/store）。two_pass pass2 与 sample 缺省路径同款。
- **启用判据（内部启发式，C1b 零新增 TrainConfig 键）**：`nb>1`（nb==1 走既有零拷贝路径零改动）∧ `total_per ≥ kTaaPipeMinElems = 4096`（池任务 submit+future 开销数 µs，小于该规模清洗不值得并行）∧ `taa_pipeline_allowed()`。

### 12.2 线程安全论证（C6+C2）

- compute/assign/Σ 累加（`begin_batch_denoms`/`set_batch_denom_ready`/槽写入消费）与 gradient 调用**全部保持主线程串行**、样本序不变 ⇒ CQGLW 状态机跨样本串行推进，每样本每步恰 1 次 assign（`assign_invoke_count`/test_assigner_multigt_dose 15 例 + test_cqglw_taa_targeted 55 例全绿佐证）。
- 清洗任务无共享可变状态：读 `taa_grads[s]`（该样本独占、主线程移交后不再触碰）+ 写 `grad_all[s*total_per .. (s+1)*total_per)`（槽间不相交）；loss/assigner/diagnostics 零接触。
- 早退安全：`TaaPipeWaiter`（RAII，声明于全部缓冲之后 ⇒ 析构最先）在 compute/gradient 失败早退时等待全部在途任务，杜绝任务在缓冲析构后仍运行。
- 与 P3-A 批间预取层次区分：P3-A worker 只动批 N+1 的 `batch_4d` 影子 Tensor；本刀任务只动批 N 的 `taa_grads`/`grad_all`——无共享缓冲，互不扰动；池嵌套 `in_pool_task()` 降级同款。
- 失败兜底（⑥）：submit 异常 ⇒ 该样本同步清洗（同款 helper，位级同源）；token->get() 异常 ⇒ 同步重放该槽清洗（逐元素全量覆写，幂等）。错误字面量与既有完全一致。

### 12.3 开关与配置面（C1b）/ 确定性（C1）

- **零新增 TrainConfig 键**。缺省开（池已初始化且非池任务上下文）；env 故障回退键 `MYLIB_TAA_PIPELINE` **精确匹配** `{"0","off","OFF"}` 才关（`on`/未知值/未设不干预；逐字符镜像 P3-A 口径）。
- 位级中性：并行只改「何时算」，清洗表达式单源同形态、梯度值零改动、样本序/compute/gradient 调用序零扰动 ⇒ autocast=0 OFF 轨与流水开/关全组合逐位一致（e2e memcmp 门）。测量门 `MYLIB_TAA_PIPELINE_DEBUG` 为 debug-only stderr 观测（缺省零时钟读取），不新增任何分段计时键（C7；`cpu_taa_loss` 键位不动）。
- 单测：`tests/ai/neural_network/test_taa_pipeline.cpp` 五组——env 精确匹配门控 / in_pool_task 降级 + 启动池未初始化头检 / sample 路径 e2e ON-OFF 全位级 / two_pass（`denom_scope="batch"` 白名单既有键）e2e ON-OFF 全位级 / nb==1（bs=1）零变化。

### 12.4 收益预期（如实，不夸大）

- 测量显示无状态段仅占 loss 环 1–3.5%；流水理论收益上限 ≈ clean 段耗时（µs 量级/批，测试负载）。P0 锚 `cpu_taa_loss` 92.66ms（1.8%Σ）按同比例外推，键下降远低于 10% 且绝对值低于 10ms/批 ⇒ **证据化「低收益」结论**：本刀价值在正确性面（并行安全模式 + 单测门）与大 batch/大分辨率负载的前瞻（clean 段随 total_per 线性增长，640×640 输入 total_per≈5×test 负载，届时 clean ≈ 20–30µs/批仍属小头）。真机 GPU 性能臂（C9）未跑；如实记录 CPU-only 口径。
