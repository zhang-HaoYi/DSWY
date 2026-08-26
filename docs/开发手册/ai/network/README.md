# AI/network 模块开发手册

**版本**: 1.23.0  
**最后更新**: 2026-08-26  
**对应代码**: `include/AI/network/` + `src/ai_network/`

---

## 概述

AI/network 是 My_lib 的神经网络计算核心模块，提供从张量运算、网络层、模型训练/推理到 GPU 加速的全链路支持。模块采用**四层架构 + 统一 API** 设计，支持 Python 风格（Keras/PyTorch）的链式 API 构建网络，同时内置工厂注册机制以支持扩展。

### 功能特性

- **四层架构**: 核心数学库 → 网络层 → 网络模型 → 统一 API
- **32字节内存对齐**: aligned_allocator + aligned_vector，保证AVX指令集数据对齐要求
- **双后端 (CPU/GPU)**: 每层内部实现 CPU fallback + RHI 计算着色器加速
- **工厂注册**: `network_factory` 基于字符串注册，运行时动态创建
- **统一 API**: `AI::network::network` 链式构建 + `fit()`/`predict()`/`save()`/`load()`
- **GPU 加速**: 基于 RHI 计算管线的 matmul/conv2d/elementwise/activation；真 GEMM（im2col+tile shader）+ 16M 统一分块大图保护
- **GL 链优化**: C2F/SPPF 显存驻留（GPU 层不下载）、命令批处理（glFinish 每算子→每批）、Buffer/Descriptor 池 + 延迟释放、层间梯度裁剪 GPU 化——GL loss 与 CPU 对齐（差距 ≤5%）
- **DX12 基础设施**: 显存缓冲池 `dx12_buffer_pool`（精确尺寸分组 + 延迟退役，2026-08-21 落地），AI 训练 DX12 路径分配走池化
- **兼容层**: YOLOv8、GGUF 模型格式支持
- **强化学习**: Q-learning Agent 模板实现
- **训练可视化**: 实时 loss 曲线 + 精度曲线图表
- **模型持久化**: JSON/Binary/ONNX 三种导出格式
- **AI 黑盒推理框架**: `AI::inference` 命名空间，`from()` 链式 API + 类型安全结果 + 文件→适配器黑盒路由（并入 `mylib_ai_network`，详见「AI 黑盒推理框架」）

### 目录结构

