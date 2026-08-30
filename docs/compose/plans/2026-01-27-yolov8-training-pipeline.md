# YOLOv8 训练流水线 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将配置驱动网络接入 DAG 训练/推理流水线，支持 YOLOv8n 端到端训练。

**Architecture:** NetworkConfig 的 connections 构建 DAG 张量路由，DAGTrainer 复用 RuntimeScheduler 执行前向/反向，TrainConfig 作为 C++ 结构体独立传入。Yolov8Loss 联合损失 + TaskAlignedAssigner 目标分配，通过注册表配置驱动。

**Tech Stack:** C++17/20, nlohmann::json, mylib::result, GoogleTest

## Global Constraints

- 命名空间：`AI::neural_network`
- 全程 `mylib::result<T>` 返回值，不抛异常
- 损失/分配器通过注册表配置驱动
- TrainConfig 是 C++ 结构体，不放 JSON 配置
- JSON 配置只定义：name, version, operators, connections, loss
- 测试框架：GoogleTest，测试文件位于 `tests/ai/neural_network/`

---

### Task 1: LossBase format_loss() + 单一损失实现

**Covers:** [S4.1, S4.2]

**Files:**
- Modify: `include/AI/neural_network/core/loss.h`
- Modify: 所有现有损失 .cpp 文件（追加 format_loss 实现）
- Test: `tests/ai/neural_network/test_loss_registry.cpp`

**Interfaces:**
- Consumes: LossBase
- Produces: `format_loss()` 虚方法 + `last_value_` 成员

- [ ] **Step 1: 在 loss.h 中添加 format_loss 和 last_value_**

在 LossBase 中添加：
```cpp
class LossBase {
public:
    // ... 现有方法 ...
    virtual std::string format_loss() const = 0;
protected:
    float last_value_ = 0.0f;  // compute() 时自动记录
};
```

- [ ] **Step 2: 在所有现有损失中实现 format_loss**

每个损失的 compute() 末尾添加 `last_value_ = result;`

MseLoss: `return "loss " + std::to_string(last_value_) + " (mse)";`
CrossEntropyLoss: `return "loss " + std::to_string(last_value_) + " (cross_entropy)";`
BinaryCrossEntropyLoss: `return "loss " + std::to_string(last_value_) + " (bce)";`
FocalLoss: `return "loss " + std::to_string(last_value_) + " (focal)";`
HuberLoss: `return "loss " + std::to_string(last_value_) + " (huber)";`
CiouLoss: `return "loss " + std::to_string(last_value_) + " (ciou)";`
DflLoss: `return "loss " + std::to_string(last_value_) + " (dfl)";`

- [ ] **Step 3: 编译验证 + 运行测试**

```bash
cmake --build build --config Debug --target mylib_AI --target test_loss_registry
build\tests\Debug\neural_network\test_loss_registry.exe
```

- [ ] **Step 4: 提交**

---

### Task 2: TensorRouter 张量路由表

**Covers:** [S5.2]

**Files:**
- Create: `include/AI/neural_network/runtime/tensor_router.h`
- Create: `src/AI/neural_network/runtime/tensor_router.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_operators.cpp`（追加）

**Interfaces:**
- Consumes: Tensor
- Produces: `TensorRouter` 类

- [ ] **Step 1: 创建 tensor_router.h**

```cpp
#pragma once
#include <string>
#include <map>
#include <vector>
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::runtime {

class TensorRouter {
public:
    void store(const std::string& name, const Tensor& t);
    const Tensor& get(const std::string& name) const;
    std::vector<Tensor> get_multi(const std::vector<std::string>& names) const;
    bool has(const std::string& name) const;
    void clear();

private:
    std::map<std::string, Tensor> tensors_;
};

} // namespace AI::neural_network::runtime
```

- [ ] **Step 2: 实现 tensor_router.cpp**

store: 存入 map
get: 查找，不存在则返回空 Tensor（或 failure）
get_multi: 按 names 顺序收集
has: 检查是否存在
clear: 清空 map

- [ ] **Step 3: 添加测试**

