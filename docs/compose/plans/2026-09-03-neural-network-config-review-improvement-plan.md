# AI 神经网络模块（非网络分支）配置审查改进方案

> 基于 2026-09-03 全面配置审查，覆盖：配置层面、位图调度、GPU 调度、算子约束、布局系统、注意力头锚定

---

## 一、布局系统完善（image/sequence 双布局）

### 1.1 现状问题

| 层次 | 状态 | 问题 |
|------|------|------|
| 构建期校验 | 已实现 `a == b` 严格匹配 | input 节点硬编码 image，sequence 模型无法接入 |
| 运行期校验 | **未实现** | 设计文档提到"首次前向校验"但未落地 |
| 布局边界转换 | **未实现** | image↔sequence 算子混用时无自动转换机制 |
| Tensor 类型 | 不携带 LayoutKind | CPU 链路布局信息断裂 |
| GPU 路径 | 59 处硬编码 image | sequence 算子无法走 GPU |

### 1.2 设计原则：显式声明，框架转换

**核心思想**：混用不同布局的算子时，不需要用户手插"转换算子"，而是：

1. **算子声明接受的输入布局**（可多选）：`virtual std::vector<LayoutKind> accepted_input_layouts() const`
2. **算子声明输出布局**：`virtual LayoutKind output_layout() const`（现有 `layout()` 即输出布局）
3. **DAG 构建期**：检测相邻节点布局不匹配时，若前层输出 layout ∈ 后层 accepted_input_layouts，则在 DAG 边界处**自动插入布局转换适配器**（框架内部算子，用户配置不可见）
4. **适配器语义**：
   - `image→sequence`: `[B,C,H,W]` flatten spatial → `[B, H*W, C]`（patch embedding）
   - `sequence→image`: `[B, T, C]` reshape → `[B, C, H, W]`（需已知 spatial 尺寸，从 config 或 Tensor shape 推断）

**与"转换算子"的区别**：用户配置中不出现转换节点，DAG 连接保持干净。转换是框架对布局边界的自动适配，语义显式（算子声明自己接受什么）但对用户透明。

### 1.3 改进措施

**P0-1: input 节点布局动态化**
- 文件: `dag_builder.cpp:354`
- 改动: `node_layouts["input"] = LayoutKind::image` → 从 `NetworkConfig` 新增 `input_layout` 字段读取，默认 image
- 影响: 允许 sequence 模型以 `[B, T, C]` 输入

**P0-2: Tensor 携带 LayoutKind**
- 文件: `core/tensor.h`
- 改动: Tensor 新增 `LayoutKind layout_ = LayoutKind::image` 字段 + `layout()`/`set_layout()` 访问器
- 影响: CPU 链路不再丢失布局信息，所有算子 forward 可感知布局

**P1-1: 算子声明接受的输入布局**
- 文件: `core/operator.h`
- 改动: OperatorBase 新增虚方法:
  ```cpp
  // 算子接受的输入布局列表（默认仅自身 layout，即只接受同布局）
  virtual std::vector<LayoutKind> accepted_input_layouts() const {
      return { layout() };
  }
  ```
- CNN 算子: 返回 `{LayoutKind::image}`（不变）
- Attention 算子: 返回 `{LayoutKind::sequence}`
- 未来可选: 某些算子返回 `{LayoutKind::image, LayoutKind::sequence}` 表示两种都接受

**P1-2: DAG 构建期自动布局适配器插入**
- 文件: `runtime/dag_builder.cpp` Step 2.5 之后新增 Step 2.6
- 逻辑:
  ```
  for each connection (from → to):
      from_layout = node_layouts[from]
      to_accepted = to_operator->accepted_input_layouts()
      if from_layout ∉ to_accepted:
          // 布局不兼容，且不在 accepted 范围 → 报错
          return failure("布局不兼容...")
      if from_layout ≠ to_layout (output_layout):
          // 布局可接受但不一致 → 自动插入 LayoutAdaptor
          insert_adaptor(from, to, from_layout → to_layout)
  ```
- `LayoutAdaptor`: 内部持有 reshape/flatten 逻辑，继承 OperatorBase，注册到 registry 但标记为 internal（不暴露给用户配置）
- 注册: `OperatorRegistry::register_operator("_layout_adaptor_image_to_seq", ..., LayoutKind::sequence)`
- 注册: `OperatorRegistry::register_operator("_layout_adaptor_seq_to_image", ..., LayoutKind::image)`

