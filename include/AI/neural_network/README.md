# neural_network 模块

> AI 模块下的模块化神经网络架构，提供模块化、可插拔的神经网络实现与完整的训练/推理闭环。

## 职责

- 核心接口：算子（OperatorBase）、损失、网络、张量（Tensor）、可训练参数（Parameter）
- 注册表：基于 `runtime::TypeRegistry` 的算子 / 损失函数动态注册
- 算子：Conv2d / Dense / Activation / BatchNorm，均迁移为**有状态可训练**契约
- 训练/推理框架：优化器、学习率调度、训练器、数据加载、推理引擎、检查点导入导出
- 版本路由与运行时调度、GEMM 优化与 CPU 能力检测

开发手册见 [docs/开发手册/ai/neural_network/](../../../docs/开发手册/ai/neural_network/)。

## 目录结构

```
AI/neural_network/
├── core/                        # 核心接口
│   ├── tensor.h                 # 张量（含 grad_ 梯度、reshape/flatten、逐元素/归约运算）
│   ├── operator.h               # 算子基类（有状态可训练契约）
│   ├── network.h                # 网络接口
│   ├── loss.h                   # 损失函数基类
│   ├── config.h                 # 配置结构
│   ├── gemm.h / cpu_dispatch.h  # GEMM 实现与 CPU 指令集自动路由
├── basic/
│   ├── parameter.h              # 可训练参数容器（权重 + 梯度）
│   └── basic_network.h          # 基础网络实现
├── registry/                    # 算子 / 损失函数注册表
├── operators/                   # 算子实现（conv2d / dense / activation / batch_norm）
├── builder/                     # 配置驱动的网络构建器
├── config/                      # JSON 配置解析
├── versioning/                  # 版本管理 + 检查点导入导出
│   ├── version_router.h / model_handler.h / v1_handler.h / v2_handler.h
│   └── checkpoint_io.h          # JSON / YAML / ONNX 三格式检查点
├── training/                    # 训练框架
│   ├── optimizer.h              # SGD / Adam / AdamW（权重衰减 + 梯度裁剪 + NaN 防御）
│   ├── lr_scheduler.h           # Step / Cosine / Exponential 学习率调度
│   └── trainer.h                # 训练器（梯度积累 + MSE + 检查点）
├── data/                        # 数据加载
│   ├── dataset.h                # Dataset / Sample / Batch / DataLoader（批处理 + shuffle）
│   └── ndjson_dataset.h         # NDJSON 文本数据集
├── inference/
│   └── inference_engine.h       # 推理引擎（前向 / 批量 / softmax+topk / set_training）
└── runtime/                     # 运行时调度（RuntimeScheduler + DAG）
```

## 有状态算子契约

算子在 `core/operator.h` 中定义为**有状态可训练模型**，废弃旧的 `forward(input, config)` 签名：

```cpp
class OperatorBase {
public:
    virtual mylib::result<Tensor> forward(const Tensor& input);              // 前向（用内部参数）
    virtual mylib::result<Tensor> backward(const Tensor& grad_output);       // 反向（回填参数梯度）
    virtual const std::vector<Parameter*>& parameters();                     // 参数统一访问
    virtual mylib::result<void> init_params(std::mt19937& rng);             // 参数初始化
    virtual std::string type() const;
    virtual size_t param_count() const;
    virtual mylib::result<std::string> serialize() const;
    virtual mylib::result<void> deserialize(const std::string& data);
};
```

- 权重/偏置内建于算子（`Parameter`，含 `grad()`），不再由 config 传入
- `parameters()` 暴露可训练参数，供 Optimizer 与 CheckpointIO 使用
- 优化器状态（Adam 的 m/v/t、SGD 动量）由 Optimizer 在**外部 map** 维护，不写入算子

## 训练/推理闭环关键接口

| 组件 | 头文件 | 关键接口 |
|------|--------|----------|
| 优化器 | `training/optimizer.h` | `Optimizer`：`add_parameters` / `step` / `zero_grad` / `set_learning_rate`；`OptimizerKind{ SGD, Adam, AdamW }` |
| 学习率调度 | `training/lr_scheduler.h` | `LRScheduler`：`step(opt, epoch)` / `current_lr()`；`LRSchedulerKind{ None, Step, Cosine, Exponential }` |
| 训练器 | `training/trainer.h` | `Trainer`：`run(ops, batches)` / `save` / `load`；含梯度积累与 MSE 损失 |
| 数据集/加载器 | `data/dataset.h` | `Dataset` / `Sample` / `Batch` / `Augmentor` / `DataLoader::load_batches` |
| NDJSON 数据集 | `data/ndjson_dataset.h` | `NdjsonDataset(path)`（逐行 `{input,target}` 或纯数组两种行格式） |
| 推理引擎 | `inference/inference_engine.h` | `InferenceEngine`：`forward` / `forward_batch` / `postprocess` / `save` / `load` / `set_training` |
| 检查点 | `versioning/checkpoint_io.h` | `CheckpointIO`：`save_json/yaml/onnx` / `save` / `load_into`（三格式回环一致） |

## 依赖

- `runtime` 模块：`TypeRegistry`、`result<T>`、`CpuProbe`
- `nlohmann/json`：JSON 解析（NDJSON / 检查点 JSON）
- 编译目标并入 `mylib_AI`

## 测试

`tests/ai/neural_network/` 下含 `test_core_interfaces` / `test_operators` / `test_optimizer` / `test_lr_scheduler` / `test_dataset` / `test_trainer` / `test_inference` / `test_checkpoint` / `test_conv2d_op` / `test_bn_op` / `test_yolov8_train` 等。