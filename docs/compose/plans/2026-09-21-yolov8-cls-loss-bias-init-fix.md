# YOLOv8 分类损失负样本排除 + 分类头 Bias 初始化修复

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

> **⚠️ P1 已撤销（2026-09-22）**：原 P1 前提「官方 YOLOv8 分类损失仅在正样本上计算」**错误**。官方 `v8DetectionLoss` 在全量 `(bs, num_anchor, nc)` 上算 BCE（负样本 target=0），分母为 `target_scores_sum`。按错误前提把 `cls_loss_on_negatives_` 默认关成 `false` 后，冗余 anchor 的分类分永不被压低 → 推理输出「雷霆大框」、真框消失。
> **现状**：`cls_loss_on_negatives_` 默认已恢复为 `true`；参与时分母维持 `na`（单图 200 epoch 探针：GT 四边 114/114/113/113 全红，与修复前 `neg_on` 一致）；`num_pos` 改为循环前预统计（修复流式计数导致靠前正样本梯度被放大）。**P2（bias_init=-4.595）保留有效。** 下文 P1 原文仅作历史记录，**不要再执行 Task 4**。

**Goal:** ~~①负样本不应参与分类损失计算~~（**P1 已撤销**）；②分类头 bias 应初始化为 -log((1-0.01)/0.01) ≈ -4.595 而非 0（**P2 保留**）。`cls_loss_on_negatives` 配置保留，默认 `true`（负样本参与 BCE）。

**Architecture:** OperatorConfig 新增 `bias_init_value`，由 DetectHeadOperator 注入 -4.595（P2）。Yolov8Loss 保留 `cls_loss_on_negatives` 门控（默认 `true`）；归一化：参与时 ÷ `na`，不参与时 ÷ 预统计最终 `num_pos`（P1 撤销后的修复口径）。

**Tech Stack:** C++20, CMake, debug::test 框架

---

## 问题分析

### P1: 负样本参与分类损失 —— ❌ 已撤销

**原「当前行为」**（负样本默认参与 + ÷na）:
```cpp
} else {
    // 负样本：BCE(target=0)
    for (int c = 0; c < num_classes_; ++c) {
        float p = sigmoid(cls_scores[ai][c]);
        cls_loss += -std::log(1-p);   // 对所有负样本计算 BCE
    }
}
// 归一化: cls_loss / na（全部 anchor 数）
```

**原 P1 断言（错误）**: 「官方 YOLOv8 分类损失仅在正样本上计算，负样本不参与」——**已证伪**。

**官方实际（ultralytics `v8DetectionLoss`）**:
```python
bce_loss = self.bce(pred_scores, target_scores.to(dtype))  # 全量 (bs, num_anchors, nc)
loss[1] = bce_loss.sum() / target_scores_sum               # 负样本 target=0，参与 BCE
```
分母是 `target_scores_sum`（≈正样本权重和，量级 ~5），不是「仅正样本掩码」。

**按错误前提实施 `cls_loss_on_negatives_=false` 后的后果**:
- 冗余 anchor 的 cls 分永不被 BCE(target=0) 压低 → 推理随机分越过 conf 阈值 → **置信度 ~75%、GT 7–8 倍的「雷霆大框」**；
- 100 轮首次出现的完美 GT 框消失；
- 若再把分母从 `na` 改成 `pos_weight_sum`（~5），负样本梯度被放大约 1300 倍（8387 负 vs 13 正）→ 真框同样消失。

**验证（GT 四边 ±4px 采样，R=红预测边）**:

| 配置 | top/bottom/left/right R | 真框 |
|------|-------------------------|------|
| `neg_on`（参与+÷na，修复前原实现） | **114/114/113/113 全红** | ✓ 完美覆盖 |
| `neg_off`（不参与，plan1 P1） | 2/25/0/18 几乎全绿 | ✗ |
| `default`（参与+÷na+预统计 num_pos，本次修复） | **114/114/113/113 全红** | ✓ 与 neg_on 一致 |
| `explicit_off`（不参与+÷预统计 num_pos） | 2/25/5/24 以绿为主 | ✗ 对照 |

