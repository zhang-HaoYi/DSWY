# 内置算子

## 概述

`neural_network` 模块提供以下内置算子，可通过注册表动态创建。

## 算子列表

| 算子类型 | 说明 | 参数 |
|----------|------|------|
| `conv2d` | 2D 卷积算子 | in_channels, out_channels, kernel_size, stride, padding |
| `dense` | 全连接算子 | in_size, out_size, use_bias |
| `relu` | ReLU 激活函数 | 无 |
| `sigmoid` | Sigmoid 激活函数 | 无 |
| `batch_norm` | 批归一化（训练/推理两态） | num_features, epsilon, momentum |
| `max_pool` | 最大池化 | pool_size, stride, padding |
| `avg_pool` | 平均池化 | pool_size, stride, padding |
| `silu` | SiLU 激活函数（yolov8 backbone 用） | 无 |
| `upsample` | 上采样（nearest / bilinear） | scale_factor, mode |
| `concat` | 通道拼接（多输入） | dim |
| `c2f` | YOLOv8 C2f 复合算子 | in_channels, out_channels, n, shortcut |
| `sppf` | YOLOv8 SPPF 复合算子 | in_channels, out_channels, kernel_size |
| `conv_bn_silu` | 融合算子（推理态 conv→bn→silu 单 pass 融合，训练态走子链） | 自动推导生成，无需手写配置 |
| `detect_head` | YOLOv8 检测头 | in_channels_list, num_classes, reg_max |

## 卷积算子 (Conv2dOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `in_channels` | int | - | 输入通道数 |
| `out_channels` | int | - | 输出通道数 |
| `kernel_size` | int | - | 卷积核大小 |
| `stride` | int | 1 | 步幅 |
| `padding` | int | 0 | 填充 |

### 使用示例

```json
{
    "type": "conv2d",
    "name": "conv1",
    "params": {
        "in_channels": 3,
        "out_channels": 64,
        "kernel_size": 3,
        "stride": 1,
        "padding": 1
    }
}
```

### 实现

```cpp
class Conv2dOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override {
        // 实现卷积前向传播...
    }
    
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override {
        // 实现卷积反向传播...
    }
    
    std::string type() const override { return "conv2d"; }
    size_t param_count() const override { return 0; }  // 实际参数在 weights 中
};
```

## 全连接算子 (DenseOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `in_size` | int | - | 输入大小 |
| `out_size` | int | - | 输出大小 |
| `use_bias` | bool | true | 是否使用偏置 |

### 使用示例

```json
{
    "type": "dense",
    "name": "fc1",
    "params": {
        "in_size": 512,
        "out_size": 10,
        "use_bias": true
    }
}
```

### 实现

```cpp
class DenseOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override {
        // 实现全连接前向传播...
    }
    
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override {
        // 实现全连接反向传播...
    }
    
    std::string type() const override { return "dense"; }
    size_t param_count() const override { return 0; }
};
```

## ReLU 激活函数 (ActivationOperator)

### 参数

无额外参数。

### 使用示例

```json
{
    "type": "relu",
    "name": "relu1"
}
```

### 实现

```cpp
class ActivationOperator : public OperatorBase {
public:
    enum class ActivationType {
        RELU,
        SIGMOID,
        TANH,
        LEAKY_RELU
    };
    
    ActivationOperator(ActivationType type);
    
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override {
        // 实现激活函数前向传播...
    }
    
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override {
        // 实现激活函数反向传播...
    }
    
    std::string type() const override { return "activation"; }
    size_t param_count() const override { return 0; }
    
private:
    ActivationType activation_type_;
};
```

## Sigmoid 激活函数

### 参数

无额外参数。

### 使用示例

```json
{
    "type": "sigmoid",
    "name": "sigmoid1"
}
```

## 批归一化算子 (BatchNormOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `num_features` | int | - | 特征数 |
| `epsilon` | float | 1e-5 | 数值稳定性 |
| `momentum` | float | 0.1 | 动量 |

### 使用示例

```json
{
    "type": "batch_norm",
    "name": "bn1",
    "params": {
        "num_features": 64
    }
}
```

## 最大池化算子 (MaxPoolOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `pool_size` | int | - | 池化窗口大小 |
| `stride` | int | pool_size | 步幅 |
| `padding` | int | 0 | 填充 |

### 使用示例

```json
{
    "type": "max_pool",
    "name": "pool1",
    "params": {
        "pool_size": 2,
        "stride": 2
    }
}
```

## 平均池化算子 (AvgPoolOperator)

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `pool_size` | int | - | 池化窗口大小 |
| `stride` | int | pool_size | 步幅 |
| `padding` | int | 0 | 填充 |

### 使用示例

```json
{
    "type": "avg_pool",
    "name": "pool1",
    "params": {
        "pool_size": 2,
        "stride": 2
    }
}
```

## SiLU 激活函数 (SiluOperator)