```
include/AI/network/           # 公有头文件（~68 个）
├── network.h                 # 总入口（包含所有子模块）
├── core/                     # 核心数学基础
│   ├── tensor.h              # 张量数据结构与运算
│   ├── aligned_allocator.h   # 32字节对齐内存分配器（AVX优化）
│   ├── activate.h            # 激活函数族
│   ├── loss.h                # 损失函数族
│   ├── optimizer.h           # 优化器 + LR 调度器
│   ├── parallel.h            # 线程池 + 并行算法
│   ├── quantization.h        # 量化工具
│   ├── error.h               # 错误处理
│   ├── binary_parser.h       # 二进制解析器
│   ├── model_metadata.h      # 模型元数据
│   └── image_save_router.h  # 图像保存路由架构（OpenCV驱动）
├── layers/                   # 网络层实现
│   ├── dense_layer.h         # 全连接层（CPU/GPU 统一）
│   ├── conv_layer.h          # 卷积/池化/展平层
│   └── norm_layer.h          # 批归一化/Dropout
├── models/                   # 网络模型
│   └── ann_network.h         # MLP 实现（多层感知器）
├── api/                      # 统一 API 层
│   ├── network_base.h        # 网络抽象基类 + 工厂
│   ├── network.h             # network 统一入口 + 构建器
│   ├── native_network.h      # native_network（适配 ann_network）
│   ├── trainer.h             # 训练器
│   ├── inference.h           # 推理引擎
│   ├── data_loader.h         # 数据集与数据加载器
│   ├── model_io.h            # 模型序列化/导入导出
│   ├── metrics.h             # 评估指标
│   ├── training_types.h      # 训练配置类型
│   └── training_visualizer.h # 训练可视化
├── gpu/                      # GPU 计算后端
│   ├── gpu_backend.h         # GPU 后端管理器
│   ├── gpu_layer_data.h      # GPU 图层数据
│   └── compute_shaders.h     # 计算着色器接口
├── Compatible/               # 兼容层
│   ├── compatible_base.h     # 兼容基类 + 工厂
│   ├── gpu_dispatch.h        # GPU 调度器
│   ├── yolo8_*.h             # YOLOv8 子模块
│   ├── gguf_*.h              # GGUF 格式解析
│   ├── operator_evaluator.h  # 算子评估器
│   └── component_merger.h    # 组件合并器
├── rl/                       # 强化学习
│   └── q_learning.h          # Q-learning Agent 模板
└── client/                   # LLM 客户端（网络模块的子模块）
    ├── llm_client.h          # 客户端基类
    ├── types.h               # 客户端类型
    ├── factory.h             # 客户端工厂
    └── ...
src/AI/                       # 源文件
├── CMakeLists.txt            # 构建配置（STATIC 库）
└── client/                   # 客户端实现
    ├── llm_http_client.cpp
    ├── llm_sse_parser.cpp
    ├── llm_cache.cpp
    ├── client_pool.cpp
    ├── openai_client.cpp
    ├── anthropic_client.cpp
    ├── ollama_client.cpp
    ├── mimo_client.cpp
    └── lmstudio_backend.cpp
docs/ai/network/              # 本文档目录
├── README.md                 # 总览（本文件）
├── 01_architecture_and_design.md
├── 02_lifecycle_and_state.md
├── 03_api_core_abstractions.md
├── 04_api_layer_system.md
├── 05_api_model_train_infer.md
├── 06_api_gpu_compatible_rl.md
├── 07_advanced_guides.md
└── 08_anti_patterns.md
```

### 构建配置

| 属性 | 值 |
|------|-----|
| 库类型 | STATIC（`mylib_AI`） |
| C++ 标准 | C++20 |
| 硬依赖 | nlohmann_json, httplib, OpenSSL |
| 可选依赖 | RHI 模块（GPU 加速） |
| 入口头文件 | `#include <AI/network/network.h>` |

CMake 集成：
```cmake
target_link_libraries(my_target PRIVATE mylib_AI)
```

### 快速开始

```cpp
#include <AI/network/network.h>
using namespace AI::network;

// 1. 链式 API 构建网络
network net = network::build(3, 2)  // 3 输入, 2 输出
    .add_dense(64, activation::RELU)
    .add_dense(32, activation::RELU)
    .add_dense(2, activation::SIGMOID)
    .configure(optimizer::ADAM, loss::BCE, 0.001);

// 2. 构造数据
tensor_data X({100, 3});
tensor_data Y({100, 2});
// ... 填充数据 ...

// 3. 训练
training_config cfg;
cfg.epochs = 50;
cfg.batch_size = 16;
training_history hist = net.fit(X, Y, cfg);

// 4. 推理
tensor_data input({1, 3});
tensor_data output = net.predict(input);

// 5. 保存/加载
// 支持多种格式：.pt (PyTorch风格), .json（AI模块原生序列化）
net.save("model.pt");      // .pt：元数据(含config结构)+权重二进制，自包含，无需外部YAML
net.save("model.json");    // .json：json主文件(元数据+config+权重引用)+伴生.weights.bin
network net2 = network::load("model.pt");  // 从.pt加载（空网络自动重建结构）
```

### AI 黑盒推理框架（AI::inference）

「加载即用、链式调用、结果类型安全」的统一推理入口，命名空间 `AI::inference`。头文件位于 `include/AI/inference/`，源码位于 `src/ai_network/inference/`（并入 `mylib_ai_network` 静态库）。设计文档见 `docs/compose/specs/2026-08-24-blackbox-inference-framework-design.md`（状态：核心已实施，S11 步骤 1-3）。