```cpp
TEST(TensorRouterTest, StoreAndGet) {
    runtime::TensorRouter router;
    Tensor t({2, 2}, {1, 2, 3, 4});
    router.store("conv1", t);
    EXPECT_TRUE(router.has("conv1"));
    EXPECT_FLOAT_EQ(router.get("conv1").data()[0], 1.0f);
}

TEST(TensorRouterTest, GetMulti) {
    runtime::TensorRouter router;
    router.store("a", Tensor({1}, {1.0f}));
    router.store("b", Tensor({1}, {2.0f}));
    auto result = router.get_multi({"a", "b"});
    EXPECT_EQ(result.size(), 2u);
}

TEST(TensorRouterTest, Clear) {
    runtime::TensorRouter router;
    router.store("x", Tensor({1}, {1.0f}));
    router.clear();
    EXPECT_FALSE(router.has("x"));
}
```

- [ ] **Step 4: 更新 CMakeLists.txt，编译测试**

- [ ] **Step 5: 提交**

---

### Task 3: ConfigParser 扩展 connections 解析

**Covers:** [S3.1]

**Files:**
- Modify: `include/AI/neural_network/core/config.h`（Connection 添加 input_index）
- Modify: `src/AI/neural_network/config/config_parser.cpp`
- Test: `tests/ai/neural_network/test_config_parser.cpp`

**Interfaces:**
- Consumes: NetworkConfig
- Produces: 完整的 connections 解析 + 验证

- [ ] **Step 1: 扩展 Connection 结构**

```cpp
struct Connection {
    std::string from;       // 源节点名称
    std::string to;         // 目标节点名称
    int input_index = -1;   // 多输入时的输入索引（-1 = 自动按出现顺序）
};
```

- [ ] **Step: 实现 + 测试 + 提交**

---

### Task 4: Yolov8Loss 联合损失

**Covers:** [S3.2, S4.3]

**Files:**
- Create: `include/AI/neural_network/loss/yolov8_loss.h`
- Create: `src/AI/neural_network/loss/yolov8_loss.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_yolov8_loss.cpp`

**Interfaces:**
- Consumes: LossBase, CiouLoss, BinaryCrossEntropyLoss, DflLoss
- Produces: `Yolov8Loss` 类，注册名 `"yolov8"`

- [ ] **Step 1: 创建 yolov8_loss.h**

```cpp
#pragma once
#include "AI/neural_network/core/loss.h"
#include <memory>

namespace AI::neural_network::loss {

class Yolov8Loss : public LossBase {
public:
    Yolov8Loss();
    ~Yolov8Loss() override = default;

    mylib::result<void> setup(const std::map<std::string, std::any>& params);

    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;
    std::string type() const override { return "yolov8"; }
    std::string format_loss() const override;
    mylib::result<std::string> serialize_config() const override;

private:
    std::shared_ptr<LossBase> ciou_loss_;
    std::shared_ptr<LossBase> bce_loss_;
    std::shared_ptr<LossBase> dfl_loss_;

    float box_weight_ = 7.5f;
    float cls_weight_ = 0.5f;
    float dfl_weight_ = 1.5f;
    std::vector<float> balance_ = {4.0f, 1.0f, 0.4f};

    float last_box_ = 0.0f;
    float last_cls_ = 0.0f;
    float last_dfl_ = 0.0f;
};

} // namespace AI::neural_network::loss
```

- [ ] **Step 2: 实现 yolov8_loss.cpp**

compute: 分别计算 CIoU/BCE/DFL，加权求和
format_loss: `"loss " + total + " (box= " + box + "  cls= " + cls + "  dfl= " + dfl + ")"`
注册: `"yolov8"` → Yolov8Loss

- [ ] **Step 3: 测试**

```cpp
TEST(Yolov8LossTest, FormatLoss) {
    loss::Yolov8Loss loss;
    // 简单前向验证 format_loss 不崩溃
    Tensor pred({1, 84, 8400}, std::vector<float>(1*84*8400, 0.5f));
    Tensor target({1, 4}, {0.5f, 0.5f, 0.1f, 0.1f});
    auto result = loss.compute(pred, target);
    EXPECT_TRUE(result.ok());
    auto fmt = loss.format_loss();
    EXPECT_TRUE(fmt.find("loss") != std::string::npos);
    EXPECT_TRUE(fmt.find("box=") != std::string::npos);
}
```

- [ ] **Step 4: 编译测试 + 提交**

---

### Task 5: AssignerBase + AssignerRegistry

**Covers:** [S6.1, S6.3]

