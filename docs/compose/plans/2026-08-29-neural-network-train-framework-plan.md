# neural_network 训练/推理框架实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**设计依据**: `docs/compose/specs/2026-08-29-neural-network-train-framework-design.md`

**Goal:** 让新的 `AI/neural_network` 分支具备训练/推理/检查点能力，并打通 **YOLOv8 兼容配置**（conv2d+batch_norm+relu 配置驱动网络）的纯 CPU 端到端闭环。

**闭环节点**: 构建 `new_test_yolov8` 配置 → 前向 → 反向 → Optimizer 更新 → 检查点保存 → 加载 → 推理。

**Tech Stack:** C++20, `mylib::result`, `debug::test`, 已有 `core/gemm`/`core/cpu_dispatch`/`conv2d im2col·col2im`, `parser/{json,yaml,onnx}`, `nlohmann/json`(vcpkg), `runtime/registry::TypeRegistry`

## Global Constraints

- 全程返回 `mylib::result<T,E>`；不抛异常。
- 类名 camelCase，变量/函数 snake_case，全中文注释。
- **纯 CPU**：本轮不启用 `RuntimeScheduler::GPU_SERIAL` 与 DAG 并发。
- 只用自有库 + nlohmann/json；不引入新第三方依赖。
- 每个 Task 遵循「编译通过 + 跑对应测试」（rule 7），Git 分步提交（rule 2）。
- 检查点三格式用 parser 独立实现，**不依赖旧 `ai_network/api/model_io`**。
- 梯度 NaN/inf 防御：裁剪/归约前将无效值置 0（对齐项目纪律）。
- ReLU 用官方普通 ReLU（无上界），前反向导数一致。

---

## Task 0: Git 还原点
- [ ] 创建还原点提交（`chore: restore point before neural_network train framework`）

---

## Task 1: Tensor 增强（core/tensor.h）
**Files:** Modify `include/AI/neural_network/core/tensor.h`

**Interfaces:**
- 生产：`grad` 字段、`has_grad/zero_grad/set_grad/grad`、`reshape/flatten`、基础数学（`add/mul/scale/add_inplace/mul_inplace/dot/sum/abs/clip/reciprocal_safe/sqrt_add_eps`）

- [ ] **Step 1: 新增梯度字段与访问器**（保持现有构造/shape/size/data/values 兼容）
- [ ] **Step 2: 新增形态操作** `reshape/flatten`
- [ ] **Step 3: 新增基础数学运算**（含剪裁/倒数/开方，供优化器与损失用）
- [ ] **Step 4: 编译验证** `cmake --build build --target test_neural_network_core`
- [ ] **Step 5: Commit**（`feat: enh Tensor with grad & math ops`）

---

## Task 2: 有状态算子签约迁移（core/operator.h + Parameter）
**Files:** Modify `include/AI/neural_network/core/operator.h`；Create `include/AI/neural_network/basic/parameter.h`

**Interfaces:**
- 生产：`Parameter` 容器（value + grad + `add_grad_inplace`）；`OperatorBase` 新签约 `forward(input)/backward(grad_output)/parameters()/param_grads()/init_params/set_params/get_params`（废弃旧 `forward(input,config)/backward(grad,config)`）
- 同时适配 `ActivationOperator`（relu/sigmoid）真实前反向（无参数）

- [ ] **Step 1: 新建 parameter.h**
- [ ] **Step 2: 迁移 operator.h 签约**（保留 `type/serialize/deserialize`）
- [ ] **Step 3: 实现 ActivationOperator 真实前反向**（relu: `max(x,0)`；sigmoid）
- [ ] **Step 4: 同步适配现有测试**（Mock 算子补 `parameters()` 等；`test_core_interfaces`/`test_operators`/`test_integration`）
- [ ] **Step 5: 编译 + 跑** `test_operators`、`test_neural_network_core`、`test_network_integration`
- [ ] **Step 6: Commit**

---

## Task 3: Conv2d 真实前反向（卷积闭环核心）
**Files:** Modify `include/AI/neural_network/operators/conv2d_operator.h` + `src/.../conv2d_operator.cpp`

