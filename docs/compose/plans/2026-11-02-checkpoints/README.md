# 2026-11-02 检查点归档索引

**为什么在这里**：流程规定的检查点写在 `{系统临时目录}/dsh-checkpoints/`，但 `%TEMP%` 会在会话交接时被系统清理。本目录是**持久归档**，内容与 `%TEMP%\dsh-checkpoints\` 中的同名文件逐字节相同（2026-11-02 收工前复制）。

**入库口径**：`docs/compose/plans/**` 按项目惯例**不入库**，本目录同样不提交；它只作为下一会话的本地交接资料。

## 阅读顺序（下一会话接手 T4c / T5 时）

1. 先读方案：`../2026-11-01-infer-v1v2-parallel-and-onnx-protocol.md`（尤其 §1 C1–C12、§6 T4b/T5、§9 的 R7–R12）
2. 再读交接词：`../2026-11-02-infer-v1v2-t4c-t5-handoff-prompt.md`
3. 需要细节时按下表取本目录的检查点

## 索引

### T0a · 官方 onnx 直读回退（提交 `8ed44e81`）

| 文件 | 轮次 | 内容 |
|---|---|---|
| `T0a-onnx-fallback-实现轮.md` | 实现轮（上一会话） | 源码改动落盘，**未构建/未测试/未提交**（当时被 Low IL 权限阻断） |
| `T0a-T0a-onnx-fallback-build-实现轮.md` | 实现轮（子代理） | build 工具构建 4 目标 + 三隐患 file:line 复核 + 在位场景三测试实测 |
| `T0a-onnx-fallback-done-实现轮.md` | 实现轮（父会话收尾） | 兼收 T0a/T0b：构建证据、测试数字、提交、垃圾清理 |

### T0b · 资产缺失 SKIP_RETURN_CODE（提交 `aa37e587`）

| 文件 | 轮次 | 内容 |
|---|---|---|
| `T0b-asset-skip-实现轮.md` | 实现轮（上一会话） | 源码落盘 + 基线数字，未构建未提交 |
| `T0b-T0b-asset-skip-build-实现轮.md` | 实现轮（子代理） | 构建 + 三测试在位实测 + ctest 试跑 |
| `T0b-asset-skip-done-实现轮.md` | 实现轮（父会话收尾） | 在位/缺失/严格三场景 + 资产哈希恢复证据 + 提交 |
| `T0a-T0a-T0b-quality-质量轮.md` | 质量轮 | T0a+T0b 合并只读复算，**通过**（8 个禁区零命中、数字全一致） |

### T4a · V1 定锚 + V2 引擎 + 异步在途层 + 基准（提交 `138923de`）

| 文件 | 轮次 | 内容 |
|---|---|---|
| `T4a-v2-core-p1-实现轮.md` | 实现轮 p1 | `IInferenceEngine` 抽象、V1 挂基类、`InferRev`+工厂、`AsyncParallelEngine`、`test_async_parallel` |
| `T4a-v2-core-p2-实现轮.md` | 实现轮 p2 | `ParallelInferenceEngine` 本体、每帧独立路由、算子守卫+句柄交接、`num_subtasks`/`gemm_mt`、`test_parallel_inference`、基准 |
| `T4a-v2-core-perf-real-修复轮.md` | 修复轮 | 改用真实 yolov8n 补测：2.883×/2.878×、单帧 1.042、轮内预热消除冷启动伪趋势 |
| `T4a-v2-core-quality-质量轮.md` | 质量轮 | **未通过**：帧内 inter-op 写同一帧 `TensorRouter` 无锁（UB）+ 文档 6 处漂移 |
| `T4a-v2-core-race-fix-修复轮.md` | 修复轮 | 每帧 `router_m` 互斥、锁序、t7 多分支并发压力用例、文档订正 |
| `T4a-v2-core-race-review-修复审查轮.md` | 修复审查轮 | **闭环**：13 处 router 访问逐处核对、锁序一致、提交 27 路径正确 |

### T4b · 算子内多线程内核（提交 `911b6717` + 文档 `94797481`）

| 文件 | 轮次 | 内容 |
|---|---|---|
| `T4b-intraop-kernels-实现轮.md` | 实现轮 | `intraop_parallel` 块执行器、conv2d/pooling/concat 内核、118 次逐位对拍、intraop 成对基准 |
| `T4b-intraop-quality-质量轮.md` | 质量轮 | 代码零缺陷、**仅文档不通过**；@160 退步按 R9 接受；T4c 备查结论 |
| `T4b-intraop-doc-fix-修复轮.md` | 修复轮 | 4 个 md：行号订正、R12 口径、待 T4c 标注、pooling 区间收敛 |
| `T4b-intraop-doc-review-修复审查轮.md` | 修复审查轮 | **闭环**：行号实测复核、R12 三项齐备、T4c 标注齐备、计数自洽 |

## 关键数字速查（下一会话最可能要用）

- **V2 加速比**（真实 yolov8n、在途 3、200 帧×3 轮、2026-11-02 21:34 采样、机器负载低）：office@160 **2.883×**、official@160（T3 识别器主档）**2.878×**、合成@96 2.353×、@640 诊断 2.486×
- **单帧延迟**（在途 1，@160）：e2e p50 比 **1.042**（V2 慢 4.2%）；`--intraop 1` 复测 1.001
- **T4b 算子内并行成对**（同进程交替）：@160 1.059/1.027/1.044（**退步**）、@320 0.989/0.990、@640 0.950、合成 0.565
- **一致性**：V1/V2 raw 输出 `0.000e+00`（75,600 / 1,209,600 元素逐位相同）；算子内并行 118 次对拍逐位一致
- **CPU 绝对性能**：@640 ≈2637ms/帧、@320 651ms、@160 167ms（CPU 提速另行排期，R9）
- **静态阈值**（T4c 要取代的）：`conv2d_operator.cpp:116` 256 列、`pooling_operator.cpp:650` 2048 元素、`concat_operator.cpp:55` 16384 元素