**P1-3: 运行期布局断言**
- 文件: 各算子 `forward()` 入口
- 改动: 在 `OperatorBase::forward()` 基类添加 `assert(input.layout() == layout())` 或返回 failure
- 影响: 构建期漏网的布局不匹配在运行期被拦截

**P2-1: GpuTensor 布局分支**
- 文件: `gpu/gpu_tensor.h`, 各 `*_shader.h`
- 改动: GPU shader 按 `layout_` 选择 dispatch 维度（image=3D grid, sequence=2D grid）
- 影响: GPU 路径支持 sequence 布局

---

## 二、注意力头算子（sequence 布局锚点）

### 2.1 设计目标

作为 `LayoutKind::sequence` 的首个实际算子，锚定序列布局的计算模式，为后续 Transformer/LLM 算子铺路。

### 2.2 算子定义

```cpp
// operators/attention_operator.h
class AttentionOperator : public OperatorBase {
public:
    // setup: 从 config 读取 embed_dim, num_heads, dropout
    mylib::result<void> setup(const OperatorConfig& config);

    // forward: QKV 投影 + scaled dot-product attention + output 投影
    // 输入: [B, T, C] (sequence layout)
    // 输出: [B, T, C] (sequence layout)
    mylib::result<Tensor> forward(const Tensor& input) override;

    // backward: 完整反向传播（QKV 梯度 + attention 权重梯度）
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    LayoutKind layout() const override { return LayoutKind::sequence; }

    std::string type() const override { return "attention"; }

private:
    int embed_dim_;      // 嵌入维度
    int num_heads_;      // 注意力头数
    float dropout_;      // dropout 率（训练态）
    // QKV 权重: [3*embed_dim, embed_dim]
    // output 权重: [embed_dim, embed_dim]
};
```

### 2.3 配置格式

```json
{
    "type": "attention",
    "name": "self_attn_1",
    "params": {
        "embed_dim": 256,
        "num_heads": 8,
        "dropout": 0.1
    }
}
```

### 2.4 注册

```cpp
// builtin_registry.cpp 新增
OperatorRegistry::register_operator("attention",
    []() { return std::make_unique<AttentionOperator>(); },
    LayoutKind::sequence);  // 序列布局
```

### 2.5 使用示例（CNN→Attention 混合模型）

```json
{
    "name": "hybrid_cnn_transformer",
    "operators": [
        {"type": "conv2d", "name": "patch_embed", "params": {"in_channels": 3, "out_channels": 64, "kernel_size": 7, "stride": 7, "padding": 3}},
        {"type": "batch_norm", "name": "bn_embed", "params": {"num_features": 64}},
        {"type": "attention", "name": "attn_1", "params": {"embed_dim": 64, "num_heads": 8}},
        {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [64], "num_classes": 80, "reg_max": 16}}
    ],
    "connections": [
        {"from": "input", "to": "patch_embed"},
        {"from": "patch_embed", "to": "bn_embed"},
        {"from": "bn_embed", "to": "attn_1"},
        {"from": "attn_1", "to": "detect"}
    ]
}
```

> **注意**：bn_embed (image) → attn_1 (sequence) 的布局边界由 DAG 构建器自动插入 `LayoutAdaptor`，用户配置无需手写转换节点。attn_1 (sequence) → detect (image) 同理自动适配。

---

## 三、位图调度统一（旧 bitmap_manager vs 新 RuntimeScheduler）

### 3.1 现状问题

| 系统 | 位图负载感知 | ExecutionMode | 环检测 | 状态 |
|------|------------|---------------|--------|------|
| 旧 bitmap_manager + dag_scheduler | 有（动态切片+滑动窗口） | 无 | Kahn 算法 | YOLOv8 实际使用 |
| 新 RuntimeScheduler | **无** | 有（CPU_DAG/GPU_SERIAL/AUTO） | 仅 serial 路径 | DAGBuilder 默认 |

**核心问题**: 新系统完全丧失位图动态切片能力；旧系统滑动窗口非线程安全。

### 3.2 改进措施

**P0-3: RuntimeScheduler 接入位图感知**
- 文件: `runtime/runtime_scheduler.h/cpp`
- 方案: RuntimeScheduler 持有 `bitmap_manager*`（可选），DAGNode 的 `num_subtasks` 由 `decide_subtask_count()` 动态计算
- 改动:
  ```cpp
  class RuntimeScheduler {
      bitmap_manager* bitmap_ = nullptr;  // 可选，null 则无位图感知
      void set_bitmap(bitmap_manager* bm) { bitmap_ = bm; }
  };
  ```