**Interfaces:**
- 生产：内建 `weight[Cout][Cin*k*k]` + `bias[Cout]` 两个 `Parameter`；`forward` = im2col→`core::gemm`→+bias；`backward` = dw/db 计算 + col2im 回传 dx；`init_params`（He 初始化，对 relu）

- [ ] **Step 1: 算子内建 weight/bias（按 config 的 in/out/kernel 确定形状）**
- [ ] **Step 2: forward 实现**（复用已有 im2col + core::gemm）
- [ ] **Step 3: backward 实现**（dw/db + col2im 回传；NaN 防御）
- [ ] **Step 4: init_params**（He 分布）
- [ ] **Step 5: 新建 test_conv2d_op**（forward/backward vs 朴素卷积数值比对；梯度有限差分）
- [ ] **Step 6: 编译 + 跑** `test_conv2d_op`
- [ ] **Step 7: Commit**（`feat: real conv2d forward/backward`）

---

## Task 4: 新增 BatchNormOperator（对齐 YOLOv8 兼容配置）
**Files:** Create `include/AI/neural_network/operators/batch_norm_operator.h` + `src/.../batch_norm_operator.cpp`

**Interfaces:**
- 生产：注册 `batch_norm`；内建 `gamma/beta`（+ running_mean/var）`Parameter`；训练用 batch 统计归一化，推理用历史统计；**平面不除以 batch 的梯度纪律**

- [ ] **Step 1: 声明/定义 BatchNormOperator，注册 `batch_norm`**
- [ ] **Step 2: forward**（train/推理两态）
- [ ] **Step 3: backward**（dy→dx/dgamma/dbeta；训练态）
- [ ] **Step 4: 新建 test_bn_op**（两态数值/梯度校验）
- [ ] **Step 5: 编译 + 跑**
- [ ] **Step 6: Commit**

---

## Task 5: Optimizer + LR 调度（training/）
**Files:** Create `include/AI/neural_network/training/optimizer.h` + `src/.../training/optimizer.cpp`、`.../lr_scheduler.h` + `.../lr_scheduler.cpp`

**Interfaces:**
- 生产：`Optimizer`（SGD/Adam/AdamW、weight_decay、clip_grad_norm、`add_parameters/step/zero_grad/learning_rate/set_learning_rate`，state 外部 map）；`LRScheduler`（Step/Cosine/Exponential）

- [ ] **Step 1: OptimizerConfig + 参数注册**
- [ ] **Step 2: SGD**（momentum velocity）
- [ ] **Step 3: Adam/AdamW**（m/v 指数平均 + 偏差校正 + 解耦/耦合 weight_decay）
- [ ] **Step 4: clip_grad_norm_**（NaN/inf 置 0）
- [ ] **Step 5: LRScheduler**（Step/Cosine/Exp + current_lr）
- [ ] **Step 6: 新建 test_optimizer、test_lr_scheduler**
- [ ] **Step 7: 编译 + 跑 + Commit**

---

## Task 6: Dataset/DataLoader（data/ + NDJSON）
**Files:** Create `include/AI/neural_network/data/dataset.h` + `.../ndjson_dataset.h` + 对应 src

**Interfaces:**
- 生产：`Dataset`（size/get/indices）、`Sample`、`DataLoader`（load_batches/augment）、`NdjsonDataset`

- [ ] **Step 1: 定义 Dataset/Sample/Batch/DataLoader**
- [ ] **Step 2: DataLoader::load_batches**（indices shuffle 分批打包）
- [ ] **Step 3: DataLoader::augment**（归一化/翻转/裁剪轻量管线）
- [ ] **Step 4: NdjsonDataset**（`parser/ndjson` 行→Sample）
- [ ] **Step 5: 新建 test_dataset**
- [ ] **Step 6: 编译 + 跑 + Commit**

---

## Task 7: Trainer（training/trainer.h）
**Files:** Create `include/AI/neural_network/training/trainer.h` + `src/.../training/trainer.cpp`

**Interfaces:**
- 生产：`TrainConfig`（epochs/batch_size/gradient_accumulation/optimizer_cfg/lr_cfg/checkpoint 配置）、`Trainer::run`、`train_step_`、`save_checkpoint_`