```
include/AI/inference/
├── inference.h                  # 统一入口（聚合 include）
├── inference_builder.h          # 链式 API：from()/device()/preprocess()/conf_threshold()/iou_threshold()/max_detections()/run()/meta()
├── inference_result.h           # tensor_data / detect_result / classify_result / inference_result(as<T>()/output<T>())
├── model_adapter.h              # model_adapter_base / model_meta / device_config / inference_config
├── model_registry.h             # 文件→适配器路由 + REGISTER_MODEL_ADAPTER 宏
├── device_selector.h            # resolve()/normalize()/to_network_device()/is_rhi()
└── adapters/yolo_adapter.h      # YOLOv8 适配器（注册宏置于头文件末尾）

src/ai_network/inference/
├── inference_builder.cpp
├── inference_result.cpp
├── model_registry.cpp
├── device_selector.cpp
└── adapters/yolo_adapter.cpp
```

要点：
- **黑盒路由**：`model_registry::find()` 按 文件扩展名 → 各适配器 `can_load()`（内容式探测：自实现 JSON 主文件的 `type` 字段如 `"yolov8"`、`.onnx` 的 `ONNX` 魔数、扩展名手动覆盖）自动路由模型类型；`REGISTER_MODEL_ADAPTER(name, class)` 静态注册，`override_adapter(ext, name)` 手动覆盖。
- **设备**：`device_selector::resolve("auto"|"cpu"|"rhi-gl"|"rhi-dx")`，自动模式选 RHI 最优后端（Win: DX12，其他: GL）并支持 CPU 回退；`to_network_device()` 映射到 `network::device_type`。
- **编排**：基类默认 `run()` = `preprocess → net_->predict → postprocess`；另暴露 `run_image()`（HWC 像素入口）与 `run_preprocessed()`（跳过内置预处理，供链式覆盖预处理时调用）。
- **yolo_adapter**：复用 `yolov8_network::load/predict` + `parse_detections`，自实现 letterbox(640) 预处理 + 逆映射回原图后处理；坐标映射上下文保存在适配器实例（单输入推理串行安全）。
- **延迟加载**：`from()` 仅探测适配器，首次 `run()` 才真正加载模型；`ok()`/`error()`/`model_path()` 提供状态查询。

```cpp
#include "AI/inference/inference.h"
using namespace AI::inference;

auto res = from("yolov8n.pt")
    .device("auto").conf_threshold(0.25f).iou_threshold(0.45f)
    .run(image_data, w, h);                       // HWC 像素

if (res.ok()) {
    auto det = res.output<detect_result>();       // 坐标已映射回原图
    for (auto& d : det.detections)
        std::cout << d.label << ": " << d.confidence << "\n";
}
```

MLP 适配器（S11-4）、ai_cli HTTP 推理端点（S11-6）、CLI 工具 `ai_infer` 为后续待实施项。

### YOLOv8 yaml scales 变体加载与构建

`load_config_from_yaml(path, variant)` 解析 `scales:` 字段并返回选中的变体缩放参数（默认选 yaml 中第一个变体，保序）。`build_from_config`/`init_from_config` 支持 `variant_name` 传参选择变体：

```cpp
#include <AI/network/Compatible/yolov8/yolov8_network.h>

using namespace AI::network::compatible::yolov8;

// 1. 加载 yaml，默认选择第一个变体（res/yolov8.yaml 为 n: 0.33/0.25/1024）
parser::model_config cfg = load_config_from_yaml("res/yolov8.yaml");
// cfg.variant_name == "n"; cfg.depth_multiple/width_multiple/max_channels 已按变体填充

// 2. 显式选择变体（也可构建时传参）
parser::model_config cfg_x = load_config_from_yaml("res/yolov8.yaml", "x");

// 3. 构建网络：variant_name 会覆盖 config 中的缩放参数
auto net = yolov8_network::build_from_config(cfg_x, 640, 640, "x");
```