- DAGNode 提交时: `if (bitmap_) num_subtasks = bitmap_->decide_subtask_count(...);`

**P0-4: bitmap_manager 线程安全修复**
- 文件: `core/bitmap_manager.h/cpp`
- 改动: 滑动窗口操作（`history_sum_`, `history_index_`, `pending_history_`）改用 `std::atomic` 或加 `std::mutex`
- 最小方案: `pending_intra_avg()` 加 `std::lock_guard<std::mutex>`

**P1-3: RuntimeScheduler 异步路径环检测**
- 文件: `runtime_scheduler.cpp` 的 `execute()` 方法
- 改动: `compile_graph()` 中增加环检测（Kahn 算法或 DFS），失败时设置 `last_error_` 并返回

**P2-2: DAGNode 新增 `set_subtasks_by_bitmap()` 便捷方法**
- 当 bitmap 可用时，`num_subtasks` 由位图动态决策而非静态配置
- 算子（如 C2f/SPPF）可声明 `max_subtasks=1` 约束（共享成员变量不支持并发写）

---

## 四、GPU 调度完善

### 4.1 现状问题

| 问题 | 严重度 | 改进 |
|------|--------|------|
| `forward_impl_`（val/test）无 GPU 路径 | 高 | P1-4 |
| 多输入算子（Concat/DetectHead）始终 CPU | 高 | P2-3 |
| GPU backward 结果总是下载 CPU | 中 | P2-4 |
| `backward_multi` 无 GPU 路径 | 中 | P2-4 |
| `sync_cpu_backward_cache_from_gpu` 返回值未检查 | 中 | P0-5 |
| BatchNorm sync 是空实现 | 中 | P0-6 |

### 4.2 改进措施

**P0-5: sync_cpu_backward_cache_from_gpu 返回值检查**
- 文件: `dag_trainer.cpp:467`
- 改动:
  ```cpp
  // 原: gop->sync_cpu_backward_cache_from_gpu();
  // 改:
  if (!gop->sync_cpu_backward_cache_from_gpu()) {
      // 回退路径：从 GPU 输入缓存下载填充 CPU 反向缓存
      // 若仍失败，记录 warning 并跳过该算子的 GPU backward
  }
  ```

**P0-6: BatchNorm sync_cpu_backward_cache_from_gpu 实现**
- 文件: `operators/batch_norm_operator.h`
- 改动: 空实现改为真实下载：
  ```cpp
  bool sync_cpu_backward_cache_from_gpu() override {
      if (!has_gpu_input_cache_()) return false;
      // 从 gpu_input_cache_ 下载填充 cached_mean_, cached_var_, cached_input_
      return download_bn_backward_cache_();
  }
  ```

**P1-4: `forward_impl_` 接入 GPU 路径**
- 文件: `dag_trainer.cpp` 的 `forward_impl_()` 和 `run_inference_vis_()`
- 改动: 复用 `forward_once` 的 GPU 路由逻辑（source store_compute + 单输入后层自管理 + 多输入 get_as_cpu）
- 影响: val/test 评估可利用 GPU 加速

**P2-3: 多输入算子 GPU 路由**
- 文件: `dag_trainer.cpp:317-333`
- 方案: Concat/DetectHead 的 `forward_multi` 支持 `ComputeInput` 参数版本，内部逐输入 `from_gpu` 零传输拼接
- 前置: ConcatOperator 需实现 `forward_multi_device(const vector<ComputeInput>&)`

**P2-4: GPU backward 结果保持 GPU 链**
- 方案: `GpuOperator::run_gpu_backward()` 返回 `ComputeOutput`（含 GpuTensor）而非裸 Tensor
- 影响: 反向传播可保持 GPU→GPU 零传输链

---

## 五、算子配置约束修复

### 5.1 高危修复

**P0-7: Conv2d stride=0 检查**
- 文件: `operators/conv2d_operator.cpp` setup()
- 改动: 在现有 `in==0||out==0||kernel==0` 检查后增加:
  ```cpp
  if (stride_ == 0) {
      return mylib::result<void>::failure(error_code::invalid_argument,
          "Conv2dOperator::setup: stride 不能为 0");
  }
  ```

### 5.2 中危修复

**P1-5: Conv2d 输出尺寸不兼容警告**
- 文件: `operators/conv2d_operator.cpp` forward()
- 改动: 输出尺寸计算后检查 `(H + 2*p - k) % s != 0` 时打印 warning（不阻断，但提示静默截断）