**Files:**
- Create: `include/AI/neural_network/training/assigner.h`
- Create: `include/AI/neural_network/registry/assigner_registry.h`
- Create: `src/AI/neural_network/registry/assigner_registry.cpp`
- Modify: `src/AI/CMakeLists.txt`

**Interfaces:**
- Consumes: Tensor
- Produces: `AssignerBase`, `AssignerRegistry`

- [ ] **Step 1: 创建 assigner.h**

```cpp
#pragma once
#include <vector>
#include <string>
#include <functional>
#include <memory>
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::training {

struct Target {
    int class_id = -1;
    float xc = 0, yc = 0, w = 0, h = 0;
};

struct AssignerResult {
    std::vector<int> target_classes;
    std::vector<Target> target_boxes;
    std::vector<float> target_scores;
};

class AssignerBase {
public:
    virtual ~AssignerBase() = default;
    virtual AssignerResult assign(
        const std::vector<Tensor>& pred_boxes,
        const std::vector<Tensor>& pred_scores,
        const std::vector<Target>& gt_targets) const = 0;
    virtual std::string type() const = 0;
};

using AssignerFactory = std::function<std::unique_ptr<AssignerBase>()>;

} // namespace AI::neural_network::training
```

- [ ] **Step 2: 创建 assigner_registry.h + 实现**

参照 OperatorRegistry 模式。

- [ ] **Step 3: 编译验证 + 提交**

---

### Task 6: TaskAlignedAssigner

**Covers:** [S6.2]

**Files:**
- Create: `include/AI/neural_network/training/task_aligned_assigner.h`
- Create: `src/AI/neural_network/training/task_aligned_assigner.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_assigner.cpp`

**Interfaces:**
- Consumes: AssignerBase
- Produces: `TaskAlignedAssigner`，注册名 `"task_aligned"`

- [ ] **Step 1-5: 创建、实现、测试、提交**

分配策略：按 `score^alpha * IoU^beta` 排序选取 topk 个正样本。

---

### Task 7: DAGBuilder（Config → DAG）

**Covers:** [S5.1, S5.3, S5.4, S5.5]

**Files:**
- Create: `include/AI/neural_network/runtime/dag_builder.h`
- Create: `src/AI/neural_network/runtime/dag_builder.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_dag_builder.cpp`

**Interfaces:**
- Consumes: NetworkConfig, OperatorRegistry, TensorRouter, RuntimeScheduler
- Produces: `DAGBuilder` 类

- [ ] **Step 1: 创建 dag_builder.h**

```cpp
#pragma once
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/runtime/tensor_router.h"
#include "AI/neural_network/runtime/runtime_scheduler.h"
#include <vector>
#include <memory>

namespace AI::neural_network::runtime {

struct DAGBuildResult {
    RuntimeScheduler scheduler;
    TensorRouter router;
    std::vector<std::shared_ptr<operators::OperatorBase>> operators;
};

class DAGBuilder {
public:
    static mylib::result<DAGBuildResult> build(const NetworkConfig& config);
};

} // namespace AI::neural_network::runtime
```

- [ ] **Step 2: 实现 build()**

build() 流程：
1. 按拓扑序排列算子（根据 connections）
2. 为每个算子创建 DAGNode：
   - prepare_fn: 从 router 取输入 → op->forward() → 存入 router
   - 多输入算子（Concat/DetectHead）: get_multi()
3. 根据 connections 设置 dependencies
4. 返回 DAGBuildResult

- [ ] **Step 3: 测试**

构建一个简单的 Conv→BN→ReLU 线性链 + 一个 Concat 多输入测试。

- [ ] **Step 4: 编译测试 + 提交**

---

### Task 8: TrainConfig + DAGTrainer

**Covers:** [S3.4, S7.1, S7.2, S7.3, S7.4, S7.5]

**Files:**
- Create: `include/AI/neural_network/training/dag_trainer.h`
- Create: `src/AI/neural_network/training/dag_trainer.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_dag_trainer.cpp`

**Interfaces:**
- Consumes: DAGBuilder, TensorRouter, RuntimeScheduler, Optimizer, LRScheduler, AssignerRegistry, LossRegistry
- Produces: `TrainConfig` 结构体 + `DAGTrainer` 类

- [ ] **Step 1: 创建 dag_trainer.h（含 TrainConfig）**