SiLU（Sigmoid Linear Unit）激活函数，公式为 `SiLU(x) = x * sigmoid(x)`，是 YOLOv8 backbone 中的标准激活函数。**已具备 GPU 快路径**（提交 964de7b）：多继承 `OperatorBase + gpu::GpuOperator`，`supports_gpu()=true`、`gpu_kernel_supported()=true`，实现 `forward_device`（forward + backward，仿 activation 样板）；elementwise shader 增 silu 前向 `y=x·σ(x)` / 反向 `dX=dY·(σ+x·σ·(1−σ))` 两段 GLSL——消除每层 conv 后 silu 断点。

### 参数

无额外参数。

### 使用示例

```json
{
    "type": "silu",
    "name": "silu1"
}
```

### 实现

```cpp
class SiluOperator : public OperatorBase {
public:
    // 前向传播：y = x * sigmoid(x)
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：dx = dy * (sig + y * (1 - sig))
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    std::string type() const override;

private:
    Tensor cached_sigmoid_;  // 缓存前向 sigmoid(x)
    Tensor cached_output_;   // 缓存前向输出 y = x * sig
};
```

## 上采样算子 (UpsampleOperator)

支持最近邻（nearest）和双线性（bilinear）两种上采样模式，用于 YOLOv8 FPN neck 中的特征图放大。

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `scale_factor` | int | 2 | 上采样倍数 |
| `mode` | string | "nearest" | 上采样模式："nearest" 或 "bilinear" |

### 使用示例

```json
{
    "type": "upsample",
    "name": "upsample1",
    "params": {
        "scale_factor": 2,
        "mode": "nearest"
    }
}
```

### 实现

```cpp
class UpsampleOperator : public OperatorBase {
public:
    UpsampleOperator();
    UpsampleOperator(int scale_factor, const std::string& mode = "nearest");

    // 前向传播：nearest 模式下按 scale_factor 上采样
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 反向传播：nearest 模式下将 scale_factor x scale_factor 块的梯度求和还原
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

private:
    int scale_factor_ = 2;
    std::string mode_ = "nearest";
    std::vector<size_t> cached_input_shape_;  // 缓存输入形状供 backward
};
```

## 通道拼接算子 (ConcatOperator)

沿指定维度拼接多个输入张量，用于 YOLOv8 FPN neck 中 FPN 特征融合。支持 `forward_multi` / `backward_multi` 多输入接口。

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `dim` | int | 1 | 拼接维度（默认 1 = 通道维） |

### 使用示例

```json
{
    "type": "concat",
    "name": "neck_concat1",
    "params": {
        "dim": 1
    }
}
```

### 实现

```cpp
class ConcatOperator : public OperatorBase {
public:
    ConcatOperator();
    explicit ConcatOperator(int dim);

    // 兼容接口（仅处理第一个输入）
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 多输入前向：沿 dim 拼接多个输入张量
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs);

    // 反向传播：按原尺寸沿 dim split 梯度
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 多输出反向：返回所有输入的梯度
    mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output);

private:
    int dim_ = 1;
    std::vector<size_t> cached_split_sizes_;  // 各输入在 dim 维的大小
};
```

## 复合算子基类 (CompositeOperator)

复合算子基类，管理子算子链并提供默认的按序 forward 和逆序 backward。C2f、SPPF、DetectHead 均继承此类。

### 设计说明

- 子类在 `setup()` 中通过 `add_sub_operator` / `create_sub` 构建子算子链
- `parameters()` 递归收集所有子算子的参数（首次调用时缓存）
- 复合算子不直接序列化（`serialize` / `deserialize` 返回 failure）

```cpp
class CompositeOperator : public OperatorBase {
public:
    // 默认 forward：按序执行子算子链
    mylib::result<Tensor> forward(const Tensor& input) override;
    // 默认 backward：逆序执行子算子链
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    // 递归收集所有子算子参数
    const std::vector<Parameter*>& parameters() override;

protected:
    void add_sub_operator(std::shared_ptr<OperatorBase> op);
    mylib::result<std::shared_ptr<OperatorBase>> create_sub(
        const std::string& type, const OperatorConfig& config);
};
```

## C2f 复合算子 (C2fOperator)

YOLOv8 C2f 模块，结构为：`cv1(1x1 Conv+BN+SiLU) → chunk(2) → n × Bottleneck(带可选 shortcut) → concat → cv2(1x1 Conv+BN+SiLU)`。是 YOLOv8 backbone 和 neck 中的核心模块。

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `in_channels` | int | - | 输入通道数 |
| `out_channels` | int | - | 输出通道数 |
| `n` | int | - | Bottleneck 数量 |
| `shortcut` | bool | true | 是否使用残差连接 |

### 使用示例

```json
{
    "type": "c2f",
    "name": "stage2",
    "params": {
        "in_channels": 32,
        "out_channels": 32,
        "n": 1,
        "shortcut": true
    }
}
```

### 实现

