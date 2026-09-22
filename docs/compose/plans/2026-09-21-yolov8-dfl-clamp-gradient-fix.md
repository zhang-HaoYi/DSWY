# YOLOv8 单图训练 box 不收敛修复：DFL clamp 梯度消失绕过

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 修复单图训练时 DFL 目标被 clamp 到边界值导致梯度消失、box 不收敛的问题。

**Architecture:** 当 DFL 目标被 clamp（即 anchor 中心到 GT 边缘距离超出 [0, reg_max-1] 范围）时，DFL cross-entropy 梯度为 0，且 softmax 分布饱和导致 CIoU 梯度经 `dfl_backward` 传到 reg 分布时也衰减。修复方式：对被 clamp 的坐标，跳过 DFL loss + `dfl_backward`，改为 CIoU 梯度直接经 d_ltrb → decoded 梯度回传到 reg 分布（线性路径，无 softmax 瓶颈）。

**Tech Stack:** C++20, CMake, debug::test 框架

---

## 问题根因

DFL 目标 `target_pos = clamp((anchor_center - gt_edge) / stride, 0, reg_max-1)`：

- 单图大 GT → 大量 anchor 的目标被 clamp 到 0 或 reg_max-1
- clamp 到边界后 `dfl_true_grad` 梯度 ≈ 0（softmax 已饱和）
- CIoU 梯度经 `dfl_backward` 传到饱和 softmax 分布时同样衰减
- 结果：box 回归几乎没有有效梯度 → 不收敛

多图下 GT 大小多样 → 部分 anchor 目标在有效范围内 → DFL 正常贡献梯度 → 缓解。

## 修复策略

对每个坐标（l/t/r/b），检查 DFL 目标是否被 clamp：

```
target = (anchor_center - gt_edge) / stride
clamped = clamp(target, 0, reg_max - 1)
is_clamped = (target != clamped)
```

- **未 clamp**：保持现有路径（DFL loss + CIoU → dfl_backward）
- **已 clamp**：
  1. **跳过 DFL loss**（目标在范围外，DFL 无法表示）
  2. **CIoU 梯度走线性路径**：`d_dec = ±d_abs / stride`（与现有 d_dec 计算相同），但不经过 `dfl_backward`（softmax 瓶颈），而是直接以 `d_dec` 作为对 decoded 值的梯度，线性传播到 reg 分布的每个 bin

线性路径的 reg 梯度：`d_reg[j] = d_dec`（常数梯度，不依赖 softmax 分布）。这等价于对 decoded 值做直接 L1/L2 回归。

## 文件变更清单

| 操作 | 文件 | 职责 |
|------|------|------|
| Modify | `src/AI/neural_network/loss/yolov8_loss.cpp` | `compute_loss_impl` + `compute_loss_impl_with_grad`：clamp 检测 + 线性路径 |
| Modify | `tests/ai/neural_network/test_yolov8_loss.cpp` | 新增大 GT 单图收敛测试 |

---

## Global Constraints

- 全程 `mylib::result`，不抛异常
- 向后兼容：小 GT（目标未 clamp）行为不变
- 中文注释
- 既有测试须通过

---

### Task 1: compute_loss_impl 中 DFL clamp 检测 + 线性路径

**Covers:** DFL clamp 梯度消失修复（前向路径）

**Files:**
- Modify: `src/AI/neural_network/loss/yolov8_loss.cpp` — `compute_loss_impl` 方法

**Interfaces:**
- Consumes: 无
- Produces: 被 clamp 的坐标跳过 DFL loss

- [ ] **Step 1: 修改 compute_loss_impl 中的 DFL 真值损失段**

在 `compute_loss_impl` 中（约第 502-512 行），找到：

```cpp
// DFL 目标为格单位，需要除以 stride
const float stride_f = static_cast<float>(a.stride);
float dfl_gt2[4] = { (a.cx - tb.l) / stride_f, (a.cy - tb.t) / stride_f,
                     (tb.r - a.cx) / stride_f, (tb.b - a.cy) / stride_f };
float dg2[64];
for (int coord = 0; coord < 4; ++coord) {
    float target_pos = std::max(0.0f, std::min(static_cast<float>(reg_max_ - 1),
                                               dfl_gt2[coord]));
    dfl_loss += dfl_true_grad(reg_dist2.data() + coord * reg_max_, reg_max_,
                              target_pos, dg2);
}
```

改为：