```cpp
#pragma once
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include <map>
#include <any>

namespace AI::neural_network::training {

struct NMSConfig {
    float conf_threshold = 0.25f;
    float iou_threshold = 0.45f;
    int max_detections = 300;
};

struct TrainConfig {
    int epochs = 100;
    size_t batch_size = 16;
    int log_every = 10;
    int save_every = 0;
    std::string checkpoint_dir;
    unsigned seed = 42;
    std::string optimizer = "sgd";
    float learning_rate = 0.01f;
    float momentum = 0.937f;
    float weight_decay = 0.0005f;
    float max_grad_norm = 10.0f;
    std::string lr_scheduler = "cosine";
    int warmup_epochs = 3;
    float warmup_lr = 0.001f;
    float final_lr = 0.0001f;
    std::string assigner = "task_aligned";
    std::map<std::string, std::any> assigner_params;
    NMSConfig nms;
};

struct TrainResult {
    bool ok = false;
    float final_loss = 0.0f;
    std::vector<float> losses;
    std::string message;
};

class DAGTrainer {
public:
    mylib::result<void> build(const NetworkConfig& config);
    mylib::result<TrainResult> run(const data::Dataset& dataset, const TrainConfig& cfg);

private:
    runtime::DAGBuildResult dag_;
    std::shared_ptr<LossBase> loss_fn_;
};

} // namespace AI::neural_network::training
```

- [ ] **Step 2: 实现 DAGTrainer**

build(): 调用 DAGBuilder::build()，创建 loss_fn
run(): 按 TrainConfig 创建 optimizer/assigner/lr_scheduler，逐 epoch 训练

训练循环：
```
for epoch in epochs:
    for batch in dataset:
        dag_.router.clear()
        // DAG 前向（由 RuntimeScheduler 调度）
        dag_.scheduler.forward(...)
        // 损失计算
        loss = loss_fn->compute(predictions, targets)
        // DAG 反向
        dag_.scheduler.backward(...)
        // 优化器更新
        optimizer.step()
        // 日志（每 N batch）
        if batch_idx % log_every == 0:
            print("Epoch {}/{} | batch {}/{} | {} | lr= {} | {}s")
```

- [ ] **Step 3: 测试**

简单 Conv→BN→ReLU 线性链在小数据集上训练 1 epoch，验证损失下降。

- [ ] **Step 4: 编译测试 + 提交**

---

### Task 9: InferenceEngine DAG 模式

**Covers:** [S8.1, S8.2]

**Files:**
- Modify: `include/AI/neural_network/inference/inference_engine.h`
- Modify: `src/AI/neural_network/inference/inference_engine.cpp`
- Test: `tests/ai/neural_network/test_inference.cpp`

**Interfaces:**
- Consumes: DAGBuilder, TensorRouter, DetectHeadOperator (NMS)
- Produces: `build_dag()`, `forward_dag()`, `detect()`

- [ ] **Step 1: 扩展 InferenceEngine**

添加：
```cpp
struct Detection {
    float xc, yc, w, h;
    int class_id;
    float confidence;
};

mylib::result<void> build_dag(const NetworkConfig& config);
mylib::result<std::vector<Tensor>> forward_dag(const std::vector<Tensor>& inputs);
mylib::result<std::vector<Detection>> detect(
    const std::vector<Tensor>& inputs,
    const NMSConfig& nms_cfg);
```

- [ ] **Step 2: 实现**

build_dag: 调用 DAGBuilder::build()
forward_dag: DAG 前向，返回多尺度输出
detect: forward_dag → DFL decode → NMS → vector<Detection>

- [ ] **Step 3: 测试 + 提交**

---

### Task 10: 端到端 YOLOv8n 配置驱动测试

**Covers:** [S11]

**Files:**
- Create: `tests/ai/neural_network/test_yolov8_e2e.cpp`
- Modify: `tests/ai/neural_network/yolov8n.json`（添加 connections）

**Interfaces:**
- Consumes: 所有新增组件
- Produces: 端到端配置驱动 YOLOv8n 构建 + 前向 + 训练

- [ ] **Step 1: 更新 yolov8n.json 添加 connections**

- [ ] **Step 2: 创建端到端测试**

1. ConfigParser 解析完整配置（含 connections）
2. DAGBuilder 构建 DAG
3. TensorRouter 正确路由 skip connection
4. 前向传播输出形状正确
5. DAGTrainer 训练 1 epoch，损失下降

- [ ] **Step 3: 编译测试 + 提交**