```cpp
class C2fOperator : public CompositeOperator {
public:
    mylib::result<void> setup(const OperatorConfig& config);
    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

private:
    // cv1 = Conv2d + BN + SiLU
    std::vector<std::shared_ptr<OperatorBase>> cv1_ops_;
    // n 个 Bottleneck，每个 = Conv2d + BN + SiLU + Conv2d + BN + SiLU
    std::vector<std::vector<std::shared_ptr<OperatorBase>>> bottleneck_ops_;
    // cv2 = Conv2d + BN + SiLU
    std::vector<std::shared_ptr<OperatorBase>> cv2_ops_;
};
```

## SPPF 复合算子 (SPPFOperator)

YOLOv8 SPPF（Spatial Pyramid Pooling - Fast）模块。结构为：`cv1(1x1 Conv+BN+SiLU) → 3 × MaxPool → concat → cv2(1x1 Conv+BN+SiLU)`。通过多尺度最大池化捕获不同尺度的上下文信息。

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `in_channels` | int | - | 输入通道数 |
| `out_channels` | int | - | 输出通道数 |
| `kernel_size` | int | 5 | MaxPool 窗口大小 |

### 使用示例

```json
{
    "type": "sppf",
    "name": "sppf",
    "params": {
        "in_channels": 256,
        "out_channels": 128,
        "kernel_size": 5
    }
}
```

### 实现

```cpp
class SPPFOperator : public CompositeOperator {
public:
    mylib::result<void> setup(const OperatorConfig& config);
    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

private:
    // cv1: Conv + BN + SiLU
    // mp1, mp2, mp3: MaxPool2d(kernel_size, stride=1, padding=kernel_size/2)
    // cv2: Conv + BN + SiLU
};
```

### Forward 逻辑

```
x0 = cv1(input)
x1 = mp1(x0), x2 = mp2(x1), x3 = mp3(x2)
output = cv2(cat([x0, x1, x2, x3]))
```

## 融合算子 (ConvBnSiLUOperator)

YOLOv8 推理优化融合算子，把 `conv2d → batch_norm → silu` 三连折叠为单 pass 融合 forward。训练态走子链逐算子、反向委托子链，数值与原子链严格一致。

> 注：此算子**不通过配置手写生成**，由 `DAGBuilder::build()` 自动推导 pass `fuse_conv_bn_silu` 检测单入单出的叶子链 `conv2d→batch_norm→silu` 折叠而来，用户配置无需改动。`"conv_bn_silu"` 已登记进 `builtin_registry`（layout=image）。

### 参数

无独立参数；其子算子为自动推导时保留的 conv / bn / silu 配置，`type()` 返回 `"conv_bn_silu"`。

### 推理态融合逻辑

把 BN 变换 `y = γ·(x−μ)/√(σ²+ε) + β` 折叠进卷积权重/偏置得到 `w' = γ·w/√(σ²+ε)`、`b' = γ·(b−μ)/√(σ²+ε) + β`，一次卷积遍历叠加偏置后直接施加 SiLU：`out = silu(conv_w'(x) + b')`。单 pass 遍历即得到已过 SiLU 的输出，省去中间 BN 张量与额外激活 kernel。

### 使用 / 自动触发

```cpp
// 正常构建 conv→bn→silu 的 triples，build() 会自动折叠为 conv_bn_silu 节点
auto cfg = builder::ConfigParser::parse(yolov8_or_cnn_json).value();
training::DAGTrainer trainer;
trainer.build(cfg);   // 内部自动执行 fuse_conv_bn_silu pass
```

推理态需经 `InferenceEngine::set_training(false)`（现遍历线性链 + `dag_state_` 全部算子级联）进入 BN running 统计并触发融合分支。

### 实现

```cpp
class ConvBnSiLUOperator : public CompositeOperator {
public:
    // setup 时构建 conv → bn → silu 子链
    mylib::result<void> setup(const OperatorConfig& config);

    // 训练态：走子链顺序 forward（数值与原子链一致）
    mylib::result<Tensor> forward(const Tensor& input) override;
    // 推理态：单 pass 融合 forward（BN 折叠进卷积 + 内联 SiLU）
    // 反向委托子链逆序 backward
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    std::string type() const override { return "conv_bn_silu"; }
};
```

### 性能实测与路由一致性（2026-09-01，bf6459c）

- **路由一致性**：`DAGBuilder::build()` 的 `fuse_conv_bn_silu` pass 会改写连接（conv2d→bn→silu 折叠），故 `DAGBuildResult` 新增成员 `connections`（保存融合后的生效连接）；`DAGTrainer` 保存 `dag_state_->connections = dag->connections`，`InferenceEngine::execute_dag_forward_` 的 DAG 前向由原始 `config.connections` 改用 `dag->connections`，保证前向路由与融合结果一致（否则缺 'silu_1'/'bn_1'，融合算子上线后真实训练无法执行）。
- **CPU 推理性能（Release / 真实单图，仅作参考）**：`test_gpu_cpu_benchmark` 推理 30 轮 CPU 平均 258ms/轮（自动融合后的 DAG 前向）；融合相对非融合净收益 <100ms/轮，加速主要体现在 CPU 推理（训练态走子链，推理态才融合）。
- **训练基线**：`test_yolov8_real_train` 30 轮 loss 24.36→8.68（final 8.681449，test_loss 8.67），总 27924ms（含每 5 轮 val），CPU 训练基线精确复现、不漂移。