`scales` 支持两种形态：
- **命名变体映射**（官方）：`scales: { n: [0.33, 0.25, 1024], s: [0.33, 0.5, 1024], ... }`
- **独立单一缩放**：`scales: [depth, width, max_channels]`，或顶层 `depth_multiple`/`width_multiple`

缩放规则：通道 `max(round 至 8 的倍数 of width×ch, ≤max_channels)`；重复次数 `max(round(depth×n),1)`。变体参数随网络单调变化（n=1.8M → x=29.5M 参数），各算子（Conv/C2f/SPPF/Upsample/Concat/Detect）在缩放后均可正常构建与前向/反向。

### 测试

测试位于 `examples/` 目录下。使用以下命令运行：

```bash
# AI 模块测试
cd build
cmake --build . --target test_ai_network
ctest -R ai_network -V
```

### 版本历史

| 版本 | 日期 | 变更 |
|------|------|------|
| 1.23.0 | 2026-08-26 | AI 黑盒推理框架（核心已实施）：新增 `AI::inference` 模块（头文件 `include/AI/inference/` + 源码 `src/ai_network/inference/` 并入 `mylib_ai_network`）。`model_adapter_base` + `model_registry`（文件→适配器黑盒路由，`REGISTER_MODEL_ADAPTER` 宏）+ `device_selector`（auto/cpu/rhi-gl/rhi-dx，RHI 最优 + CPU 回退）+ `inference_builder`（`from()` 链式 API，延迟加载）+ `inference_result`（`tensor_data`/`detect_result`/`classify_result`，`as<T>()`/`output<T>()`）；`yolo_adapter` 复用 `yolov8_network::load/predict` + `parse_detections`，自实现 letterbox(640) 预处理 + 逆映射回原图，注册宏置于头文件末尾规避静态库注册对象丢失；CMake 源列表登记 5 个 .cpp；测试 `tests/ai/test_inference_framework.cpp` 6 项通过，已入 `test_ai` 聚合；设计文档 Draft → 核心已实施。MLP 适配器 / ai_cli HTTP 端点 / CLI 工具为后续 |
| 1.22.0 | 2026-08-25 | full_trainer 头/源分离 + 训练 val/test 分流 + NDJSON 自动分流：`network.h` 中 full_trainer 全部方法实现迁移至 `src/ai_network/api/full_trainer.cpp`（去 inline，7 方法）；`streaming_dataset.h` 头/源分离（header-only → 纯声明）+ split 支持（`coco_image_entry::split`、`load_from_ndjson`/`load_coco` 新增 `split_filter` 空串=不过滤、新增 `count_splits`）；CMakeLists 登记 `api/streaming_dataset.cpp` + `api/full_trainer.cpp`；类型扩展（`full_train_result::test_loss`、`training_history::test_loss` + `to_csv` 加列、`full_training_config::run_test`）；修复 add_epoch 级联 bug（val_loss 误填 train_acc 参数位）与 CSV 13 列 vs 10 列不匹配；`run_validation` 支持 val split 分流（存在 `split=="val"` 时仅从 val 抽样，默认取 10% 上限 10，无则随机抽全量 fallback）；新增 `run_test` 测试集评估（流式加载 test split + 分批推理计算 test_loss）；`ndjson_converter` 无 split 字段且样本数 ≥30 时固定 seed42 自动 7/1/2 分流（<30 走 fallback）；`train_loop` 训练集仅用 train split（val/test 隔离，无 split 回退全量），`load_coco` 加载日志追加各 split 照片数；编译验证通过（mylib_ai_network / test_ai_network / ai_cli / train_models） |
| 1.21.0 | 2026-08-23 | YOLOv8 yaml scales 变体加载与构建：`load_config_from_yaml(path, variant)` 解析 `scales:`（命名变体映射 `n/s/m/l/x:[depth,width,max]` 与独立单一缩放 `[d,w,m]`，默认选第一个，保序）；`build_from_config`/`init_from_config` 新增 `variant_name` + `apply_variant()`，`build_backbone`/`build_head` 经 `scale_ch`/`scale_depth` 应用缩放；`model_config` 扩展 `variant_scaling`/`scales`/`max_channels`/`variant_name`；loader 由 `yolov8.h` 移入 `yolov8_network.h`（解 `inference_result` 命名冲突）；test_yolov8_variant 4/4；ai_cli tools 随主工程编译 |
| 1.20.0 | 2026-08-22 | 模型保存逻辑重构：`.pt` 自包含化（元数据内嵌 config，空网络 load 自动重建）；`.json` 配套 `model_serializer::save_weights_binary` 伴生 `.weights.bin`（AI 模块原生二进制保留函数）；黑盒训练器 `train_loop` 实际使用 `cfg.model_format`/`cfg.save_formats` 多格式保存；AUTO 解析落地（YOLOv8→`.pt`/其他→`.json`）；修复 `save_pytorch` 跨容器迭代器断言；test_model_save 4/4 |
| 1.19.0 | 2026-08-21 | DX12 显存缓冲池落地：`dx12_buffer_pool` 真实实现统一 `rhi::buffer_pool`（精确尺寸分组 + pending 延迟退役，不照搬 GL 机制）；gpu_backend directx12 分支建池并 set_pool_linkage；test_dx12_buffer_pool 3/3 用例真实 GPU 通过；DX12 GLSL→HLSL 翻译器不完善确认（直接写 HLSL）（详见第 6 章 6.8） |
| 1.18.0 | 2026-08-20 | GL 加速链优化收官：真 GEMM（im2col+tile shader + 16M 统一分块大图保护）、RHI Buffer/Descriptor 池 + 延迟释放、命令批处理（glFinish 每算子→每批）；P0 修复（批处理空批次丢 recorder，GL loss 22.30→7.30）；新增 test_gl_command_batch 隔离测试（详见第 6 章 6.6） |
| 1.17.0 | 2026-08-19 | bitmap_manager 滑动窗口平滑：`pending_intra_avg()` 5次采样均值平滑削减决策，恢复仍用瞬时值；dag_scheduler 同步改用窗口均值 |
| 1.16.0 | 2026-08-17 | 32字节内存对齐重构：aligned_allocator分配器模板、aligned_vector类型别名、全面替换所有计算向量（conv/dense/norm/loss/optimizer + YOLOv8兼容层）、GEMM/im2col AVX运行时对齐检测兜底 |
| 1.15.0 | 2026-08-11 | train_batch() API 抽离：从 yolov8_network::train() 提取单 batch 训练逻辑（forward→loss→backward→update），旧 train() 标记 deprecated；train_loop 流式架构重构：直接调 train_batch() 避免 epoch/batch 双重循环；epoch/batch 日志分层输出；train_result 新增 fwd_time_seconds/bwd_time_seconds；epoch_display_total_ 全局 epoch 显示 |
| 1.14.0 | 2026-08-11 | 模型保存格式路由：YOLOv8支持.pt格式保存（魔数YOLOV8PT+元数据+权重二进制）；`full_training_config`新增`model_format`/`save_formats`字段；`yolov8_network::save/load`根据文件扩展名自动路由 |
| 1.8.0 | 2026-08-11 | 图像保存路由架构（`image_save_router`）：OpenCV 全面替代 stb_image；CSV 数据流记录；路由分配机制（YOLOv8兼容层/OpenCV直接） |
| 1.7.0 | 2026-07-30 | 推理后处理配置化（`conf_threshold`/`iou_threshold`/`max_detections`）；训练 Loss 三分类拆分（Box/Cls/Dfl）；CSV 和日志输出分量 loss |
| 1.6.0 | 2026-07-30 | 梯度裁剪配置化（`full_training_config.grad_clip_norm`）；DFL 梯度诊断修复；Warmup+余弦退火分母修复；训练参数对齐官方 YOLOv8 |
| 1.5.0 | 2026-07-22 | YOLOv8 损失函数修复：DFL 真实分布训练 + TaskAlignedAssigner + 完整 CIoU 梯度 + 验证 Loss 对齐；梯度归一化修复 |
| 1.4.0 | 2026-07-22 | bitmap_manager 负载感知接入：dag_scheduler 集成 bitmap、decide_subtask_count 全线启用 |
| 1.3.0 | 2026-07-22 | AI调度器纯策略化 + DAG非阻塞Continuation：从独立线程调度器变为纯策略层，bitmap_manager 纯负载监控 |
| 1.2.0 | 2026-07-21 | YOLOv8 线程架构重构：单调度器 + 算子内并行；forward_batch；Mini-batch SGD |
| 1.1.0 | 2026-07-19 | NDJSON 训练集兼容：ndjson_converter、dataset_paths、图像下载 |
| 1.0.0 | 2026-06-18 | 初始架构文档完成 |
| 0.9.0 | 2026-06-10 | GPU 计算着色器集成 |
| 0.8.0 | 2026-06-01 | 兼容层 YOLOv8+GGUF 集成 |
| 0.7.0 | 2026-05-15 | 统一 API 层重构完成 |
| 0.6.0 | 2026-04-20 | 初始核心库开发 |

