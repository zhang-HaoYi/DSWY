# inference_engine

> **模块文件**：`include/AI/neural_network/inference/inference_engine.h` + `src/AI/neural_network/inference/inference_engine.cpp`
> **职责**：推理引擎（**V1 串行定锚实现**），自持算子链或 DAG 做前向，统一预测接口串接后处理解码，并复用 CheckpointIO 保存/加载权重。对外契约由基类 [IInferenceEngine](#50-v1-定锚语义三处强制同步方案-c1)（`i_inference_engine.h`）表达，本类继承并 `override`；rev 选型见 [infer_rev.md](./infer_rev.md)。
> **相关手册**：[post_processor.md](./post_processor.md)、[async_inference_engine.md](./async_inference_engine.md)（异步流水线封装，2026-10-18）、[async_parallel_engine.md](./async_parallel_engine.md)（多帧在途异步外壳，2026-11-02）、[infer_rev.md](./infer_rev.md)、[../versioning/checkpoint_io.md](../versioning/checkpoint_io.md)、[../operators/detect_head_operator.md](../operators/detect_head_operator.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
  - [5.0 V1 定锚语义（三处强制同步，方案 C1）](#50-v1-定锚语义三处强制同步方案-c1)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

InferenceEngine 是训练之外的另一条执行路径：不初始化随机权重、不做梯度，负责加载权重后的前向与解码。它不依赖 BasicNetwork，自己持有 `std::vector<std::shared_ptr<OperatorBase>>`（线性链）或 DAGState（DAG 模式）。

自 2026-11-02（T4a）起，它同时是 **V1 串行定锚实现**：对外契约抽到纯抽象基类 `IInferenceEngine`
（`include/AI/neural_network/inference/i_inference_engine.h`），共享值类型（`Detection` /
`PostProcessConfig` / `InferenceResult` / `PostResult`）也上移到该头；`InferenceEngine` 继承基类并把
全部公共能力标 `override`，**签名语义零变更**。基类另加一个能力查询
`supports_concurrent_predict()`：V1 恒返回 `false`（`TensorRouter` 裸 map 无锁，并发 `predict` 必互踩），
V2 `ParallelInferenceEngine` 覆盖为 `true`（T4a 第 2 子轮已落地，见 [parallel_inference_engine.md](./parallel_inference_engine.md)）。

两种执行模式：

| 模式 | 构建入口 | 前向入口 | 权重 |
|------|---------|---------|------|
| 线性链 | 构造函数 `InferenceEngine(ops)` | forward / forward_batch | save/load 操作 ops_ |
| DAG | build_dag(NetworkConfig) | forward_dag | load 回填 DAG 算子序列 |

统一预测接口（predict / predict_batch / detect）自动识别当前模式，前向完成后经 [post_processor.md](./post_processor.md) 的注册表解码成 InferenceResult。detections 里的坐标是画布系归一化 ltrb，与训练 GT 同口径。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/inference/inference_engine.h"
```

命名空间：`AI::neural_network::inference`。

| 依赖 | 用途 |
|------|------|
| `core/operator.h`、`core/tensor.h`、`core/config.h` | OperatorBase、Tensor、OperatorConfig/NetworkConfig |
| `compute/compute_device.h` | compute::compute_device（CPU / RHI） |
| `common/nms_config.h` | NMSConfig 统一定义 |
| `registry/operator_registry.h` | 线性链构造时按类型名创建算子 |
| `runtime/dag_builder.h` | DAG 构建（cpp 内） |
| `versioning/checkpoint_io.h` | 权重存取（cpp 内） |
| `gpu/gpu_operator.h`、`compute/gpu_path_telemetry.h` | GPU 设备下发与静默回退台账（cpp 内） |
| `inference/post_processor.h` | 解码器注册表（cpp 内） |

⚠️ cpp 中有一条硬性包含顺序：`operator_registry.h` 必须在 `dag_builder.h` 之前包含，否则命名空间冲突。自建翻译单元引用这两个头时保持同样顺序。

## 3. 类型定义

### 3.1 Detection

```cpp
struct Detection {
    float l, t, r, b;   // bbox 左/上/右/下（归一化 0~1，画布系）
    int class_id;        // 类别 ID
    float confidence;    // 置信度分数
};
```

### 3.2 PostProcessConfig

```cpp
struct PostProcessConfig {
    std::string decoder = "none";
    float conf_threshold = 0.25f;
    float iou_threshold = 0.45f;
    int max_detections = 300;
    int top_k = 5;
    int num_classes = 0;
    int reg_max = 16;
    std::vector<size_t> feat_h_list;
    std::vector<size_t> feat_w_list;
    size_t input_h = 0;
    size_t input_w = 0;
    std::string block_order = "cls_first";
    size_t batch_size = 1;
};
```

decoder 取值：none / yolov8_decode / detect_dfl_nms / classify_softmax_topk。检测专用字段一般由 `fill_detect_config` 填充（[post_processor.md §5.2](./post_processor.md)）。`NMSConfig` 通过 using 复用 `AI::neural_network::NMSConfig`。

### 3.3 InferenceResult

| 字段 | 类型 | 含义 |
|------|------|------|
| outputs | std::vector<Tensor> | 原始网络输出（raw） |
| detections | std::vector<std::vector<Detection>> | 按样本分组，detections[i] 是第 i 张图 |
| elapsed_ms | float = 0 | 前向耗时（毫秒） |
| ok | bool = false | 是否成功 |
| error | std::string | 失败信息 |

### 3.4 InferenceEngine::PostResult

| 字段 | 类型 | 含义 |
|------|------|------|
| top_class | int = -1 | 概率最大的索引 |
| confidence | float = 0 | 对应概率 |
| probabilities | std::vector<float> | 全量概率分布 |

## 4. API 参考

### 4.1 构造与析构

```cpp
explicit InferenceEngine(const std::vector<OperatorConfig>& ops);
InferenceEngine();
~InferenceEngine();
// 拷贝与移动全部 delete
```

带参构造逐个 `OperatorRegistry::create(cfg.type)` 并按具体类型 dispatch setup（Dense/Conv2d/BatchNorm/C2f/SPPF/DetectHead 有 setup，Silu/Upsample/Concat 无 setup 直接成功）。默认构造仅供 DAG 模式。析构与默认构造在 cpp 定义，保证 DAGState 完整。

### 4.2 前向

```cpp
mylib::result<Tensor> forward(const Tensor& input);
mylib::result<std::vector<Tensor>> forward_batch(const std::vector<Tensor>& inputs);
mylib::result<std::vector<Tensor>> forward_dag(const std::vector<Tensor>& inputs);
```

| 方法 | 行为 |
|------|------|
| forward | 线性链逐算子串联，input 为 [C,H,W] 或 [features] |
| forward_batch | 逐样本 forward，任一样本失败即整体失败 |
| forward_dag | DAG 拓扑执行，收集 detect_head 输出（无则收集叶节点输出） |

### 4.3 后处理与预测

```cpp
mylib::result<PostResult> postprocess(const Tensor& output);
void set_postprocess_config(const PostProcessConfig& config);
const PostProcessConfig& postprocess_config() const;
mylib::result<InferenceResult> predict(const Tensor& input);
mylib::result<InferenceResult> predict_batch(const std::vector<Tensor>& inputs);
mylib::result<std::vector<Detection>> detect(
    const std::vector<Tensor>& inputs,
    const NMSConfig& nms_cfg);
```

| 方法 | 行为 |
|------|------|
| postprocess | 拉平 output 做 softmax，取最大索引与置信度 |
| predict | 前向 → 解码（用 post_config_）→ InferenceResult |
| predict_batch | 批量前向 → 解码 |
| detect | 便捷检测：yolov8_decode + fill_detect_config，返回扁平化检测列表 |

### 4.4 权重、设备与状态

```cpp
mylib::result<void> save(const std::string& path) const;
mylib::result<void> load(const std::string& path);
const std::vector<std::shared_ptr<OperatorBase>>& operators() const;
void set_training(bool training);
void set_device(compute::compute_device d);
compute::compute_device device() const;
mylib::result<void> build_dag(const NetworkConfig& config);
```

| 方法 | 行为 |
|------|------|
| save | CheckpointIO::save(ops_, path)，仅线性链 |
| load | DAG 模式加载进 dag->operators，否则加载进 ops_ |
| operators | 只读访问线性链（DAG 模式为空表） |
| set_training | 级联设置线性链与 DAG 全部算子（BatchNorm 用 running 统计等） |
| set_device / device | 计算设备（CPU / RHI），每次前向下发给 GPU 算子 |
| build_dag | DAGBuilder::build 构建 DAG 并保存配置副本 |
| supports_concurrent_predict | 并发能力声明：V1 恒 `false`（`TensorRouter` 裸 map 无锁）；基类缺省即 `false`，V2 覆盖为 `true`（见 [parallel_inference_engine.md](./parallel_inference_engine.md)） |

## 5. 行为详解

### 5.0 V1 定锚语义（三处强制同步，方案 C1）

`InferenceEngine` 是 V1 的**语义锚点**。方案 C1 允许重构文件结构（加基类、拆内部实现、整理工具函数），
但**三处强制同步的语义位置**必须原样保留——它们决定 V1 的延迟、吞吐与可观测行为：

> **C1 修订（R13，2026-11-03 用户裁定，T4d 落地）**：原「`inference_engine.cpp` 零改动、`num_subtasks` 缺省 0」
> 改为「三锚点 + 输出逐位一致（memcmp）+ 提交/读回次数不变；**允许为算子内并行接线改动 inference_engine.cpp**，
> 仅限接线所需」。T4d 的接线形态与实测见下方 §5.7。
> **三锚点不变（2026-11-05 实测）**：工作副本 vs `git show HEAD:` 逐行核对，总行数 **610 = 610**，
> 下表 7 处 file:line 与内容分毫一致（:293 / :322 / :363 / :373 / :391 / :552 / :600，HEAD = `ec36faef`）。

| # | 强制同步位置 | 代码位置 | 语义（不得改变） |
|---|--------------|----------|------------------|
| 1 | **逐算子 `submit_and_wait`** | `src/AI/neural_network/inference/inference_engine.cpp:249`（`execute_dag_forward_`）的**单线程逐算子 for** `:293`；GPU 路径在 `:322` / `:363` 调 `op->forward_device()` | 每个算子一次 GPU 提交并**同步等待**。V1 不开 `begin_batch`，故 RHI `dispatch()` 保持"立即执行 + submit_and_wait"旧语义（`include/rhi/compute_shader.h:196`，单算子同步在 `:733`）。**不得**改成每帧一次批提交 |
| 2 | **逐次 `get_as_cpu` 读回** | 单依赖 `:373`；多依赖 `:391`（`for (const auto& d : deps)` 每输入读回一次） | 每个消费算子在 CPU 入口各读回一次；**不合并读回**、不改读回发生的层 |
| 3 | **调用线程内解码** | `predict` 的解码在 `:552`；`predict_batch_with_config` 在 `:600` | 解码（DFL / softmax / NMS）发生在**调用 predict 的那条线程**，不在引擎内部线程；**不得移出调用线程**（会破坏运动补偿时序） |

推论（V1 路径上的红线）：

- "每帧一次批提交""合并读回"属于 **V2/T5**（`ParallelInferenceEngine` + DX12 多槽提交；V2 本体见 [parallel_inference_engine.md](./parallel_inference_engine.md)），"解码搬线程"明确**不做**（方案 C1）
  的事，**不得**在 V1 路径上做。
- 基类挂接（`IInferenceEngine`）只抽契约：三处位置、错误文案、输出数值一律不变；因此
  `supports_concurrent_predict()` 对 V1 恒 `false`，`AsyncParallelEngine` 接到 V1 时会把引擎内并发压到 1。
- V1 的回归网：`test_inference`（17 例）、`test_parallel_inference`（**9 例**，含 T4d 新增 T8/T9）、
  `test_async_inference`（**15 例**，含 T4d 新增 T6；改动前为 14 例，2026-11-05 直跑实测 7→9 / 14→15）——既有断言不得放宽。

> 进程退出期偶发 `0xC0000005`（线程池 × 日志析构竞态）是**既有噪声**，与用例内容无关：
> 只看 `[  PASSED  ]` 计数判红绿，退出码不作判据（台账：`docs/compose/plans/2026-10-14-fp16-p4-r3-handoff-prompt.md:52`）。

### 5.1 错误码对照

| 出口 | error_code | message |
|------|-----------|---------|
| forward | not_initialized | "InferenceEngine: 无算子可执行（构建失败或为空）" |
| forward / forward_batch | 透传 | 算子 forward 失败的 error + message |
| build_dag | 透传 | "InferenceEngine::build_dag: " + DAGBuilder 错误 |
| execute_dag_forward_ | not_initialized | "InferenceEngine::execute_dag_forward_: DAG 未构建（请先调用 build_dag）" |
| execute_dag_forward_ | invalid_argument | "输入数量(N)与 source 算子数量(M)不匹配" |
| execute_dag_forward_ | 透传 | "算子 [name] forward 失败: ..." / "forward_multi 失败: ..." |
| predict / predict_batch / detect | 透传 | 前向失败的 error + message |

postprocess 与 save/load 的错误码分别见各算子与 CheckpointIO 文档，本层只透传。

### 5.2 线性链构造与前向

构造函数对 create 或 setup 失败的算子静默跳过（continue），不报错。后果是 ops_ 可能比配置少几个算子，甚至为空；为空时 forward 报 not_initialized。需要严格构建校验的场景应在外部核对 `operators().size()` 与配置数量。

forward 每次调用先把 device() 下发给所有 GpuOperator（dynamic_cast），再逐算子执行。GPU 路径（device==RHI 且算子支持 GPU）：`forward_device` 成功且输出带 GPU 数据时尝试读回，形状以 GPU 输出为准重建 Tensor；读回失败或输出无 shape 且 size 与输入不一致时记入回退台账（`diagnostics::note_gpu_fallback`）并落到 CPU forward。CPU forward 失败即整体失败。

### 5.3 DAG 执行

`execute_dag_forward_` 流程：

1. 清空 router，下发计算设备；
2. 找 source 算子（无入边），校验 inputs 数量与 source 数量一致，按拓扑序存入 router；
3. 每个算子收集入边依赖，按 input_index 升序排（-1 排最后）；
4. 无依赖（source）：取 router 中同名输入，GPU 路径成功则 `store_compute` 保留 GPU 数据供下游零传输共享，否则 CPU forward 后 store；
5. 单依赖：优先 GPU（前层有 GPU 就零拷贝共享，否则本层自上传），失败回退 CPU（前层是 GPU 时 `get_as_cpu` 自动下载）；
6. 多依赖：DetectHead 与 Concat 走 forward_multi，其余多输入算子只取第一个输入做 forward。

⚠️ 第 6 条里"其他多输入算子只用第一个输入"是静默降级，自定义多输入算子要么是 DetectHead/Concat 类型，要么自行保证单输入语义。

forward_dag 执行完成后优先收集全部 detect_head 输出；没有 detect_head 时收集叶节点（无出边）输出。

### 5.4 统一预测与解码

predict / predict_batch / detect 都走「计时（仅前向）→ 按模式前向 → `PostProcessorRegistry` 创建解码器 → decode → 填 detections」这条链。收敛关系按代码实测（2026-11-05，`inference_engine.cpp`）：**predict_batch**（`:562-566`）与 **detect**（`:494`）转调 `predict_batch_with_config`（`:569` 起）；**predict 单样本**（`:516` 起）**自己**完成 DAG/线性两分支前向与解码（解码在 `:549-557`），不经 `predict_batch_with_config`。

| 细节 | 行为 |
|------|------|
| elapsed_ms | 只统计前向，不含解码 |
| decoder="none" | 跳过解码，detections 空 |
| 解码器创建或 decode 失败 | 静默忽略，detections 空但 result.ok=true ⚠️ |
| predict（单样本） | DAG 模式包成单元素列表走 forward_dag，线性链走 forward |
| detect | NMSConfig 的 conf/iou/max_detections 映射到 PostProcessConfig，fill_detect_config 用 router 取特征图元数据 |

⚠️ detect 把多样本结果扁平化成一个 vector 返回，样本边界丢失。批量推理要保留样本分组时用 predict_batch。

### 5.5 权重与训练态

save 只面向线性链（DAG 模式 ops_ 为空，直接 save 会写出空算子列表，DAG 存盘请用 CheckpointIO::save 传 DAG 算子序列）。load 两种模式都能用，优先 DAG。set_training 级联到两组算子，推理态（false）让 BatchNorm 走 running 统计、融合算子走推理分支。

### 5.6 postprocess 的语义边界

postprocess 把整个 Tensor 拉平当一维类别概率做 softmax。对分类输出（[N] 或 [1,N]）语义正确；对检测特征图也会整体拉平，源码注释注明"本轮以可跑通为准"。⚠️ 检测输出请走 detect/predict + 检测解码器，不要用 postprocess。空张量返回 top_class=-1、confidence=0 且 success。

### 5.7 V1 缺省吃算子内并行（T4d / R13，2026-11-05）

R13-(1)：V1 生产路径**缺省**开启算子内并行，宽度由 T4c 决策器裁剪。以下 file:line 均为 2026-11-05 质量轮逐行打开核对（HEAD `ec36faef1fedaa5c0625e929b17f2faba2272c06`）。

#### 接线形态（`inference_engine.cpp` 仅 2 hunk，6+/6−，总行数 610→610）

| 位置 | 内容 |
|------|------|
| `:27` | `#include "AI/neural_network/core/gemm.h"`（`core::intraop_subtask_scope`） |
| `:28` | `#include <thread>`（`std::thread::hardware_concurrency()` 宽度上限） |
| `:517`（predict 入口，函数起于 `:516`） | `const core::intraop_subtask_scope v1_hint(static_cast<int>(std::thread::hardware_concurrency()));`，行尾注明 T4d/R13-(1) |

hunk1 是 include 块（两条既有独立注释行内化为行尾注释，腾 2 行，行号零漂移），hunk2 是 predict 入口注释行→hint 行（原注释内移到 `:518` t0 行尾，净 +0 行）。`execute_dag_forward_`（`:249` 起）与 `predict_batch_with_config`（`:569` 起）**零 diff**；两个测试文件纯新增（+116 / +170，0 删除，既有 ASSERT 一行未动）。

#### 作用域与行为边界

- 覆盖：predict 全程 `:516-560` —— DAG 分支 `:521-532`、线性分支 `:533-544`、调用线程内解码 `:549-557` 均在作用域内。
- 析构恢复：`src/AI/neural_network/core/gemm.cpp:190-196`（ctor 存 `prev_`、dtor 写回），提示是线程局部 `gemm.cpp:159`。
- `hw==0`（或 1）⇒ `gemm.cpp:191` `(n > 1) ? n : 0` ⇒ **hint=0，等价改动前行为**。
- 范围边界（如实声明）：`predict_batch`（`:562`）、`predict_batch_with_config`（`:569`）、`detect`（`:494` 转调）**不在**该作用域内——R13 只点名 predict 路径，其余路径仍为 hint=0 旧行为。
- 宽度裁剪在决策器：算子仅在 `hint>1` 时询问（`conv2d_operator.cpp:347-359`），`decide_intraop`（`core/intraop_scheduler.cpp:477` 起）依次按负载（`:509-528`）、规模/每块最少工作量（`:530-558`）、单线程探针与实测加速比闸门（`:560-586`）裁剪；池任务上下文走**名义宽度**分支（`intraop_scheduler.cpp:498-507`，判据 `nominal_width_context` `:256-260`）。

#### 执行载体实测（bench 两臂，2026-11-05 日志）

bench 两臂均经 `AsyncParallelEngine`（`bench_inference_v1v2.cpp:989`、`:1033`）。V1 `supports_concurrent_predict()==false`（`inference_engine.h:114`）⇒ `dedicated_driver_==false`（`async_parallel_engine.cpp:42-43`）⇒ 帧在**池任务**内执行（`async_parallel_engine.cpp:160-163`）；V2 声明双 true（`parallel_inference_engine.h:140/:143`）⇒ 专用帧线程（日志 `<AsyncParallelEngine> 引擎要求非池驱动线程…`，打印点 `async_parallel_engine.cpp:44-48`；两段日志中该行只出现在 V2 轮次前，V1 轮次前无）。

#### 同步 / 异步两路径实测（2026-11-05 直跑，ASCII CWD=build）

| 用例 | 位置 | 实测原文（2026-11-05，两次运行） |
|------|------|----------------------------------|
| T8 同步 V1 predict @320 | `tests/ai/neural_network/test_parallel_inference.cpp:949` | `decisions=6 parallel_calls=4 rejected=2 degraded=0 peak_blocks=23 op_parallel=4 op_fallback_in_pool=0`（两次 parallel_calls 均 4，peak_blocks 23/25） |
| T6 异步 worker @320 | `tests/ai/neural_network/test_async_inference.cpp:505`（worker `async_inference_engine.cpp:154`） | 首跑 `parallel_calls=1 rejected=5 … in_pool_reject=0 peak_blocks=32 op_parallel=1`，重跑 `parallel_calls=5 rejected=1 … in_pool_reject=0 peak_blocks=32 op_parallel=5` |
| T9 逐位对拍 @320 | `test_parallel_inference.cpp:997` | 两次 `memcmp_fail=0 elems=204800 max_abs_diff=0.000` |

- `parallel_calls>0`（R13 同步+异步两路径都吃到）与 `in_pool_reject=0`（R13-(4)：worker 是专用线程非池任务，无内联退化）**成立**；计数存在运行间波动（实现轮 11-04 记 T8=5、T6=5，本轮 T8=4/4、T6=1/5），以 `>0` 判据不影响结论。
- 改动前基线（同日 `qr_prechange_*.log`，HEAD 状态二进制）：`[PASSED] 7 / 14`，无 T8/T6/T9 行；改动后 `[PASSED] 9 / 15`。ctest 8 目标精确锚定两次均 100%（18:43:15 与 19:06:29）。

#### @160 两段式硬门实测（R13-(5)，2026-11-05 干净窗口）

命令两段完全相同：`bench_inference_v1v2 --graphs official --tiers real,latency --input-hw 160`（ASCII CWD=build，未加 `--assert`）。负载 = `Get-Counter '\Processor(_Total)\% Processor Time'` 1s×5 采样（前后各一组）；两段采样窗口内 **无** cmake/MSBuild/bench_thread_pool 等用户重型进程。

| 段 | 状态 | 窗口（2026-11-05） | 负载（前→后，%） | real V1 中位吞吐 | real V1 frame_p50 | latency V1 中位吞吐 | latency V1 frame_p50 |
|----|------|--------------------|------------------|------------------|-------------------|---------------------|----------------------|
| seg1 | 改动前（HEAD） | 18:50:35–18:55:45（310s） | 4.3/1.9/6.2/28.4/8.3 → 2.6/1.0/2.9/10.2/5.4 | **6.94**（6.71 6.95 6.94） | 145.770 ms | **6.96**（6.85 6.96 6.97） | 145.751 ms |
| seg2 | 改动后（工作副本） | 18:59:16–19:04:23（307s） | 3.0/6.1/2.3/4.8/4.3 → 7.5/5.0/4.0/1.7/1.8 | **6.96**（6.83 6.96 6.96） | 145.728 ms | **6.94**（6.94 6.94 6.94） | 145.822 ms |

**seg2/seg1 比值**：real V1 吞吐 **1.0029（+0.29%）**、frame_p50 **0.9997（−0.03%）**；latency V1 吞吐 **0.9971（−0.29%）**、frame_p50 **1.0005（+0.05%）**。对照 V2：real 中位 20.84→21.12（+1.34%，seg1 第 3 轮 17.43 为离群）、latency 7.19→7.17（−0.28%）。段内轮间抖动 seg1 ±1.8% / seg2 ±0.9%。**全部 |Δ| ≤1.4% < ±2% 噪声带 ⇒ 硬门「@160 real 档 V1 读数实测不变」通过。**

> **R12 声明**：上表只在 2026-11-05 18:50–19:04、负载 ≤8.3%（单点 28.4%）窗口内有效。2026-11-04 实现轮窗口（seg1 7.03 → seg2 5.25 fps，−25.3%，与 runtime 基线标定进程重叠）**仅作参照，不与本窗口相减**；本干净窗口未复现该跌落。

#### 真实图一致性（C3 ≤1e-5 逐指标口径，裁决②）

| 指标 | seg1（HEAD，2026-11-05） | seg2（改动后，2026-11-05） | 11-04 窗口（参照） | 判定 |
|------|--------------------------|----------------------------|--------------------|------|
| shapes_equal / boxes_equal | 1 / 1 | 1 / 1 | 1 / 1 | **过**（框集合一致，全部窗口成立） |
| box_max_coord_diff | 9.593e-08 | 0.000e+00 | 1.192e-07 / 1.788e-07 | **过**（均 ≤1e-5） |
| output_max_abs_diff | **1.717e-05 > 1e-5** | 0.000e+00 | **1.907e-05 / 2.289e-05 均 >1e-5** | **seg1 不过（HEAD 既有基线即超阈）**；seg2 过；该指标跨窗口不稳定 |

原文（`build/T4d_sampling/qr_seg1_official_160.log` / `qr_seg2_official_160.log`）：
`[BENCH-PARITY] graph=official ran=1 conf_threshold=0.010 output_max_abs_diff=1.717e-05 elems=75600 shapes_equal=1 boxes_equal=1 box_max_coord_diff=9.593e-08 boxes_v1=2 boxes_v2=2`（seg1）；seg2 同行 `output_max_abs_diff=0.000e+00 … box_max_coord_diff=0.000e+00`。实现轮称「均在 C3 内」在 11-04 数字上**算术不成立**（1.907e-05、2.289e-05 均大于 1e-5）；按裁决②如实登记为「HEAD 既有 + 跨窗口不稳」，不改口径。

#### runtime 基线说明

本节全部数据采自 HEAD `ec36faef`（已含 runtime 线程池**全大核位图定向投递**改造 `98a5c65c` 与文档同步 `ec36faef`）。线程池口径按 `docs/开发手册/runtime/03_api_thread_pool.md`（只读）：无参 `init()` 核心线程 = `logical_thread_count()`（本机 32）、亲和性开启、三层定向投递；`in_pool_task()` 在 worker 执行任务期间为 true，消费方据此在池任务内强制串行回退（该手册「任务提交」段）。抽查该手册与 `src/runtime/thread_pool.cpp` 一致（`:95` `default_core_threads` 转 `logical_thread_count()`、`:606` 超限夹紧、`:343/:602` 两条异常文案），**未发现矛盾**；runtime 手册属用户领地，本任务只读不改。


## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 线性链：加载权重并预测

```cpp
#include "AI/neural_network/inference/inference_engine.h"

#include <cstdio>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::inference;

int classify(const std::vector<OperatorConfig>& ops,
             const Tensor& input) {
    InferenceEngine engine(ops);
    engine.set_training(false);
    auto loaded = engine.load("weights.json");
    if (!loaded.ok()) return -1;

    PostProcessConfig cfg;
    cfg.decoder = "classify_softmax_topk";
    cfg.top_k = 5;
    engine.set_postprocess_config(cfg);

    auto res = engine.predict(input);
    if (!res.ok() || res.value().detections.empty()) return -1;
    // 分类解码器把 top-k 放进 detections[0]，class_id 即类别索引
    return res.value().detections[0].empty()
        ? -1 : res.value().detections[0][0].class_id;
}
```

### 6.2 DAG：检测前向 + NMS

```cpp
#include "AI/neural_network/inference/inference_engine.h"

using namespace AI::neural_network;
using namespace AI::neural_network::inference;

std::vector<Detection> run_dag(const NetworkConfig& net,
                               const std::vector<Tensor>& inputs) {
    InferenceEngine engine;
    if (!engine.build_dag(net).ok()) return {};
    engine.set_training(false);
    engine.set_device(compute::compute_device::CPU);

    NMSConfig nms;  // 字段见 common/nms_config.h
    nms.conf_threshold = 0.25f;
    nms.iou_threshold = 0.45f;
    nms.max_detections = 300;

    auto dets = engine.detect(inputs, nms);
    return dets.ok() ? std::move(dets.value()) : std::vector<Detection>{};
}
```

## 7. 常见问题

**Q：为什么 forward 报 "无算子可执行"？**
A：线性链构造时算子逐个 create+setup，失败的会被静默跳过。全部失败或配置为空就得到空链。核对 OperatorConfig::type 是否都在 OperatorRegistry 注册、setup 参数是否合法。

**Q：predict 返回 ok 但 detections 是空的，为什么？**
A：三种可能：decoder 是 "none"、解码器类型名没注册、或解码失败被静默忽略。先用 `PostProcessorRegistry::instance().is_registered(cfg.decoder)` 排查，再确认 PostProcessConfig 的 num_classes/reg_max/特征图尺寸已填充。

**Q：DAG 模式怎么保存权重？**
A：不要用 InferenceEngine::save（它只看线性链 ops_，DAG 模式下是空的），直接调 CheckpointIO::save 传 DAG 的算子序列。load 没有这个问题，会自动识别 DAG。

**Q：GPU 路径失败会不会崩？**
A：不会。forward_device 失败或读回失败都回退 CPU forward，并写入回退台账（诊断接口）便于排查静默降级。

**Q：elapsed_ms 包含解码时间吗？**
A：不包含，只统计前向。NMS、DFL 解码的开销要另计。

**Q：detect 和 predict_batch 返回结构不一样？**
A：detect 为了兼容旧接口把所有样本的检测扁平成一个列表，predict_batch 保留 detections[i] 的样本分组。批量场景要区分样本时用 predict_batch。