- [ ] **Step 1: TrainConfig + 训练返回值**
- [ ] **Step 2: 训练循环**（batch 前向→loss→反向→(累计)→step）
- [ ] **Step 3: 梯度积累**（gradient_accumulation 批累计后一次 step）
- [ ] **Step 4: LR 调度挂接**（批量/epoch 粒度）
- [ ] **Step 5: 检查点保存接口**（委托 versioning::ModelHandler，见 Task 9）
- [ ] **Step 6: 新建 test_trainer**（合成数据收敛断言）
- [ ] **Step 7: 编译 + 跑 + Commit**

---

## Task 8: InferenceEngine（inference/inference_engine.h）
**Files:** Create `include/AI/neural_network/inference/inference_engine.h` + `src/.../inference/inference_engine.cpp`

**Interfaces:**
- 生产：`InferenceConfig`、`InferenceResult`、`forward/forward_batch/postprocess/predict/predict_batch`

- [ ] **Step 1: 前向包装（沿算子链 forward）**
- [ ] **Step 2: forward_batch**（逐样本批处理）
- [ ] **Step 3: postprocess**（通用分类/特征后处理 + softmax/top-k；检测 NMS 留待）
- [ ] **Step 4: predict/predict_batch 便捷入口**
- [ ] **Step 5: 新建 inference_test**
- [ ] **Step 6: 编译 + 跑 + Commit**

---

## Task 9: 检查点三格式（versioning/ + parser）
**Files:** Create `include/AI/neural_network/versioning/{json_model_handler,yaml_model_handler,onnx_model_handler}.h` + 对应 src（在现有 versioning 目录内新增）

**Interfaces:**
- 生产：`JsonModelHandler`/`YamlModelHandler`/`OnnxModelHandler`，各自实现 `ModelHandler::load/save`（结构配置 + 权重，独立于旧 model_io）；`Trainer` 按 `checkpoint_format`/扩展名路由

- [ ] **Step 1: JSON handler**（结构 + 权重数组，parser/json）
- [ ] **Step 2: YAML handler**（parser/yaml）
- [ ] **Step 3: ONNX handler**（parser/onnx 通用导出/导入）
- [ ] **Step 4: 新建 checkpoint_test**（三格式 save/load 回环一致）
- [ ] **Step 5: 编译 + 跑 + Commit**

---

## Task 10: 端到端 YOLOv8 兼容配置闭环 + 回归
**Files:** Modify `tests/ai/neural_network/new_test_yolov8.cpp`、Modify `tests/ai/neural_network/CMakeLists.txt`

**Interfaces:**
- 消费：`Trainer`、`InferenceEngine`、`DataLoader`、三格式 handler、conv/bn/relu 算子
- 生产：`train_test`（YOLOv8 兼容配置收敛）、`inference_test`

- [ ] **Step 1: 用 YOLOv8 兼容配置 JSON 构建 Network**
- [ ] **Step 2: DataLoader 喂入 NDJSON 数据 → Trainer.run**（loss 收敛断言）
- [ ] **Step 3: InferenceEngine.predict**（保存后按扩展名加载再推理）
- [ ] **Step 4: 三格式检查点回环**（converged → save → load → predict 一致）
- [ ] **Step 5: 回归所有 neural_network 测试 + 全项目编译**
- [ ] **Step 6: 最终 Commit**

---

## Task 11: 文档维护（rule 4）
- [ ] 更新主 `README`、`AI` 模块 / `neural_network` 模块 README
- [ ] 更新 `CONTEXT.md`、`CHANGELOG.md`
- [ ] 完善 `docs/开发手册/ai/neural_network/`（新增训练/优化器/数据/推理章节）

---

## 执行方式

任务耦合较紧（先增强 Tensor→迁移算子→优化器→训练→推理→检查点），建议在当前会话 **Inline** 顺序执行；涉及独立模块的小步（如 optimizer、lr_scheduler）可委托子代理并行推进（rule 6）。每步执行后跑对应测试验收（rule 7）。