### 融合算子 GPU 接入（提交 964de7b，2026-09-01）

`ConvBnSiLUOperator` 多继承 `CompositeOperator + gpu::GpuOperator` 接入 GPU（`supports_gpu()=true`、`gpu_kernel_supported()=true`、`forward_device()`、`forward_gpu_impl()`）：

- **silu GPU 核**：`SiluOperator` 多继承 `OperatorBase + gpu::GpuOperator`，`forward_device`（forward + backward，仿 activation 样板）；elementwise shader 增 silu 前/反向 GLSL。
- **训练态** `forward_device → training_gpu_forward()`：逐子算子（conv2d/batch_norm/silu）调 `forward_device` 委托各自 GPU 核（设备一致性 + 最少传输，后层自管理）；GPU 失败回退 CPU。
- **推理态** `forward_device → run_gpu_forward() → forward_gpu_impl()`：权重预合成（`W'=γ·inv_std·W`、`b'=γ·inv_std·(b−μ)+β`）+ 单一 `cbs_shader.h`（每线程一个输出像素，`glDispatchCompute(OW, OH, B*OC)`）；GPU 失败回退 CPU。
- **conv2d 访问器**：`conv2d_operator.h` 新增 `get_in_channels()/get_out_channels()/get_kernel_size()/get_stride()/get_padding()` 公开结构访问器，供 CBS 预合成读取卷积结构参数。
- **dispatch 观测**：`rhi/compute_shader.h` 的 `compute_shader_dispatcher` 增线程安全 dispatch 计数（`std::atomic dispatch_count_` + `dispatch_count()/reset_dispatch_count()`，`dispatch_global` 内自增）；`test_gpu_cpu_benchmark` 打印 "GPU 真实 dispatch 次数"（`TrainBench/InferBench.dispatches_gpu`）。
- **实测（如实）**：推理端 GPU dispatch **0→16**（CBS 等 GPU 核真实运行）、GPU/CPU 输出一致（推理用例 PASSED）——**推理融合 CBS GPU 已生效**；训练端 GPU dispatch 非 0（conv2d_forward / bn_stats_forward / bn_output / silu_forward 子链在跑）且**批处理已真正启用**（is_batching=true，dispatch_count=2100），训练端 GPU 全 DAG 已达成。
- **误报纠正**：此前曾称"训练端 GPU 全 DAG 验收达成"——**错误**（当时 dispatch=0、纯 CPU 回退，"GPU 可运行"只是 CPU 回退不崩溃，不证明 GPU 生效），本轮用 dispatch 计数观测后纠正。
- **DX12(HLSL) 原生（2026-09-02）**：`cbs_shader.h` 新增 `k_conv_bn_silu_forward_hlsl`（DX12 原生 HLSL，含 push\_constant\_1\_9/10/11 占位对齐 cbuffer），算子按 `compute_context.backend()==directx12` 选 HLSL 否则 GLSL；`elementwise_shader.h` 新增 silu 前/反向 HLSL。新测试 `test_gpu_dx12_cbs_silu`（tests/ai/neural\_network/test\_gpu\_dx12\_cbs\_silu.cpp，OpenGL+DX12 双后端 SiLU/CBS 前向反向对拍 PASSED、max\_diff~1e-7），CMakeLists 已登记。**silu/CBS 已领跑 DX12 原生**；conv2d/bn/dense/pooling/activation 仍仅 GLSL、DX12 下会回退 CPU。
- **开关字段**：是否执行自动融合由 `NetworkConfig::operator_fusion`（默认 `true`）控制——开启自动折叠（推理态 CBS 快路径），关闭则保留原始独立 conv/bn/silu 算子（供训练态走各自 GPU forward+backward）；DAG 内 pass 辅助函数 `fuse_conv_bn_silu(config)` 名不变。
- **推理融合双模式性能对拍（实测，2026-09-02）**：`test_gpu_cpu_benchmark` 推理基准扩展为融合开/关 × CPU/OpenGL 四组（真实单图数据集、推理 30 轮、空白模型 YOLOV8N 640×640/1 类、CPU AVX-512）：

  | 推理模式 | 端 | 总耗时 | 平均每轮 | GPU dispatch | GPU/CPU 时间比 |
  |----------|----|--------|----------|--------------|----------------|
  | 融合开（conv_bn_silu/CBS 单 pass） | CPU | 7694~7710 ms | 约 256.5~257.0 ms/轮 | - | - |
  | 融合开 | OpenGL(GPU) | 约 8522 ms | 约 284.1 ms/轮 | 2730 | 约 1.09~1.11x |
  | 融合关（独立 conv/bn/silu 算子） | CPU | 7679~7742 ms | 约 256~258 ms/轮 | - | - |
  | 融合关 | OpenGL(GPU) | 约 8401 ms | 约 280.0 ms/轮 | 3570 | 约 1.09x |

  结论：融合关 GPU dispatch（3570）高于融合开（2730）——融合确实减少 dispatch 次数；但整体推理时间两者相当（GPU 端融合开仅略慢约 1.09x），融合推理加速收益在「空白模型/小图」下不明显（与既有「CPU 融合推理净收益 <100ms/轮」一致）；GPU 端此时比 CPU 略慢（~1.1x），因 GPU 小图推理仍受每轮同步/多算子开销主导；两端 GPU/CPU 输出 `max_diff=0.000000` 数值完全一致。