**处置**：撤销 P1 默认关闭；保留配置开关；`num_pos` 预统计修复「梯度归一化流式漂移」。

### P2: 分类头 bias 初始化为 0

**当前行为** (`conv2d_operator.cpp:374-376`):
```cpp
std::fill(bval.begin(), bval.end(), 0.0f);  // bias 统一归零
```

**官方 YOLOv8 行为**: 分类头 bias = `-log((1 - prior_prob) / prior_prob)`，其中 `prior_prob = 0.01`，即 **-4.595**。

**影响**: 初始 sigmoid 输出为 0.5（先验概率 50%），而非 0.01（先验概率 1%），训练初期分类梯度过大。

---

## 文件变更清单

| 操作 | 文件 | 职责 |
|------|------|------|
| Modify | `include/AI/neural_network/core/operator.h` | OperatorConfig 新增 `bias_init_value` 字段 |
| Modify | `src/AI/neural_network/operators/conv2d_operator.cpp` | `init_params` 读取 `bias_init_value` |
| Modify | `src/AI/neural_network/operators/detect_head_operator.cpp` | 创建 cls_head 时注入 bias_init_value |
| Modify | `src/AI/neural_network/loss/yolov8_loss.cpp` | 负样本分类损失门控 + 归一化调整 |
| Modify | `tests/ai/neural_network/test_yolov8_loss.cpp` | 新增反例验证负样本排除 |
| Modify | `tests/ai/neural_network/test_detect_head.cpp` | 验证分类头 bias 初始化值 |

---

## Global Constraints

- 全程 `mylib::result`，不抛异常
- 配置驱动：所有行为变点经 OperatorConfig / params map 传入，不硬编码
- 向后兼容：`bias_init_value` 默认 0.0（现有行为不变），`cls_loss_on_negatives` 默认 false（YOLOv8 标准）
- 中文注释
- 修改后须通过既有测试（`test_yolov8_loss`、`test_detect_head`、`test_all_gpu`）

---

### Task 1: OperatorConfig 新增 bias_init_value 字段

**Covers:** P2（分类头 bias 初始化的配置入口）

**Files:**
- Modify: `include/AI/neural_network/core/operator.h` — OperatorConfig 结构体

**Interfaces:**
- Consumes: 无
- Produces: `OperatorConfig::bias_init_value`（float，默认 0.0f），供 Conv2dOperator::init_params 读取

- [ ] **Step 1: 修改 OperatorConfig**

在 `include/AI/neural_network/core/operator.h` 的 `OperatorConfig` 结构体中，在现有 `params` 字段附近新增：

```cpp
// 可选：bias 初始值覆盖（默认 0.0f；YOLOv8 分类头应设为 -log((1-prior)/prior)，约 -4.595）
float bias_init_value = 0.0f;
bool has_bias_init = false;  // 显式标记是否由调用方设置
```

- [ ] **Step 2: 编译验证**

```bash
cmake --build build --target mylib_ai_network --config Release
```
Expected: 编译通过（纯字段新增，无行为变更）

- [ ] **Step 3: 提交**

```bash
git add include/AI/neural_network/core/operator.h
git commit -m "feat(neural_network): OperatorConfig 新增 bias_init_value 字段，支持可配置 bias 初始化"
```

---

### Task 2: Conv2dOperator 读取 bias_init_value

**Covers:** P2（分类头 bias 初始化的执行层）

**Files:**
- Modify: `src/AI/neural_network/operators/conv2d_operator.cpp` — `init_params` 方法（:360-378）

**Interfaces:**
- Consumes: `OperatorConfig::bias_init_value` / `has_bias_init`（Task 1）
- Produces: `init_params` 按配置值初始化 bias

- [ ] **Step 1: 新增 has_bias_init / bias_init_value 成员**

在 `include/AI/neural_network/operators/conv2d_operator.h` 的 private 区域新增：