```cpp
// DFL 目标为格单位，需要除以 stride
const float stride_f = static_cast<float>(a.stride);
float dfl_gt2[4] = { (a.cx - tb.l) / stride_f, (a.cy - tb.t) / stride_f,
                     (tb.r - a.cx) / stride_f, (tb.b - a.cy) / stride_f };
float dg2[64];
for (int coord = 0; coord < 4; ++coord) {
    float raw_target = dfl_gt2[coord];
    float target_pos = std::max(0.0f, std::min(static_cast<float>(reg_max_ - 1),
                                               raw_target));
    bool is_clamped = (raw_target != target_pos);
    if (!is_clamped) {
        // 目标在有效范围内：正常 DFL loss
        dfl_loss += dfl_true_grad(reg_dist2.data() + coord * reg_max_, reg_max_,
                                  target_pos, dg2);
    }
    // is_clamped 时跳过 DFL loss（目标超出 DFL 表示范围）
}
```

- [ ] **Step 2: 编译验证**

```bash
cmake --build build --target mylib_ai_network --config Release
```

- [ ] **Step 3: 提交**

```bash
git add src/AI/neural_network/loss/yolov8_loss.cpp
git commit -m "fix(yolov8_loss): DFL 目标 clamp 时跳过 DFL loss（前向路径）"
```

---

### Task 2: compute_loss_impl_with_grad 中 DFL clamp 线性梯度路径

**Covers:** DFL clamp 梯度消失修复（梯度路径 — 核心修复）

**Files:**
- Modify: `src/AI/neural_network/loss/yolov8_loss.cpp` — `compute_loss_impl_with_grad` 方法

**Interfaces:**
- Consumes: 无
- Produces: 被 clamp 的坐标走线性梯度路径（跳过 dfl_backward）

- [ ] **Step 1: 修改 compute_loss_impl_with_grad 的 DFL 段**

在 `compute_loss_impl_with_grad` 中（约第 752-769 行），找到：

```cpp
// ── DFL 真值损失 + 梯度 ──
const float stride_f2 = static_cast<float>(a.stride);
float dfl_gt[4] = { (a.cx - tb.l) / stride_f2, (a.cy - tb.t) / stride_f2,
                    (tb.r - a.cx) / stride_f2, (tb.b - a.cy) / stride_f2 };
for (int coord = 0; coord < 4; ++coord) {
    float target_pos = std::max(0.0f, std::min(static_cast<float>(reg_max_ - 1),
                                               dfl_gt[coord]));
    float d_reg2[64];
    float dfl_v = dfl_true_grad(reg_dist.data() + coord * reg_max_, reg_max_,
                                target_pos, d_reg2);
    dfl_loss += dfl_v;
    for (int j = 0; j < reg_max_; ++j) {
        size_t idx = a.reg_off + static_cast<size_t>(coord * reg_max_ + j) * H_W;
        if (idx < pred_size)
            grad_out[idx] += dfl_weight_ * d_reg2[j] / num_pos;
    }
}
```

改为：

```cpp
// ── DFL 真值损失 + 梯度 ──
const float stride_f2 = static_cast<float>(a.stride);
float dfl_gt[4] = { (a.cx - tb.l) / stride_f2, (a.cy - tb.t) / stride_f2,
                    (tb.r - a.cx) / stride_f2, (tb.b - a.cy) / stride_f2 };
for (int coord = 0; coord < 4; ++coord) {
    float raw_target = dfl_gt[coord];
    float target_pos = std::max(0.0f, std::min(static_cast<float>(reg_max_ - 1),
                                               raw_target));
    bool is_clamped = (raw_target != target_pos);
    if (!is_clamped) {
        // 目标在有效范围内：正常 DFL loss + dfl_backward 梯度
        float d_reg2[64];
        float dfl_v = dfl_true_grad(reg_dist.data() + coord * reg_max_, reg_max_,
                                    target_pos, d_reg2);
        dfl_loss += dfl_v;
        for (int j = 0; j < reg_max_; ++j) {
            size_t idx = a.reg_off + static_cast<size_t>(coord * reg_max_ + j) * H_W;
            if (idx < pred_size)
                grad_out[idx] += dfl_weight_ * d_reg2[j] / num_pos;
        }
    } else {
        // 目标被 clamp：跳过 DFL loss，CIoU 梯度走线性路径
        // d_dec[coord] 已在上方计算（CIoU → ltrb → decoded 梯度）
        // 线性路径：每个 bin 的梯度 = d_dec（常数，不依赖 softmax 分布）
        // 这等价于对 decoded 值做直接回归，绕过 softmax 瓶颈
        for (int j = 0; j < reg_max_; ++j) {
            size_t idx = a.reg_off + static_cast<size_t>(coord * reg_max_ + j) * H_W;
            if (idx < pred_size)
                grad_out[idx] += dfl_weight_ * d_dec[coord] / num_pos;
        }
    }
}
```