### YOLOv8 线程架构重构（v1.2.0）

**核心目标**：废除"一个样本一个线程"及"一个 Batch 一个线程"的外层线程分发模式，建立"单调度器 + 算子内并行"架构。

**架构原则**：
- **单调度器**：主线程按拓扑序逐层调用 `layers_[i]->forward()`，不再为每个样本分发任务
- **Batch 降维**：将 N 个样本的 `vector<float>` 拼接为连续 `[N, C, H, W]` 内存块，batch_size 作为第 0 维
- **Intra-op 并行**：算子内部使用库内 `thread::thread_pool` 进行通道级切片 GEMM
- **最小侵入**：仅修改 `yolov8_network` 实现；算子层 `forward(batch_input, batch_size, num_threads)` 已支持，无需修改
- **接口不变**：`network_base::train()` / `predict_batch()` 等虚函数签名保持不变

**关键实现**：

```cpp
// yolov8_network::forward_batch - 单调度器入口
std::vector<std::vector<float>> forward_batch(
    const std::vector<std::vector<float>>& inputs,
    int batch_size,
    int num_threads);

// train() 4 阶段架构
// 阶段1：批量前向传播（一次 forward_batch 调用）
// 阶段2：批量 Loss 计算与梯度聚合（Mini-batch SGD）
// 阶段3：批量反向传播（一次 backward，使用 batch 维度中间状态）
// 阶段4：权重更新（按层串行，避免权重矩阵竞争）
```