**P1-6: 构建期通道匹配校验**
- 文件: `runtime/dag_builder.cpp`
- 方案: `build()` 中 Step 2.5 布局校验之后，新增 Step 2.6: 遍历 connections，尝试从 OperatorConfig 推断 channels（如果 params 中有 out_channels/in_channels），校验相邻算子 channels 匹配
- 注意: 这是尽力而为的校验，因为部分算子（如 C2f 内部构造）的 channels 由内部推导

**P1-7: C2f backward NaN/inf 处理改为日志+断点**
- 文件: `operators/c2f_operator.cpp` sanitize_grad()
- 改动: NaN/inf → 0 后打印 warning（`print(MES::_wrn, ...)`），而非静默吞掉

**P1-8: DetectHead forward 单输入 fallback**
- 文件: `operators/detect_head_operator.cpp`
- 改动: `forward(const Tensor&)` 不再直接返回 failure，而是将单输入视为 `forward_multi({input})`（如果 in_channels_list 只有一个尺度）

### 5.3 低危修复

**P2-5: BatchNorm momentum 可配置**
- 文件: `operators/batch_norm_operator.cpp` setup()
- 改动: 从 params 读取 `"momentum"` key，存在则覆盖默认 0.1

**P2-6: LeakyReLU 负斜率可配置**
- 文件: `operators/activation_operator.cpp` setup()
- 改动: 从 params 读取 `"negative_slope"` key，默认 0.01

**P2-7: Sigmoid/Tanh 数值稳定**
- 文件: `operators/activation_operator.cpp`
- 改动: Sigmoid 改为 `x >= 0 ? 1/(1+exp(-x)) : exp(x)/(1+exp(x))` 避免 exp 溢出

---

## 六、配置层面修复

### 6.1 高优先级

**P0-8: NetworkConfig::training 废弃或接入**
- 方案 A（推荐）: 从 `NetworkConfig` 中移除 `training` 字段，训练参数完全由 `TrainConfig` 控制
- 方案 B: 将 `NetworkConfig::training` 作为 `TrainConfig` 的 JSON 序列化源，DAGTrainer 从中读取默认值
- 影响: 消除幽灵字段，用户不再困惑

**P0-9: DatasetConfig::type 默认值修复**
- 文件: `core/config.h:24`
- 改动: `std::string type = "ndjson"` → `std::string type = ""`
- 影响: `dag_trainer.cpp:911` 的 `.empty()` 检查生效，未配置数据集时报明确错误

**P0-10: download_images 默认值统一**
- 文件: `core/config.h:30`
- 改动: `bool download_images = false` → `bool download_images = true`（与旧模块 full_training_config 一致）
- 影响: 迁移用户不会因默认值差异导致图像下载行为改变

### 6.2 中优先级

**P1-9: NMSConfig 统一**
- 方案: 新增 `common/nms_config.h`，`training::NMSConfig` 和 `inference::NMSConfig` 统一引用
- 影响: 消除重复定义，保证默认值一致

**P1-10: loss.params 类型解析扩展**
- 文件: `config_parser.cpp:100-108`
- 改动: 增加 `bool`、`int`、数组类型的解析（与 OperatorConfig.params 对齐）

**P1-11: num_classes="auto" 简化**
- 方案: 统一为 `string("auto")` 一种表达方式，移除 `int(-1)` 和 `double(-1.0)` 的兼容检查
- 或者: 统一为 `int(-1)` 一种表达方式，移除 string 和 double 的检查
- 影响: 减少类型多态复杂度

### 6.3 低优先级

**P2-8: operator_fusion 注释明确化**
- 文件: `core/config.h:50`
- 改动: 注释改为"关闭则保留原始独立 conv/bn/silu 算子，训练态和推理态均受影响"

**P2-9: input_index 合法性校验**
- 文件: `config_parser.cpp` 或 `dag_builder.cpp`
- 改动: `input_index` 若非 -1，校验 `0 <= input_index < 目标算子的输入数`

---

## 七、实施优先级总览