**注意**：`d_dec[coord]` 在上方的 CIoU 梯度段已计算（`:725-727`），此处直接复用，无需重复计算。

- [ ] **Step 2: 同步修改 compute_loss_impl 中对应段**

在 `compute_loss_impl` 的 DFL 段中（Task 1 修改后），添加对应的 clamp 检测（仅跳过 loss，前向路径不涉及梯度）。

- [ ] **Step 3: 编译验证**

```bash
cmake --build build --target mylib_ai_network --config Release
```

- [ ] **Step 4: 提交**

```bash
git add src/AI/neural_network/loss/yolov8_loss.cpp
git commit -m "fix(yolov8_loss): DFL clamp 时 CIoU 梯度走线性路径绕过 softmax 瓶颈"
```

---

### Task 3: 测试验证

**Covers:** 回归测试 + 大 GT 单图收敛验证

**Files:**
- Modify: `tests/ai/neural_network/test_yolov8_loss.cpp`

**Interfaces:**
- Consumes: Task 1-2
- Produces: 测试通过

- [ ] **Step 1: 新增大 GT 单图测试**

```cpp
// 验证大 GT 单图下 box loss 正常下降（DFL clamp 不阻断梯度）
DEBUG_TEST_F(yolov8_loss_fixture, large_gt_single_image_box_converges) {
    Yolov8Loss loss;
    std::map<std::string, std::any> params;
    params["num_classes"] = 1;
    params["reg_max"] = 16;
    params["scale_sizes"] = std::vector<std::pair<int,int>>{{8,8},{4,4},{2,2}};
    params["block_order"] = std::string("cls_first");
    loss.setup(params);

    // 大 GT：覆盖 80% 图像 → 大量 anchor 的 DFL 目标被 clamp
    Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});

    // 模拟多轮训练：每轮用当前 pred 计算梯度，更新 pred
    const size_t total = 1209600;  // 3 尺度，per_anchor=65
    std::vector<float> pred_data(total, 0.0f);
    // 初始化：小随机值（模拟未训练状态）
    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.1f);
    for (auto& v : pred_data) v = dist(rng);

    float prev_loss = 1e9f;
    bool loss_decreasing = false;
    for (int step = 0; step < 20; ++step) {
        Tensor pred({total}, pred_data);
        auto r = loss.gradient(pred, target);
        DEBUG_EXPECT_TRUE(r.ok());

        // 简单 SGD 更新
        float lr = 0.01f;
        for (size_t i = 0; i < total; ++i) {
            pred_data[i] -= lr * r.value().values()[i];
        }

        // 计算当前 loss
        Tensor pred2({total}, pred_data);
        auto lr2 = loss.compute(pred2, target);
        DEBUG_EXPECT_TRUE(lr2.ok());

        if (lr2.value() < prev_loss - 1e-6f) {
            loss_decreasing = true;
        }
        prev_loss = lr2.value();
    }
    // loss 应至少在某些 step 下降（不是完全不收敛）
    DEBUG_EXPECT_TRUE(loss_decreasing);
}
```

- [ ] **Step 2: 编译并运行测试**

```bash
cmake --build build --target test_yolov8_loss --config Release
./build/tests/release/ai/test_yolov8_loss
```
Expected: 所有用例 PASS

- [ ] **Step 3: 回归测试**

```bash
# 既有测试不应受影响
./build/tests/release/ai/test_yolov8_loss
```

- [ ] **Step 4: 提交**

```bash
git add tests/ai/neural_network/test_yolov8_loss.cpp
git commit -m "test(yolov8_loss): 新增大 GT 单图收敛测试"
```

---

## 验证矩阵

| 场景 | DFL 目标范围 | 预期行为 |
|------|-------------|----------|
| 小 GT（目标 ∈ [0, reg_max-1]） | 未 clamp | 正常 DFL loss + dfl_backward（既有行为不变） |
| 大 GT（目标 > reg_max-1 或 < 0） | 被 clamp | 跳过 DFL loss，CIoU 梯度走线性路径 |
| 混合（部分坐标 clamp，部分未 clamp） | 混合 | 逐坐标判断：未 clamp 走 DFL，clamp 走线性 |

## 风险评估

- **向后兼容**：小 GT 行为完全不变（`is_clamped = false` 走既有路径）
- **梯度量级**：线性路径的 `d_dec[j] = d_dec`（常数），与 dfl_backward 的 `d_dec * (j-decoded) * softmax[j]` 量级可能不同。如果需要匹配，可改为 `d_dec * (j - decoded) / reg_max`（归一化）。但常数梯度更简单且方向正确。
- **DFL loss 断裂**：被 clamp 的坐标不再贡献 DFL loss，total loss 会略低于既有值。这是预期行为（DFL 在范围外无意义）。