## YOLOv8 检测头 (DetectHeadOperator)

YOLOv8 检测头复合算子，管理 3 个分类头（cls_heads）和 3 个回归头（reg_heads），均为 1x1 Conv2d。训练模式 `forward_multi` 返回原始 logits（cls + reg 拼接）；推理模式提供 `dfl_decode` 和 `nms` 静态方法。

### 参数

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `in_channels_list` | int[] | - | 各尺度输入通道数（如 [64, 128, 256]） |
| `num_classes` | int | - | 类别数（如 80） |
| `reg_max` | int | 16 | DFL 回归分布维度 |

### 使用示例

```json
{
    "type": "detect_head",
    "name": "detect",
    "params": {
        "in_channels_list": [64, 128, 256],
        "num_classes": 80,
        "reg_max": 16
    }
}
```

### 实现

```cpp
class DetectHeadOperator : public CompositeOperator {
public:
    mylib::result<void> setup(const OperatorConfig& config);

    // 训练模式：返回所有尺度的 cls/reg 原始 logits
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs);

    // 推理辅助方法：dfl_decode 输出「像素·锚点相关 ltrb」
    // 绝对像素 ltrb = anchor 中心 ± dec（dec 即像素距离；anchor 中心 = (grid+0.5)*stride）
    static std::vector<float> dfl_decode(
        const std::vector<float>& distribution, int reg_max);
    static std::vector<Detection> nms(
        const std::vector<Detection>& detections, float iou_threshold);

    // 检测结果（绝对像素 ltrb，像素坐标系）
    struct Detection {
        float l, t, r, b;    // 左/上/右/下
        int class_id;
        float score;
    };

private:
    std::vector<std::shared_ptr<Conv2dOperator>> cls_heads_;  // 分类头
    std::vector<std::shared_ptr<Conv2dOperator>> reg_heads_;  // 回归头
};
```

## 添加自定义算子

### 步骤

1. 实现 `OperatorBase` 接口
2. 创建静态注册器
3. 在 CMakeLists.txt 中添加源文件

### 示例

```cpp
// my_custom_operator.h
#pragma once

#include "AI/neural_network/core/operator.h"

namespace AI::neural_network::operators {

class MyCustomOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override;
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override;
    std::string type() const override { return "my_custom"; }
    size_t param_count() const override { return 0; }
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;
};

} // namespace AI::neural_network::operators
```

```cpp
// my_custom_operator.cpp
#include "my_custom_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

namespace AI::neural_network::operators {

// ... 实现方法 ...

// 静态注册
struct MyCustomRegistrar {
    MyCustomRegistrar() {
        registry::OperatorRegistry::register_operator("my_custom",
            []() { return std::make_unique<MyCustomOperator>(); });
    }
};

static MyCustomRegistrar registrar;

} // namespace AI::neural_network::operators
```

## 算子组合示例

```json
{
    "name": "simple_cnn",
    "version": "1.0",
    "operators": [
        {
            "type": "conv2d",
            "name": "conv1",
            "params": {
                "in_channels": 3,
                "out_channels": 32,
                "kernel_size": 3,
                "padding": 1
            }
        },
        {
            "type": "batch_norm",
            "name": "bn1",
            "params": {
                "num_features": 32
            }
        },
        {
            "type": "relu",
            "name": "relu1"
        },
        {
            "type": "max_pool",
            "name": "pool1",
            "params": {
                "pool_size": 2
            }
        },
        {
            "type": "dense",
            "name": "fc1",
            "params": {
                "in_size": 32 * 16 * 16,
                "out_size": 10
            }
        }
    ],
    "connections": [
        {"from": "input", "to": "conv1"},
        {"from": "conv1", "to": "bn1"},
        {"from": "bn1", "to": "relu1"},
        {"from": "relu1", "to": "pool1"},
        {"from": "pool1", "to": "fc1"},
        {"from": "fc1", "to": "output"}
    ]
}
```

## GPU 算子（2026-09-01）

### 概述

首批 5 个算子支持 GPU 快路径，基于 RHI compute shader dispatcher 实现。遵循**设备一致性 + 最少传输**原则：同链零传输、跨边界 ≤1 次上传、GPU 不可用/超显存预算静默回退 CPU。

### 架构