| 阶段 | 编号 | 改动 | 工作量 |
|------|------|------|--------|
| **P0（立即修复）** | P0-1 | input 节点布局动态化 | 小 |
| | P0-2 | Tensor 携带 LayoutKind | 中 |
| | P0-3 | RuntimeScheduler 接入位图感知 | 中 |
| | P0-4 | bitmap_manager 线程安全修复 | 小 |
| | P0-5 | sync 返回值检查 | 小 |
| | P0-6 | BatchNorm sync 实现 | 中 |
| | P0-7 | Conv2d stride=0 检查 | 小 |
| | P0-8 | NetworkConfig::training 废弃 | 小 |
| | P0-9 | DatasetConfig::type 默认值 | 小 |
| | P0-10 | download_images 统一 | 小 |
| **P1（短期完善）** | P1-1 | 算子声明 accepted_input_layouts | 小 |
| | P1-2 | DAG 构建期自动布局适配器插入 | 中 |
| | P1-3 | 运行期布局断言 | 中 |
| | P1-3 | 异步路径环检测 | 小 |
| | P1-4 | forward_impl_ GPU 路径 | 中 |
| | P1-5 | Conv2d 输出尺寸警告 | 小 |
| | P1-6 | 构建期通道校验 | 中 |
| | P1-7 | C2f NaN/inf 日志 | 小 |
| | P1-8 | DetectHead 单输入 fallback | 小 |
| | P1-9 | NMSConfig 统一 | 小 |
| | P1-10 | loss.params 类型扩展 | 小 |
| | P1-11 | num_classes 简化 | 小 |
| **P2（中期规划）** | P2-1 | GpuTensor 布局分支 | 大 |
| | P2-2 | DAGNode 位图便捷方法 | 小 |
| | P2-3 | 多输入算子 GPU 路由 | 大 |
| | P2-4 | GPU backward 保持 GPU 链 | 大 |
| | P2-5 | BN momentum 可配置 | 小 |
| | P2-6 | LeakyReLU 斜率可配置 | 小 |
| | P2-7 | Sigmoid/Tanh 数值稳定 | 小 |
| | P2-8 | operator_fusion 注释 | 小 |
| | P2-9 | input_index 校验 | 小 |
| **P3（新增算子）** | P3-1 | AttentionOperator | 大 |
| | P3-2 | LayoutAdaptor 内部算子（image↔sequence） | 中 |

---

## 八、注意力头算子详细设计

### 8.1 文件结构

```
include/AI/neural_network/operators/attention_operator.h
src/AI/neural_network/operators/attention_operator.cpp
```

### 8.2 核心接口

```cpp
class AttentionOperator : public OperatorBase {
public:
    mylib::result<void> setup(const OperatorConfig& config) override;
    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    const std::vector<Parameter*>& parameters() override;
    mylib::result<void> init_params(std::mt19937& rng) override;
    std::string type() const override { return "attention"; }
    LayoutKind layout() const override { return LayoutKind::sequence; }

private:
    int embed_dim_;
    int num_heads_;
    float dropout_;
    int head_dim_;  // = embed_dim / num_heads

    // 可训练参数
    Parameter* qkv_weight_;   // [3*embed_dim, embed_dim]
    Parameter* qkv_bias_;     // [3*embed_dim]
    Parameter* out_weight_;   // [embed_dim, embed_dim]
    Parameter* out_bias_;     // [embed_dim]

    // 前向缓存（供 backward 使用）
    Tensor cached_input_;
    Tensor cached_qkv_;
    Tensor cached_attn_weights_;
};
```

### 8.3 Forward 算法

```
输入: x [B, T, C]

1. QKV 投影:
   qkv = x @ W_qkv + b_qkv          // [B, T, 3*embed_dim]
   q, k, v = split(qkv, 3)           // 各 [B, T, embed_dim]

2. Multi-Head reshape:
   q = reshape(q, [B, num_heads, T, head_dim])
   k = reshape(k, [B, num_heads, T, head_dim])
   v = reshape(v, [B, num_heads, T, head_dim])

3. Scaled Dot-Product Attention:
   attn = (q @ k^T) / sqrt(head_dim) // [B, num_heads, T, T]
   attn = softmax(attn, dim=-1)
   attn = dropout(attn)               // 训练态
   out = attn @ v                     // [B, num_heads, T, head_dim]

4. Output 投影:
   out = reshape(out, [B, T, embed_dim])
   out = out @ W_out + b_out          // [B, T, C]

输出: out [B, T, C]
```

### 8.4 注册与测试

- 注册到 `builtin_registry.cpp`，布局声明 `LayoutKind::sequence`
- 测试: `tests/ai/neural_network/test_attention_operator.cpp`
  - 前向形状校验: `[B,T,C]` → `[B,T,C]`
  - 反向梯度形状一致性
  - 与 PyTorch `nn.MultiheadAttention` 数值对拍（atol=1e-5）
  - 布局校验: image 算子不能直接连 attention（构建期报错）
  - 混合模型: CNN→image_to_sequence→attention→sequence_to_image→detect_head 端到端