**线程交互模型**：
- 主线程：负责 Batch 合并/拆分、按拓扑序逐层调用算子、loss 累加、回调
- 算子层：`forward(batch_input, batch_size, num_threads)` 单线程入口，内部按输出通道切片提交 GEMM 子任务
- 线程池：库内 `thread::thread_pool` 单例（核心+临时线程模型），通道级切片任务并行执行，结果同步回收

**线程安全**：
- 单调度器模式下中间状态保存在各算子成员变量中，无并发访问
- 权重更新按层串行避免权重矩阵竞争
- 算子内 fork-join 模式主线程不在线程池中，无死锁风险
- `concat`/`detect` 的 `set_input_shapes` 已在 `compute_layer_shapes` 阶段一次性设好，避免并行 forward 时竞争

**设计文档**：[docs/compose/plans/2026-07-21-thread-architecture-refactor.md](../../../compose/plans/2026-07-21-thread-architecture-refactor.md)

### AI调度器纯策略化 + DAG非阻塞Continuation（v1.3.0）

**核心目标**：将 AI 调度器从"拥有独立线程的调度器"重构为"纯策略层"，消除角色隔离，所有任务通过物理线程池执行。

**架构变更**：

- **ai_scheduler 纯策略化**：移除 `scheduler_threads_`、`inter_deque_`、`intra_deques_` 等线程相关成员，所有任务通过 `thread::pool.submit()` 委托给物理线程池
- **bitmap_manager 纯负载监控**：从"角色控制"变为"纯负载监控"，移除 `get_role()`、`thread_roles_` 等角色控制接口，新增 `decide_subtask_count()` 负载感知切片决策
- **dag_scheduler 非阻塞Continuation**：使用 CAS 门控（0→-1）+ `shared_ptr<atomic<int>>` 局部计数器实现非阻塞提交，submitor 立即返回，最后一个 subtask 触发 `on_node_complete`