- `OperatorBase` 仅新增默认回退钩子 `supports_gpu()`（默认 false）与 `forward_device()`（默认回退 forward）
- GPU 核经独立 `GpuOperator` 基类承载（多继承 `OperatorBase + GpuOperator`），不污染算子抽象层
- GLSL 约束：`【约束】uniform必须命名为push_constant_1_N，全部为int类型`

### 已 GPU 化算子

| 算子 | forward | backward | shader 文件 |
|------|---------|----------|-------------|
| 激活（ReLU/Sigmoid/Tanh/LeakyReLU） | `elementwise_shader.h` | `elementwise_shader.h`（backward） | `elementwise_shader.h` |
| **SiLU**（YOLOv8 backbone 用，964de7b） | `elementwise_shader.h`（`y=x·σ(x)`） | `elementwise_shader.h`（`dX=dY·(σ+x·σ·(1−σ))`） | `elementwise_shader.h` |
| Pooling（Max/Avg，限 2×2/stride2/偶数 H/W） | `pooling_shader.h` | CPU 回退 | `pooling_shader.h` |
| Dense 全连接 | `dense_shader.h` | `dense_shader.h`（grad_input/weights/bias） | `dense_shader.h` |
| BatchNorm 批归一化 | `batch_norm_shader.h`（训练态 2-pass） | `batch_norm_shader.h`（backward） | `batch_norm_shader.h` |
| Conv2d 卷积（直卷） | `conv2d_shader.h` | `conv2d_shader.h`（grad_input/weights/bias） | `conv2d_shader.h` |
| **C2f**（YOLOv8 复合算子，1.14.24） | ✅ **GPU 驻留**（`forward_device` 全链子算子委托：cv1 → 各 bottleneck（含 `_elementwise_add` shortcut）→ `_channel_slice` chunk 拆分 → concat → cv2） | ✅ **GPU 驻留**（`backward_gpu_tensor`：cv2 逆序 → 拆 grad_cat → 各 bottleneck 逆序 + `_elementwise_add` 累加 → 链尾 sanitize；**梯度不出 GPU**，参数梯度仍由各子算子核内下载并累积） | 子算子链（`conv2d_shader.h` / `batch_norm_shader.h` / `elementwise_shader.h` / `channel_slice_shader.h` / `elementwise_add_shader.h` / `concat_shader.h`） |
| **`_channel_slice`**（内部原语，1.14.24） | ✅ `channel_slice_shader.h`（整缓冲覆盖，区间外写 0） | ✅（无独立 backward 核：反向的拆/回填全在 GPU 上经 `copy_into_gpu` **部分写**，`k_channel_slice_into_*`，区间外保留目标原值） | `channel_slice_shader.h` |
| **`_elementwise_add`**（内部原语，1.14.24） | ✅ `elementwise_add_shader.h`（`out = a + b`，非有限值置 0） | ✅ 反向复用同一加法核（静态助手 `add_gpu` 做梯度累加；`backward_multi` 把 grad_output 复制两份） | `elementwise_add_shader.h` |
| **融合算子 CBS**（推理态，964de7b） | `cbs_shader.h`（BN 权重预合成 + Conv+SiLU 单 pass） | CPU/子链反向 | `cbs_shader.h` |
| **SPPF**（YOLOv8 复合算子） | ✅ **GPU 驻留（P4 起转活；2026-09-22 链序/设备下发已修）** | ✅ **`backward_gpu_tensor` 已有**（`sppf_operator.cpp:473`，链序 silu→bn→conv）；**DX12 D5 门禁已开**（gather 核，2026-09-22） | 子算子链 | GL ✅ / DX12 ✅ |

### 接入方式

- `DAGTrainer::forward_once`：device=RHI 时逐层调 `forward_device`，失败回退 CPU
- `DAGTrainer::backward_once`：device=RHI 时尝试 GPU backward（激活/Dense/Conv2d/BN），失败回退 CPU；**新增「GPU 常驻反向路径」（2026-09-15）**——单输入 + `supports_gpu()` + `gpu::GpuOperator` 且梯度可取时走 `backward_gpu_tensor`（**设备一致性契约**：上游梯度优先复用 GPU 数据零传输、GPU 侧缺失则本层自行上传一次、两侧皆无则落既有路径，不静默 continue）；输出侧经**单出口** `store_gpu_authoritative` 写回，其中 **`TensorRouter` 单一权威**：`store_compute` 必须配 `erase_cpu`（让 CPU 侧失效，否则 CPU 残留旧值被 `get_as_cpu` 优先命中 ⇒ 少累加、静默丢梯度）；`use_gpu == false` 时该块整段不执行（纯 CPU 训练逐位不变）
- `InferenceEngine::forward`：线性链模式 GPU 前向路径
- `InferenceEngine::execute_dag_forward_`：DAG 模式 GPU 前向路径——**推理 DAG GPU 混合路径已接通（2026-09-01，设备一致性 + 最少传输）**：source/单输入 GPU 前向成功后 `store_compute` 保留 GPU 数据（原每层立即下载降 CPU，破坏 GPU→GPU 零传输链）；单输入非 source 走后层自管理路由（前层 GPU 则 `from_gpu` 零传输共享、前层仅 CPU 则 `from_cpu` 本层自上传、本层不支持 GPU 或 GPU 失败则 `get_as_cpu` 自动下载回退 CPU）；多输入逐输入 `get_as_cpu(deps)` 后层自下载（原来用只读 `get_multi`，上游为 GPU 时取空致混合链崩溃）
- **融合算子（CBS）接入（964de7b）**：`ConvBnSiLUOperator` 训练态 `forward_device→training_gpu_forward` 逐子算子（conv2d/bn/silu）委托各自 GPU 核；推理态 `forward_gpu_impl` 权重预合成 + 单一 `cbs_shader.h`；CPU 失败回退；`SiluOperator` 独立 GPU 核（silu 前/反向）。`compute_shader_dispatcher` 增 dispatch 计数观测，`test_gpu_cpu_benchmark` 打印 "GPU 真实 dispatch 次数"。**推理融合 CBS GPU 已生效**（dispatch 0→16）；训练端 GPU 全 DAG 已达成（批处理已真正启用，is_batching=true，dispatch_count=2100）——详见上文"融合算子 GPU 接入"。