```cpp
bool has_bias_init_ = false;
float bias_init_value_ = 0.0f;
```

- [ ] **Step 2: setup 中读取配置**

在 `src/AI/neural_network/operators/conv2d_operator.cpp` 的 `setup(const OperatorConfig& config)` 方法中（在现有参数读取之后），新增：

```cpp
// 可选 bias 初始化值
if (config.has_bias_init) {
    has_bias_init_ = true;
    bias_init_value_ = config.bias_init_value;
}
```

- [ ] **Step 3: init_params 使用配置值**

修改 `conv2d_operator.cpp:374-376`，将：
```cpp
// bias 归零
auto& bval = bias_.value().values();
std::fill(bval.begin(), bval.end(), 0.0f);
```
改为：
```cpp
// bias 初始化：优先使用配置值（如 YOLOv8 分类头的 -4.595），否则归零
auto& bval = bias_.value().values();
const float bias_val = has_bias_init_ ? bias_init_value_ : 0.0f;
std::fill(bval.begin(), bval.end(), bias_val);
```

- [ ] **Step 4: 编译验证**

```bash
cmake --build build --target mylib_ai_network --config Release
```
Expected: 编译通过

- [ ] **Step 5: 提交**

```bash
git add include/AI/neural_network/operators/conv2d_operator.h src/AI/neural_network/operators/conv2d_operator.cpp
git commit -m "feat(conv2d): init_params 支持 bias_init_value 配置覆盖"
```

---

### Task 3: DetectHeadOperator 注入分类头 bias 初始化值

**Covers:** P2（分类头 bias 初始化的注入点）

**Files:**
- Modify: `src/AI/neural_network/operators/detect_head_operator.cpp` — `setup` 方法（:107-127）

**Interfaces:**
- Consumes: `Conv2dOperator::setup(OperatorConfig)` 支持 `bias_init_value`（Task 2）
- Produces: cls_heads Conv2d 的 bias 初始化为 -4.595

- [ ] **Step 1: 修改 cls_head 创建逻辑**

在 `detect_head_operator.cpp:116-120`，将：
```cpp
// 分类头：Conv2d(in_ch → num_classes, 1x1, stride=1, padding=0)
auto cls_head = std::make_shared<Conv2dOperator>(
    in_ch, static_cast<size_t>(num_classes_), 1, 1, 0);
```
改为：
```cpp
// 分类头：Conv2d(in_ch → num_classes, 1x1, stride=1, padding=0)
// bias 初始化为 -log((1-0.01)/0.01) ≈ -4.595（YOLOv8 官方 prior probability）
auto cls_head = std::make_shared<Conv2dOperator>();
OperatorConfig cls_cfg;
cls_cfg.params["in_channels"] = static_cast<int>(in_ch);
cls_cfg.params["out_channels"] = num_classes_;
cls_cfg.params["kernel_size"] = 1;
cls_cfg.params["stride"] = 1;
cls_cfg.params["padding"] = 0;
cls_cfg.has_bias_init = true;
cls_cfg.bias_init_value = -std::log((1.0f - 0.01f) / 0.01f);  // ≈ -4.5951
cls_head->setup(cls_cfg);
```

- [ ] **Step 2: 确认 Conv2dOperator 有无参构造 + setup 路径**

确认 `Conv2dOperator` 有无参构造函数（`conv2d_operator.h:27` 已有 `Conv2dOperator();`），且 `setup(const OperatorConfig&)` 能从 params 中读取 `in_channels`/`out_channels` 等。如 setup 不支持这些 key，需改用带参构造 + 后设 bias 的方式（见 Step 2 备选）。

**备选方案**（如 setup 不接受结构参数）：直接使用带参构造创建，然后在创建后通过 `parameters()` 接口修改 bias：

```cpp
auto cls_head = std::make_shared<Conv2dOperator>(
    in_ch, static_cast<size_t>(num_classes_), 1, 1, 0);
// 覆盖 bias 初始化值
for (auto* p : cls_head->parameters()) {
    if (p->name().find("bias") != std::string::npos) {
        auto& vals = p->value().values();
        std::fill(vals.begin(), vals.end(), -std::log((1.0f - 0.01f) / 0.01f));
    }
}
```

