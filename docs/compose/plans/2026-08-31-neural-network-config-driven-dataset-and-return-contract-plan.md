# neural_network：配置驱动数据集 + 统一返回契约（解码器可插拔）实施计划

> **For agentic workers:** 参考 `docs/compose/specs/2026-08-29-neural-network-train-framework-design.md` 的
> `InferenceResult` / `PostProcessor` 章节。计划用 checkbox（`- [ ]`）跟踪。

**Goal:** 让 `AI/neural_network` 新分支的数据加载与训练/推理返回彻底配置化，消除"未跟着配置走、写死在调用处/接口处"的死代码。

**范围：** 只动 `AI/neural_network` 新分支；不触碰旧 `AI::network`/`ai_network` 分支与基础组件（gemm/算子核心）。

**Tech Stack:** C++20、`mylib::result<T,E>`、`runtime::registry::TypeRegistry`、`parser/{json,yaml}`。

---

## 全局约束（核心约束，不可违反）

1. **C1 死代码定义**：凡"跟着网络/训练走"的模块使用逻辑都必须由配置驱动，不在调用处/接口处写死。
2. **C2 数据源三分层 & 缓存共享**：
   - **加载器（coco）**：只吃 COCO JSON，即 `res/datasets/<name>/annotations/instances.json`；
   - **转换层（ndjson）**：接受 ndjson 文件，下载图片并以 COCO 格式缓存落盘，随后交给 coco 加载器——**ndjson 不解析 coco、coco 不解析 ndjson**；
   - 保留该转换链与缓存，**不合并消冗、不删缓存**；命中缓存即免重复下载/转换（C2）。
3. **C3 资源路径**：`path/images_dir` 等一律 `get_exe_dir()/res/...` 拼接（基于 `mylib_file::get_exe_dir`）。
4. **C5 num_classes**：`detect_head.num_classes` 语义：`-1`（或字符串 `"auto"`）= 由数据集加载器推断并回填；`>0` = 显式配置，以配置为准（不推断）。
5. **C6 全程返回 `mylib::result<T,E>`**，不抛异常；错误在 E，负载在 T，不把错误揉进负载。
6. **解码器跟随网络走**：`InferenceResult` 的解码输出由配置驱动的 `PostProcessor` 生成，不写死在 `InferenceEngine::detect()`。

---

## 现状 `InferenceResult` 落地情况（规划基线）

| 项 | 现状 |
|---|---|
| `TrainResult` | ✅ 已落地（dag_trainer.h：ok/final_loss/losses/message） |
| `InferenceResult`（spec） | ❌ 未落地，推理返回零散 `result<Tensor>`/`vector<Tensor>`/`PostResult`/`vector<Detection>` |
| `predict/predict_batch` | ❌ 未实现 |
| 检测解码 | 写死于 `InferenceEngine::detect()`（硬编码 `cls_first` 布局、DFL、网格坐标、NMS） |

---

## Part A — 数据集配置驱动（方案 A：并入 `NetworkConfig`）

### Task A1：`DatasetConfig` + `NetworkConfig.dataset`
**Files:** `include/AI/neural_network/core/config.h`

- [ ] 新增 `data::DatasetConfig`：
  - `std::string type = "ndjson"`；`std::vector<std::string> fallback`（空=不回退）
  - `std::string path`；`std::string images_dir`；`int img_size=1024`；`int cache_size=8`；`bool download_images=false`
- [ ] `NetworkConfig` 增 `data::DatasetConfig dataset;`

### Task A2：`DatasetRegistry`（含回退）
**Files:** 新建 `include/.../registry/dataset_registry.h` + `src/.../registry/dataset_registry.cpp`
- [ ] 同 Loss/Operator Registry 风格：`register_dataset(type, factory)` / `create(const DatasetConfig&, const NetworkConfig*)`
- [ ] **数据源非平替**：`coco` = 加载器（直接吃 COCO JSON，`DetectDataset`）；`ndjson` = 转换层（`ndjson_converter` 产出 COCO 缓存后交同一 `DetectDataset`）；通用数组 `NdjsonDataset` 仅作通用分类/回归源
- [ ] `create` 按 `[type]+fallback` 逐一尝试；**工厂返回 error 或 `size()==0` 判失败即回退**；回退到 `coco` 实为"命中已有缓存免再转换"；全失败返回 error
- [ ] 静态注册 `coco`（加载器）、`ndjson`（转换层→coco 加载器）工厂
- [ ] 工厂返回 `std::shared_ptr<data::Dataset>`
- [ ] 归属 `src/AI/CMakeLists.txt` 的 `AI_NEURAL_NETWORK_SOURCES`

### Task A3：config_parser 支持 `dataset` 段
**Files:** `src/.../config/config_parser.cpp`、`include/.../config/config_parser.h`
- [ ] parse `network.dataset` 段为 `DatasetConfig`（缺省取默认值）