### 静默回退可见化（2026-09-15）

**动机**：GPU 链路的安全策略是「任一步 failure → 该算子整体回退 CPU」，但回退点此前**零告警**（`_log` 级或完全没有日志），使「GPU 占用≈0、却看不出为什么」成为长期盲区——定位 C2f 未 GPU 化时耗在此类问题上最多。

**API**（`include/AI/neural_network/compute/gpu_path_telemetry.h`，命名空间 `AI::neural_network::diagnostics`；实现见同名 `.cpp`）：

| 接口 | 语义 |
|------|------|
| `note_gpu_fallback(op, category, detail = "")` | 记录一次「本可走 GPU、实际落到 CPU」的回退（`detail` 只随首次那条打印） |
| `gpu_fallback_count(op, category)` / `gpu_fallback_count_for_op(op)` / `gpu_fallback_total()` | 精确计数（供测试硬断言） |
| `gpu_fallback_snapshot()` | 台账快照（按 (op, category) 字典序，报告用） |
| `note_gpu_resident_backward(op, ok)` | 记录一次「GPU 常驻反向」尝试及其成败（反向新块的唯一入口） |
| `gpu_resident_backward_attempts(op = nullptr)` / `gpu_resident_backward_successes(op = nullptr)` | 尝试/成功次数（`nullptr` = 全算子合计） |
| `reset_gpu_telemetry()` | 清零全部计数与去重状态（测试取增量用；生产无需调用） |

**去重键与日志策略**：去重键 = **(算子, 回退类别)**。首条以 `_war`（默认可见）打印并附带 `detail` 原因，此后静默累计；计数**每越过 2 的幂（2/4/8…）再提示一条** ⇒ 对数级日志（实测 50 轮 × 单样本仅 6 行/组合），既治住洪泛又保留「大量回退」的可见性。纯观测：调用点均在分支内部且不使用返回值，**不影响任何控制流/返回语义**；内部单锁，无竞争时开销可忽略。

**埋点 5 类**：① `conv2d` ② `batch_norm` ③ `silu` 的 `forward_device` 失败回落；④ **`C2fOperator` 内部的 `if (!want_gpu)` 回退**——C2f 是在算子内部返回 success 的 CPU 结果，DAG 层（只看返回的 `ComputeOutput` 是 GPU 还是 CPU）**观察不到**，只在 DAG 层埋点等于「形式上完成、实质盲区仍在」；⑤ 框架层：`dag_trainer.cpp` 四处（新块 `backward_gpu_tensor` 失败回落、`run_gpu_backward` 失败回落、梯度两侧皆无、`sync_cpu_backward_cache_from_gpu` 失败）+ `inference_engine.cpp` 两处（`forward_device` 失败、成功但读回失败）。

**计数可被测试断言**（`test_gpu_c2f` 的 fan-out DAG 用例 `dag_fanout_cpu_vs_gpu_gate`）：断言 Ⓐ `gpu_resident_backward_attempts("conv2d") == 64`（**精确值**，非 `> 0`——即 4 epoch × 8 样本 × 2 个 GPU 路径算子，要求**每一次**都进新块）+ `successes == attempts` + `conv2d` 回退数 `== 0` + CPU 端 `attempts == 0`；断言 Ⓑ loss 轨迹逐轮 `max_diff < 1e-4`（实测 `2.98e-08`）且轨迹确实在动（防「冻结权重下的真空绿」）。**区分力经两次反例实验实证**：① 让新块不可达 ⇒ **计数门变红**（尝试 0 vs 期望 64），而同一次运行的 loss 对拍**仍全绿且逐位不变** ⇒ 实证「数值对拍对静默回退是盲的」；② 撤销 `erase_cpu`（回到 X1 缺陷形态）⇒ `22/22` 全绿、loss 逐位不变 ⇒ 实证「loss 对拍对**上游**反向累加错误也是盲的」。