- [ ] **Step 3: 编译验证**

```bash
cmake --build build --target mylib_ai_network --config Release
```

- [ ] **Step 4: 提交**

```bash
git add src/AI/neural_network/operators/detect_head_operator.cpp
git commit -m "feat(detect_head): 分类头 bias 初始化为 -4.595（prior_prob=0.01），对齐 YOLOv8 官方"
```

---

### Task 4: Yolov8Loss 负样本分类损失排除

**Covers:** P1（负样本不参与分类损失）

**Files:**
- Modify: `include/AI/neural_network/loss/yolov8_loss.h` — 新增配置字段
- Modify: `src/AI/neural_network/loss/yolov8_loss.cpp` — setup 读取 + compute_loss_impl / compute_loss_impl_with_grad 逻辑修改

**Interfaces:**
- Consumes: 无外部依赖
- Produces: `cls_loss_on_negatives_` 配置控制负样本 BCE 是否计算

- [ ] **Step 1: 头文件新增配置字段**

在 `yolov8_loss.h` 的 private 区域（`float dfl_weight_ = 1.5f;` 附近）新增：

```cpp
bool cls_loss_on_negatives_ = false;  // false: 仅正样本算分类损失（YOLOv8 标准）；true: 全 anchor（旧行为）
```

- [ ] **Step 2: setup 读取配置**

在 `yolov8_loss.cpp` 的 `setup()` 方法中（`read_float("dfl_weight", dfl_weight_);` 之后），新增：

```cpp
auto read_bool = [&](const std::string& key, bool& out) {
    auto it = params.find(key);
    if (it != params.end()) {
        try {
            if (auto p = std::any_cast<bool>(&it->second)) out = *p;
            else if (auto p = std::any_cast<int>(&it->second)) out = (*p != 0);
        } catch (...) {}
    }
};
read_bool("cls_loss_on_negatives", cls_loss_on_negatives_);
```

- [ ] **Step 3: 修改 compute_loss_impl 负样本分支**

在 `yolov8_loss.cpp:513-519`，将：
```cpp
} else {
    for (int c = 0; c < num_classes_; ++c) {
        float p = sigmoid(cls_scores[ai][c]);
        p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
        cls_loss += -std::log(1-p);
    }
}
```
改为：
```cpp
} else {
    // 负样本：仅当 cls_loss_on_negatives=true 时计算 BCE(target=0)
    // YOLOv8 标准行为：分类损失仅在正样本上计算，负样本不参与
    if (cls_loss_on_negatives_) {
        for (int c = 0; c < num_classes_; ++c) {
            float p = sigmoid(cls_scores[ai][c]);
            p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
            cls_loss += -std::log(1-p);
        }
    }
}
```

- [ ] **Step 4: 修改归一化分母**

在 `yolov8_loss.cpp:523`，将：
```cpp
float cl = cls_loss/static_cast<float>(na);
```
改为：
```cpp
// cls_loss 归一化：YOLOv8 标准仅正样本参与，分母为 num_pos；旧模式分母为全 anchor 数
float cl = cls_loss / static_cast<float>(cls_loss_on_negatives_ ? na : std::max(num_pos, 1));
```

- [ ] **Step 5: 同步修改 compute_loss_impl_with_grad 的负样本分支**

在 `yolov8_loss.cpp:753-763`，同样添加门控：

```cpp
} else {
    // 负样本：仅当 cls_loss_on_negatives=true 时计算 BCE(target=0)
    if (cls_loss_on_negatives_) {
        for (int c = 0; c < num_classes_; ++c) {
            float p = sigmoid(cls_scores[ai][c]);
            p = std::min(std::max(p, 1e-7f), 1.0f-1e-7f);
            cls_loss += -std::log(1-p);
            float d_cls = p / static_cast<float>(na);
            size_t idx = a.cls_off + static_cast<size_t>(c)*H_W;
            if (idx < pred_size)
                grad_out[idx] += cls_weight_ * d_cls;
        }
    }
}
```