### Task A4：DAGTrainer 消费数据集配置 + num_classes 下沉
**Files:** `src/.../training/dag_trainer.cpp`、`include/.../training/dag_trainer.h`
- [ ] `run` 内：若未外部注入 `dataset`，则用 `config.dataset` 经 `DatasetRegistry::create` 构造（保持 C6）
- [ ] `num_classes`（`-1`/`"auto"`→数据集推断；`>0`→配置）回填从 `build` 下沉到拿到数据集后进行（C5）
- [ ] `build(config, dataset*)` 保留外部注入能力（测试用），两路径不冲突

### Task A5：测试改配置驱动
**Files:** `tests/ai/neural_network/test_yolov8_real_train.cpp`、`test_overfit_single_image.cpp`
- [ ] 改传 `config.dataset`，去除裸 `DetectDataset::create(ndjson_path,...)`

### Task A6：验收
- [ ] 新增 `test_dataset_registry`：`[ndjson,coco]` 回退、error/size0 判失败、未注册类型报错
- [ ] 回归 `test_yolov8_real_train`/`test_dag_trainer`，全项目编译

---

## Part B — 统一返回契约 + 可插拔解码器

### Task B1：`InferenceResult` 落地（raw + 解码负载并存）
**Files:** `include/.../inference/inference_engine.h`
- [ ] 定义 `struct InferenceResult`：
  ```cpp
  struct InferenceResult {
      std::vector<Tensor>        outputs;    // 原始网络输出（raw，供检查/专用解码）
      std::vector<Detection>     detections; // 解码后结构化负载（检测：bbox+class+conf）
      // 分类可复用 PostResult；负载与状态分离
      float  elapsed_ms = 0.0f;
      bool   ok = false;
      std::string error;
  };
  ```

### Task B2：解码器抽象 + `PostProcessorRegistry`（配置驱动）
**Files:** 新建 `include/.../inference/post_processor.h` + `src/.../inference/post_processor.cpp`
- [ ] `PostProcessor` 抽象：`mylib::result<InferenceResult> decode(const std::vector<Tensor>& raw, const PostProcessConfig&)`
- [ ] `PostProcessConfig`（可入 `NetworkConfig.output`）：`decoder`（`none`/`detect_dfl_nms`/`classify_softmax_topk`）+ 阈值/NMS 参数
- [ ] `PostProcessorRegistry`（同 Loss/Operator 风格），静态注册 `none`、`classify_softmax_topk`、`detect_dfl_nms`
- [ ] 把 `detect()` 里写死的解码（flat 布局解析/softmax/DFL/网格坐标/NMS）抽到 `detect_dfl_nms` decoder（消除 `cls_first` 硬编码，改与 `detect_head`/`yolov8_loss` 的 `block_order` 单一事实源对齐）

### Task B3：预测入口 + 引擎解耦
**Files:** `src/.../inference/inference_engine.cpp`、`include/.../inference/inference_engine.h`
- [ ] `predict(input)` / `predict_batch(inputs)`：`forward*` 得 raw → 按 `NetworkConfig.output` 经 Registry 取 decoder → 填 `InferenceResult`
- [ ] `detect()` 收敛为调用 decoder 的便捷入口（不再内联硬编码解码）
- [ ] `forward/forward_batch` 保持返回 raw（`result<Tensor>`/`vector<Tensor>`），供接入专用解码

### Task B4：Train/Infer 返回对齐
- [ ] `TrainResult` 与 `InferenceResult` 字段语义对齐（`ok`/`error` 状态 + 负载），命名 camelCase、全程 result

### Task B5：验收
- [ ] 新增 `test_inference_result`：`predict` 返回 `outputs`(raw)+`detections`(解码) 且 `ok`；`none` 选择器仅回 raw
- [ ] 新增 `test_post_processor_registry`；回归 `test_yolov8_e2e`（detect 一致性）
- [ ] 全项目编译

---

## 统一验证与收尾（rule 4 / 7）

- [ ] 回归 `tests/ai/neural_network` 全部测试 + 全项目编译
- [ ] 更新主 `README`、`AI`/`neural_network` 模块 README（数据加载与返回契约、解码器配置）
- [ ] 更新 `CONTEXT.md`、`CHANGELOG.md`
- [ ] 完善 `docs/开发手册/ai/neural_network/`（数据集注册表 / 返回值与解码器章节）
- [ ] Git 分步提交（rule 2）

---

## 执行方式

Part A 与 Part B 相互独立，可分两个子代理并行推进（rule 6）；每个 Task 编译通过 + 跑对应测试后提交（rule 7）。全程中文注释、类名 camelCase、变量/函数 snake_case（rule 3）。