⚠️ **2026-09-16 状态注记 + 勘误（跨文件一致性；原句保留，勿直接沿用其数值与结论②）**：

- **数值（Ⓑ `max_diff`）**：上文 `2.98e-08` 是**改动前（`4916ebd4` 时点，即 C2f GPU 化 + 静默回退可见化落地时）**的实测值；**P0（`3d451ede`，`Optimizer::add_parameters` 改为累加注册）后于 2026-09-16 重测为 `1.49e-08`** —— 全部算子参数开始参与更新 ⇒ loss 轨迹本身随之改变（`2.98e-08` 与 `1.49e-08` 均为「两条轨迹都还在动」的等价性残差，不是精度退化）。
- **结论②的勘误**：「loss 对拍对**上游**反向累加错误也是盲的」当初成立**有前提** —— 当时 `add_parameters` 每次都清空注册表 ⇒ 只剩拓扑序末位算子的参数被更新 ⇒ 上游参数梯度错误根本不会改变 loss。**该前提已随 P0 消失**（注册表现含全部算子）⇒ 本门禁的 loss 对拍**现在能观测上游反向累加错误**，**勿再据结论②推导本用例的覆盖边界**。② 的实测记录本身（撤销 `erase_cpu` 时 `22/22` 全绿、loss 逐位不变）仍然属实，只是处于 **P0 前语境**，重跑不会复现同一结论。
- **结论①不受影响**：「数值对拍对**静默回退**是盲的」（计数门不可替代）与 P0 无关，仍为现行结论。
- 同口径的现行表述以 [README.md](README.md) 的 1.14.24「缺陷台账」与 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md`（`:2770`、`:2773-2778`、「P0 实施实况」§3/§5）为准。

**实测日志样例**（GL benchmark「30 轮训练对比（真实单图）」；ANSI 着色序列略，SPPF 每轮回落，仅首次与 2 的幂提示）：

```
[44252] |WAR|<NN_GPU> [回退可见化] 算子=sppf 类别=backward_once: backward_gpu_tensor 失败 → 既有路径 累计=1（同一组合仅首次与 2 的幂次提示）原因=算子无 GPU 张量反向实现
[44252] |WAR|<NN_GPU> [回退可见化] 算子=sppf 类别=backward_once: run_gpu_backward 失败 → 精确 CPU backward 累计=1（同一组合仅首次与 2 的幂次提示）原因=GPU backward 路径不可用
[44252] |WAR|<NN_GPU> [回退可见化] 算子=sppf 类别=backward_once: backward_gpu_tensor 失败 → 既有路径 累计=2
[44252] |WAR|<NN_GPU> [回退可见化] 算子=sppf 类别=backward_once: run_gpu_backward 失败 → 精确 CPU backward 累计=2
…（续 累计=4、8、16 …）
```

即：**SPPF 在 30 轮训练中每轮静默回落 CPU**，此前零告警——这正是本节要消除的盲区。

> **〔2026-09-22 更正〕** 上例「算子无 GPU 张量反向实现」为过时文案——`SPPFOperator` **已有** `backward_gpu_tensor`（`sppf_operator.cpp:473`）。链序修复前真实首因是 **cv1/cv2 子链倒走导致 BN「梯度形状与算子输出形状不匹配」**；链序修复后 **GL** 上该路径应可走通。
>
> **〔2026-09-22 · D5 已修 / 门禁开闸〕** 上一段「**DX12 因 D5 后端门禁预期仍打…拒绝走 GPU**」**已被同日修复推翻**：反向核已改为 **gather 式（每输入一线程、无原子）**，见 `pooling_shader.h` 四个 `k_*_backward_*` 的「D5 修复 / 方向 A」注释；`pooling_gpu_backward_trusted_on_active_backend()` 改**恒真**。D5 根因（CAS 重试环 `out original` 误判 ⇒ 精确 2×）随原子路径移除；DX12 SPPF 同型重叠几何 MaxPool `(5,1,2)` 实测 **max_diff=0**，`test_gpu_cpu_benchmark_dx12` 全程**无**「拒绝走 GPU」回退。历史取证结论（已排除 double-dispatch / raw 视图 / 零初始化）存史于 shader 头注释，**勿再当作现役缺陷**。

### 对拍验证

14 项 GPU 对拍全通过（max_diff < 5e-7）；CPU 回归 batch_train PASSED。**推理 DAG 混合路径对拍（2026-09-01）**：`test_gpu_cpu_benchmark` 放开推理端 guard，GPU 30 轮推理跑通不再 `GL_INVALID_OPERATION`/崩溃；`inference_30_rounds_cpu_vs_opengl` GPU/CPU 输出 `max_diff = 0.000000` 完全一致（断言 `< 5e-2`），时间比 1.01x（仅修正正确性，GPU 化性能推进待办；训练端 `train_30_epochs_cpu_vs_opengl` 已达成，批处理已真正启用）。