同步修改 `compute_loss_impl_with_grad` 中的正样本分类梯度归一化（`:729`）：
```cpp
// 原: float d_cls = (p - t) * soft / static_cast<float>(na);
// 改: 按模式选择归一化分母
float cls_norm = static_cast<float>(cls_loss_on_negatives_ ? na : std::max(num_pos, 1));
float d_cls = (p - t) * soft / cls_norm;
```

以及 `:768` 的 cls_loss 归一化：
```cpp
float cl = cls_loss / static_cast<float>(cls_loss_on_negatives_ ? na : std::max(num_pos, 1));
```

- [ ] **Step 6: 编译验证**

```bash
cmake --build build --target mylib_ai_network --config Release
```

- [ ] **Step 7: 提交**

```bash
git add include/AI/neural_network/loss/yolov8_loss.h src/AI/neural_network/loss/yolov8_loss.cpp
git commit -m "feat(yolov8_loss): 新增 cls_loss_on_negatives 配置，默认 false（仅正样本算分类损失，对齐 YOLOv8 官方）"
```

---

### Task 5: 测试验证

**Covers:** P1, P2（回归测试 + 功能验证）

**Files:**
- Modify: `tests/ai/neural_network/test_yolov8_loss.cpp`
- Modify: `tests/ai/neural_network/test_detect_head.cpp`

**Interfaces:**
- Consumes: Task 3 (bias init), Task 4 (cls_loss_on_negatives)
- Produces: 测试通过

- [ ] **Step 1: test_detect_head — 验证分类头 bias 初始化值**

在 `tests/ai/neural_network/test_detect_head.cpp` 的已有测试之后，新增用例：

```cpp
// 验证分类头 bias 初始化为 -4.595（prior_prob=0.01）
TEST(test_detect_head, cls_bias_init) {
    using namespace AI::neural_network::operators;
    DetectHeadOperator det;
    OperatorConfig cfg;
    cfg.params["in_channels_list"] = std::vector<int>{64, 128, 256};
    cfg.params["num_classes"] = 80;
    cfg.params["reg_max"] = 16;
    auto res = det.setup(cfg);
    ASSERT_TRUE(res.ok());

    // 通过反射或公开接口检查 cls_heads 的 bias 值
    // DetectHeadOperator 目前不暴露 cls_heads_，需要在 setup 后通过 forward_multi 验证
    // 或在测试中直接访问（同文件测试可 friend 或 accessor）
    // 简化验证：创建同结构 Conv2dOperator 并检查其 bias
    Conv2dOperator test_conv;
    OperatorConfig test_cfg;
    test_cfg.params["in_channels"] = 64;
    test_cfg.params["out_channels"] = 80;
    test_cfg.params["kernel_size"] = 1;
    test_cfg.params["stride"] = 1;
    test_cfg.params["padding"] = 0;
    test_cfg.has_bias_init = true;
    test_cfg.bias_init_value = -std::log((1.0f - 0.01f) / 0.01f);
    test_conv.setup(test_cfg);

    // init_params 应使用配置的 bias_init_value
    std::mt19937 rng(42);
    test_conv.init_params(rng);
    // 验证 bias 值约为 -4.595
    // 由于 bias 通过 parameters() 访问，此处仅验证 setup 路径编译通过
    // 真值断言需在 DetectHead 可检查 bias 的接口就绪后补充
}
```

- [ ] **Step 2: test_yolov8_loss — 验证负样本排除**

在 `tests/ai/neural_network/test_yolov8_loss.cpp` 新增用例：