**线程交互模型**：
- **纯策略层**：ai_scheduler 不创建线程，只做策略决策（inter-op/intra-op 标签分配、负载感知）
- **dag_scheduler**：负责 DAG 拓扑执行，intra-op 切片任务通过 pool.submit() 分发
- **物理线程池**：`thread::pool` 统一执行所有任务，核心线程 + 临时线程自动调度

### YOLOv8 损失函数修复（v1.5.0）

**核心目标**：修复 YOLOv8 兼容层损失函数的三项 P0/P1 级问题——DFL 不是训练、目标分配不匹配官方设计、验证 Loss 不可比。

**问题定位**：
| # | 优先级 | 问题 | 位置 | 影响 |
|---|--------|------|------|------|
| 1 | P0 | DFL 损失为硬编码 `0.1f` 占位，`dfl_grad = 0` | `detect_head.cpp:680-690` | DFL 训练完全不工作 |
| 2 | P0 | 简单 IoU 阈值分配替代 TaskAlignedAssigner | `detect_head.cpp:600-626` | 多 GT 竞争覆盖，部分 GT 无监督信号 |
| 3 | P1 | 验证 Loss 使用均值 MSE，与训练不可比 | `yolov8_network.cpp:1726-1738` | 模型选择不可靠 |

**数据流变更**：

```
旧 pipeline:
  forward_training() → raw feature map
    ↓ decode_training_output()           ← DFL 坍缩为 4 个坐标
    decoded boxes [x1,y1,x2,y2,cls_logits]
    ↓ compute_yolov8_loss()              ← DFL loss = 0.1 占位
    grad on decoded boxes (尺寸不匹配!)
    ↓ detect::backward()

新 pipeline:
  forward_training() → raw feature map
    ↓ compute_yolov8_loss_with_raw()
     ├── decode DFL → boxes + scores
     ├── TaskAlignedAssigner (Top-K=13, sqrt(IoU×cls_score))
     ├── CIoU loss (完整 αv 梯度链式回传至 DFL logits)
     ├── DFL loss (调用 real dfl_loss(), 梯度非零)
     └── BCE (所有样本等权, 归一化)
    grad on raw output (尺寸匹配 detect::backward)
```

**关键新增 API**：
```cpp
// 统一 decode + loss（替代两阶段 decode + loss）
static float compute_yolov8_loss_with_raw(
    const std::vector<float>& raw_output,        // forward_training 输出
    const std::vector<std::tuple<int,int,int>>& input_shapes,  // 三尺度
    const std::vector<int>& strides,             // [8,16,32]
    int num_classes, int reg_max,
    const std::vector<float>& targets,           // [M,5] GT
    float box_weight, float cls_weight, float dfl_weight,
    std::vector<float>& grad,                    // 梯度直写 raw_output 布局
    const small_object_config& small_obj_cfg
);

// 批量版本
static float compute_yolov8_loss_batch_with_raw(
    const std::vector<std::vector<float>>& batch_raw_output,
    // ... 同上 ...
    std::vector<std::vector<float>>& batch_grad
);

// 单个 anchor 解码辅助
static DecodedAnchor decode_single_anchor(
    const float* scale_data, int H, int W, int stride,
    int reg_max, int num_classes, int si, int h, int w,
    float anchor_x, float anchor_y
);
```

