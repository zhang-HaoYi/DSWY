# DAG Workspace 降级设计文档

> **For agentic workers:** 本文档定义了 workspace 降级的完整设计规范。

## [S1] 问题描述

### 当前架构问题

1. **三套索引体系共存**：
   - `saved_layer_outputs_` 使用 layer_outputs 索引（`[li+1]`=层li输出）
   - `fwd_input/output_gpu_cache_` 使用层索引（`[li]`=层li）
   - 代码中到处 `-1` 偏移转换

2. **workspace 角色混乱**：
   - Forward DAG：workspace 存储 prepare/subtask 中间状态（input/output/col_buffer）
   - Backward DAG：`ws.saved_input/saved_output` 指针指向 `saved_layer_outputs_`
   - CONV backward 绕过 workspace 指针，直接拷贝 `saved_layer_outputs_[li/li+1]`
   - 造成双重内存占用（~1.7GB）

3. **稀疏数组**：GPU成功时 push 空数组占位，CPU回退时才写入实际数据。30+ 处需要 `!saved_layer_outputs_[li].empty()` 检查

### 核心设计原则（保留）

- **设备一致性**：CPU层传CPU数据，GPU层传GPU数据
- **自下载/上传原则**：后层自行管理前层设备不同时的数据转换
- **最少传输**：CPU→CPU 0次，GPU→GPU 0次，混合路径1次

## [S2] 设计目标

1. **workspace 退化为纯粹工作区**：每层独立 slot，承接 DAG 并发下的层内数据修改
2. **saved_layer_outputs_ 成为唯一 CPU 数据传递通道**：预分配 + 按索引赋值
3. **workspace 在 forward/backward 完成后立即释放**：不再跨阶段持有数据
4. **保持设备一致性原则**：CPU算子可直接插入GPU回退路径

## [S3] 数据流设计

### Forward DAG

```
saved_layer_outputs_.resize(layers_.size()+1)
saved_layer_outputs_[0] = batch_input

并发执行:
  Layer li (prepare):
    从 layer_outputs 收集输入 → ws[li].input
    分配输出缓冲 → ws[li].output
  
  Layer li (subtask):
    forward 计算 → ws[li].output
  
  Layer li (完成):
    saved_layer_outputs_[li+1] = ws[li].output  // CPU数据
    fwd_output_gpu_cache_[li] = gpu_result        // GPU数据（GPU成功时）

workspace_.clear()  // forward完成后立即释放
```

### Backward DAG

```
并发执行:
  Layer li (prepare):
    从 saved_layer_outputs_[li] 读取 forward 输入 → ws[li].fwd_input
    从 saved_layer_outputs_[li+1] 读取 forward 输出 → ws[li].fwd_output
  
  Layer li (subtask):
    backward 计算 → ws[li].grad_output
  
  Layer li (完成):
    route_gradient_to_prereqs(grad_output)

workspace_.clear()  // backward完成后立即释放
```

### GPU 回退路径（保持不变）

```
Layer li (GPU层) forward:
  1. 读取 fwd_output_gpu_cache_[li-1]
     ├─ 有值 → 直接用
     └─ 无值 → 下载 saved_layer_outputs_[li] + upload
  2. dispatch shader
  3. 成功: fwd_output_gpu_cache_[li] = result
           saved_layer_outputs_[li+1] 保持空（不下载）
  4. 失败: CPU fallback
           saved_layer_outputs_[li+1] = cpu_output
```

## [S4] 结构体改动

### layer_workspace 改动

```cpp
// 改前
struct layer_workspace {
    aligned_vector<float> input;
    aligned_vector<float> full_input;
    aligned_vector<float> output;
    aligned_vector<float> full_output;
    aligned_vector<float> col_buffer;
    const aligned_vector<float>* saved_input = nullptr;   // 删除
    const aligned_vector<float>* saved_output = nullptr;  // 删除
};

// 改后
struct layer_workspace {
    aligned_vector<float> input;       // forward 输入 / backward fwd_input
    aligned_vector<float> output;      // forward 输出 / backward fwd_output
    aligned_vector<float> col_buffer;  // im2col 缓冲区（CONV forward）
    aligned_vector<float> grad_output; // backward 输出梯度
};
```

### saved_layer_outputs_ 改动

```cpp
// Forward 开始时预分配
saved_layer_outputs_.clear();
saved_layer_outputs_.resize(layers_.size() + 1);
saved_layer_outputs_[0] = batch_input;

// Forward 过程中按索引赋值（不再 push_back）
saved_layer_outputs_[li + 1] = ws.output;  // CPU层/回退层
// GPU成功层：saved_layer_outputs_[li+1] 保持空（默认构造的空 aligned_vector）
```

## [S5] 接口不变性

| 接口 | 改动 |
|------|------|
| `forward_batch()` | 内部实现变化，签名不变 |
| `forward_gpu_sequential()` | 内部实现变化，签名不变 |
| `backward_dag()` | 内部实现变化，签名不变 |
| `backward_sequential()` | 内部实现变化，签名不变 |
| `layer_workspace` | 结构体字段变化（删除 saved_input/saved_output） |
| `saved_layer_outputs_` | 索引赋值逻辑变化 |

## [S6] 内存管理

### workspace 生命周期

```cpp
// Forward
forward_token_ = std::make_unique<MemoryToken>("forward_workspace", total_budget);
// ... DAG 执行 ...
workspace_.clear();
workspace_.rehash(0);
forward_token_.reset();

// Backward
backward_token_ = std::make_unique<MemoryToken>("backward_workspace", total_budget);
// ... DAG 执行 ...
workspace_.clear();
backward_token_.reset();
```

### 内存池集成（可选优化）

每层 workspace slot 可使用 runtime 内存池管理：
- 级联令牌：forward_token_ 管理 forward 阶段总预算
- 高水位扩充：当某层需要更多内存时，自动扩充

## [S7] 测试策略

1. **单元测试**：workspace slot 分配/释放
2. **集成测试**：forward DAG + backward DAG 完整流程
3. **回归测试**：test_yolov8 编译 + 运行
4. **性能测试**：对比改前/改后内存占用和训练时间

## [S8] 风险评估

| 风险 | 影响 | 缓解措施 |
|------|------|----------|
| saved_layer_outputs_ 预分配后 GPU 成功层保持空 | backward 时需要从 GPU cache 下载 | 保持现有逻辑不变 |
| workspace 释放时机过早 | backward 需要 forward 数据 | forward 完成后保存到 saved_layer_outputs_，workspace 可安全释放 |
| DAG 并发写 saved_layer_outputs_[li+1] | 数据竞争 | 每层只写自己的 slot，无竞争 |
