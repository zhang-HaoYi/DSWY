# infer_rev（推理版本选型与工厂）

> **模块文件**：`include/AI/neural_network/inference/infer_rev.h`（枚举）、`src/AI/neural_network/inference/inference_factory.{h,cpp}`（工厂）、`include/AI/neural_network/inference/i_inference_engine.h`（V1/V2 共同契约）
> **职责**：表达「V1 串行定锚 / V2 并行」的版本选型，并提供**唯一**构造入口 `create_inference_engine()`。
> **相关手册**：[inference_engine.md](./inference_engine.md)（V1 定锚语义）、[async_parallel_engine.md](./async_parallel_engine.md)（多帧在途异步外壳）
> **日期**：2026-11-02（T4a 第 1 子轮立骨架；**第 2 子轮 V2 已转正**为 `ParallelInferenceEngine`）

## 目录

- [1. 口径（方案 C2）](#1-口径方案-c2)
- [2. API 参考](#2-api-参考)
- [3. 缺省 V1 的自证](#3-缺省-v1-的自证)
- [4. V2 出口（第 2 子轮起已转正）](#4-v2-出口第-2-子轮起已转正)
- [5. 自证命令（C2 落地检查）](#5-自证命令c2-落地检查)
- [6. 已完成与遗留](#6-已完成与遗留)

## 1. 口径（方案 C2）

| 规则 | 说明 |
|------|------|
| rev 只经**引擎初始化参数**传入 | 即 `create_inference_engine(InferRev)` 的形参；不写入 `NetworkConfig`、不写配置文件、不做 CMake 宏 |
| 无编译期开关 | 全仓不得出现 `MYLIB_AI_INFER_REV` 之类的宏；rev 不能吃 config |
| **缺省 V1** | 不显式指定 rev 时得到 `InferenceEngine`（V1 串行定锚），投产行为不变 |
| V2 必须显式指定 | `InferRev::V2` 必须写出来；不允许"看到某个配置就自动切 V2" |
| 不做静默退化 | V2 请求在不可用时必须给出**明确错误**；"V2 悄悄退化成 V1"是 GL 后端的语义（T6），不是 CPU |

配置文件只决定**算子种类与接线**；rev 是引擎的初始化参数，两者正交。

## 2. API 参考

```cpp
#include "AI/neural_network/inference/infer_rev.h"
// 工厂头在 src/AI/neural_network/inference/inference_factory.h（内部头，消费方编译时需把 src 加入包含路径）
```

| 接口 | 位置 | 说明 |
|------|------|------|
| `enum class InferRev { V1, V2 };` | `include/AI/neural_network/inference/infer_rev.h:17-20` | V1 = 串行定锚；V2 = 单引擎内并行（第 2 子轮已落地） |
| `constexpr const char* infer_rev_name(InferRev)` | `infer_rev.h:23-29` | 版本名（`"V1"` / `"V2"`），日志与错误文案用 |
| `std::unique_ptr<IInferenceEngine> create_inference_engine(InferRev rev = InferRev::V1)` | 声明 `src/AI/neural_network/inference/inference_factory.h:28`；实现 `inference_factory.cpp:19-37` | 唯一构造入口；**缺省参数必须是 V1** |
| `bool is_inference_rev_available(InferRev) noexcept` | `inference_factory.h:32`；实现 `inference_factory.cpp:11-17` | 构造前的能力判断：V1 = `true`，V2 = `true`（第 2 子轮转正） |

V1 分支返回 `std::make_unique<InferenceEngine>()`（`inference_factory.cpp:21-23`）：**默认构造 = DAG 模式**，
调用方随后自行 `build_dag(config)` → `load(path)` → `set_training(false)` → `set_device(...)` →
`set_postprocess_config(...)`（与 `examples/yolov8_demo/run_yolov8.cpp` 的既有装配顺序一致）。

## 3. 缺省 V1 的自证

| 证据 | 位置 |
|------|------|
| 工厂声明带缺省实参 `= InferRev::V1` | `src/AI/neural_network/inference/inference_factory.h:28` |
| `create_inference_engine()`（不写 rev）返回非空 V1 引擎 | `tests/ai/neural_network/test_async_parallel.cpp:274-280` |
| V1 引擎经接口指针可用、且自报"不支持并发 predict" | 同上 `:278-280`；`inference_engine.h` 的 `supports_concurrent_predict()` 返回 `false` |
| 用例名 | `async_parallel_fixture.infer_rev_factory_default_v1_and_v2_available` |

## 4. V2 出口（第 2 子轮起已转正）

T4a 第 2 子轮起 `InferRev::V2` 分支**构造 `ParallelInferenceEngine`**（`inference_factory.cpp:25-31`），
`is_inference_rev_available(InferRev::V2)` 返回 `true`（`:15`）。调用方装配顺序与 V1 完全相同：
`build_dag(config)` → `load(path)` → `set_training(false)` → `set_device(...)` → `set_postprocess_config(...)`。

V2 引擎的两项能力声明（`AsyncParallelEngine` 据此决定并发上限与执行载体）：

| 声明 | 值 | 影响 |
|------|----|------|
| `supports_concurrent_predict()` | `true` | 引擎内并发上限 = `AsyncParallelEngine::max_inflight`（不再被压到 1） |
| `requires_dedicated_driver_thread()` | `true` | `AsyncParallelEngine` 改用**专用帧线程**执行 predict（帧内 inter-op 需在非池线程上提交并等待，见 [async_parallel_engine.md](./async_parallel_engine.md) §2、[parallel_inference_engine.md](./parallel_inference_engine.md) §3.2） |

未知 `InferRev` 取值仍返回 `nullptr` 并打错误（`inference_factory.cpp:33-36`）——**不静默退化**。
V1 的构造与装配路径零变化。

## 5. 自证命令（C2 落地检查）

```powershell
# 1) 全仓无编译期 rev 宏
rg "MYLIB_AI_INFER_REV"            # 命中仅 infer_rev.h:5 的"禁止出现"注释
# 2) 配置侧无 rev 键（NetworkConfig / 配置解析器 / JSON 预设）
rg "rev" include/AI/neural_network/core/config.h src/AI/neural_network/config   # 无命中
rg '"(infer_)?rev"\s*:' -g "*.json"                                            # 无命中
# 3) CMake 无 rev 开关
rg "infer_rev|INFER_REV" -g "CMakeLists.txt"                                    # 无命中
# 4) rev 只出现在推理 API / 工厂 / 测试
rg "InferRev|infer_rev|create_inference_engine"
```

## 6. 已完成与遗留

- [x] `InferRev::V2` → `ParallelInferenceEngine`；`is_inference_rev_available(InferRev::V2)==true`；
- [x] V2 覆盖 `supports_concurrent_predict()==true` 与 `requires_dedicated_driver_thread()==true`；
- [x] V1/V2 对拍用例（`tests/ai/neural_network/test_parallel_inference.cpp`，实测输出逐位一致）；
- [x] `bench_inference_v1v2` 基准目标（两臂 × 两档节奏 + 适配器/驱动/并行度打印）；
- [ ] 完整性能验收（真实档 3 帧在途吞吐 ≥2.5×、单帧延迟不劣于 V1）留**最终质量轮**；
      真实模型档实测：office@160 real 档 2.883×（official 2.878×、synthetic 对照 2.353×、
      office@640 诊断 2.486×），单帧延迟档 e2e p50 比 1.042 FAIL
      （`--intraop 1` 复测 e2e p50 比 0.998 / 吞吐比 1.001）；
      读数、`v2_interop=0` 与机器状态敏感性见
      [parallel_inference_engine.md](./parallel_inference_engine.md) §7.4；
- [ ] RHI（DX12）下 V2 仍是帧级串行，多槽批提交属 T5。