**设计文档**：[yolov8_loss_fix_plan.md](../../../yolov8_loss_fix_plan.md)

### bitmap_manager 负载感知接入（v1.4.0）

**核心目标**：解决 dag_scheduler 跳过 ai_scheduler 导致 bitmap 无感知的问题，使线程并发控制覆盖所有 intra-op 任务分发路径。

**关键实现**：

```cpp
// dag_scheduler 集成 bitmap_manager
class shared_state {
    bitmap_manager* bitmap_ = nullptr;  // 新增 bitmap 指针
};

// subtask 生命周期通知 bitmap
state->bitmap_->on_task_submitted(task_tag::INTRA_OP);  // 提交前
// ... subtask 执行 ...
state->bitmap_->on_task_completed(task_tag::INTRA_OP);   // 完成后
```

**decide_subtask_count 全线调用**（6处接入）：
- **forward**：`register_dag_forward_conv` 切片数改由 bitmap 决策（替代硬编码 `(ch+31)/32`）
- **backward**：simple/batch train 的 conv->backward() 线程数改由 bitmap 决策
- **权重更新**：simple/batch train 的 CONV 层切片数改由 bitmap 决策

**并发控制原理**：
- `pending_intra_tasks_` 原子计数器追踪池中堆积的 intra-op 任务数
- **滑动窗口平滑**（v1.17.0）：`pending_intra_avg()` 维护 5 次采样的环形缓冲，削减决策使用窗口均值（避免毛刺触发频繁调整），恢复决策使用瞬时值（负载降下来立即恢复）
- 当均值超过阈值时，`decide_subtask_count()` 自动削减切片数，避免线程池过载到 max_threads
- 线程池层面也有临时线程扩展（max_threads = core_threads × 2），bitmap 提供软件层面的提前控制

### NDJSON 训练集兼容（v1.1.0）

支持 YOLO 格式 NDJSON 训练集文件的解析和转换：

```cpp
#include <AI/network/api/ndjson_converter.h>
#include <AI/network/api/dataset_paths.h>
#include <AI/network/api/data_loader.h>

using namespace AI::network::api;

// 方式 1：直接加载 NDJSON（自动转换 + 缓存）
dataset_config config;
config.download_images = true;  // 可选：下载图像
auto ds = dataset_loader::load("puss-anime.ndjson", dataset_format::NDJSON, config);

// 方式 2：手动转换
auto result = ndjson_converter::convert("puss-anime.ndjson", config);
if (result.ok()) {
    auto coco = result.value();
    // coco.annotations/instances.json 已生成
}

// 数据集路径工具
std::string name = dataset_paths::extract_dataset_name("path/to/puss-anime.ndjson");
auto dir = dataset_paths::get_dataset_dir(name);          // <exe>/res/datasets/puss-anime/
auto coco_path = dataset_paths::get_coco_annotations_path(name);  // .../annotations/instances.json
bool has_cache = dataset_paths::has_coco_dataset(name);   // 检查缓存是否存在
```

**转换流程**：
1. 解析 NDJSON 元数据（`type: "dataset"`）获取类别映射
2. 解析图像记录（`type: "image"`）获取文件名、尺寸、标注
3. YOLO 坐标转换：`[class_id, x_center, y_center, width, height]`（归一化）→ COCO `[x_min, y_min, width, height]`（像素）
4. 生成 COCO JSON 并保存到 `<exe>/res/datasets/<name>/annotations/instances.json`
5. （可选）从 URL 下载图像到 `<exe>/res/datasets/<name>/images/`