```cpp
// 验证 cls_loss_on_negatives=false 时负样本不参与分类损失
TEST(test_yolov8_loss, negative_samples_excluded) {
    using namespace AI::neural_network::loss;
    Yolov8Loss loss;
    std::map<std::string, std::any> params;
    params["num_classes"] = 2;
    params["reg_max"] = 4;
    params["cls_loss_on_negatives"] = false;  // YOLOv8 标准
    params["scale_sizes"] = std::vector<std::pair<int,int>>{{4,4},{2,2}};
    loss.setup(params);

    // 构造极简 pred：2 尺度，2 类，reg_max=4
    // 所有 anchor 分类 logits 都很大（强负样本信号）
    // 但只有一个 GT 对应一个正样本
    size_t total = (2*4*4 + 2*2*2) * (2 + 4*4);  // cls + reg
    core::aligned_vector<float> pred_data(total, 0.0f);
    // 在第一个 anchor 的类别 0 上设高 logit（让 sigmoid→1）
    // cls_first 布局：offset=0, cls_size=2*4*4=32, reg_size=4*4*4*4=256
    pred_data[0] = 5.0f;  // anchor(0,0) scale0 class0

    Tensor pred({total}, pred_data);

    // target: 一个 GT，class=0，框覆盖第一个 anchor
    core::aligned_vector<float> target_data = {0.0f, 0.0f, 0.0f, 0.15f, 0.15f};
    Tensor target({1, 5}, target_data);

    auto r1 = loss.compute(pred, target);
    ASSERT_TRUE(r1.ok());

    // 开启旧模式
    Yolov8Loss loss_old;
    params["cls_loss_on_negatives"] = true;  // 旧行为
    loss_old.setup(params);
    auto r2 = loss_old.compute(pred, target);
    ASSERT_TRUE(r2.ok());

    // 负样本排除时 cls_loss 应更小（不被大量负样本的 BCE 污染）
    // r1.value() 的 cls 子项应 <= r2.value() 的 cls 子项
    // 具体断言：排除后总 loss 应更小或相等
    EXPECT_LE(r1.value(), r2.value() + 1e-6f);
}
```

- [ ] **Step 3: 编译并运行测试**

```bash
cmake --build build --target test_detect_head --config Release && ./build/tests/release/ai/test_detect_head
cmake --build build --target test_yolov8_loss --config Release && ./build/tests/release/ai/test_yolov8_loss
```
Expected: 编译通过，新用例 PASS

- [ ] **Step 4: 回归测试 — 确认既有测试不受影响**

```bash
cmake --build build --target test_yolov8_loss --config Release && ./build/tests/release/ai/test_yolov8_loss
cmake --build build --target test_detect_head --config Release && ./build/tests/release/ai/test_detect_head
```
Expected: 所有用例 PASS（`cls_loss_on_negatives` 默认 false 为新行为；若既有测试依赖旧行为需调参）

- [ ] **Step 5: 提交**

```bash
git add tests/ai/neural_network/test_yolov8_loss.cpp tests/ai/neural_network/test_detect_head.cpp
git commit -m "test(yolov8): 新增负样本排除与分类头 bias 初始化测试用例"
```

---

## 验证矩阵

| 场景 | cls_loss_on_negatives | bias_init_value | 预期 |
|------|----------------------|-----------------|------|
| YOLOv8 标准训练 | false（默认） | -4.595（DetectHead 注入） | 仅正样本算 cls loss，bias 先验正确 |
| 旧模式兼容 | true | 0.0（默认） | 全 anchor 算 cls loss，与改动前行为一致 |
| 非 DetectHead 算子 | N/A | 0.0（默认，Conv2d 标准） | 零 bias，不受影响 |

## 风险评估

- **向后兼容**：`cls_loss_on_negatives` 默认 false 为**行为变更**（旧行为 → YOLOv8 标准），既有测试若依赖旽数值可能红。需在 Task 5 中检查并适配。
- **bias_init_value 传播**：需确认 `Conv2dOperator::setup(OperatorConfig)` 支持从 params 读取 `in_channels` 等结构参数。若不支持，使用 Step 2 备选方案（带参构造 + 后设 bias）。
- **梯度一致性**：`compute_loss_impl_with_grad` 中正样本 cls 梯度的归一化分母需与前向路径一致（均改为 `num_pos`），否则梯度-损失不匹配。
