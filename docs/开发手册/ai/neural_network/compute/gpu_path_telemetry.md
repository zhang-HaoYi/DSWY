# gpu_path_telemetry

> 模块文件：声明 `include/AI/neural_network/compute/gpu_path_telemetry.h` ＋ 实现 `src/AI/neural_network/compute/gpu_path_telemetry.cpp`
> 职责：GPU 路径遥测。把“静默回退 CPU”可见化，并统计常驻路径命中、传输字节、违规批内 IO、拆批、分段耗时等观测计数。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[compute_context.md](./compute_context.md)、[../core/operator.md](../core/operator.md)、[../training/dag_trainer.md](../training/dag_trainer.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

GPU 链路的安全策略是任一步失败就整体回退 CPU，但回退点原先没有告警，出现“GPU 占用约 0 却看不出原因”的盲区。本模块按 (算子, 回退类别) 去重记录回退，并提供计数接口给测试做硬门禁。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../core/operator.md](../core/operator.md) | `forward_multi_device` 默认实现下载 GPU 输入前记一条回退 |
| [../training/dag_trainer.md](../training/dag_trainer.md) | 反向循环记录 GPU 常驻反向尝试、终端读、拆批 |
| [compute_context.md](./compute_context.md) | 上/下载字节、批内 flush 的计数来源 |

设计要点：

1. 纯观测：不影响控制流与返回语义，调用点均在分支内部且不使用返回值。
2. 抗日志洪泛：每 (算子, 类别) 首次以 `_war` 打印一条，之后静默累计；计数每越过 2 的幂再提示一条。
3. 线程安全：内部单锁；站点标签用线程局部 RAII 作用域。
4. 测试可读：`gpu_fallback_count*`、`gpu_resident_backward_*` 等计数用于断言“新路径被走到”与“回退到 CPU”的区分。
5. 证据复用（T4）：每个 (算子, 类别) 首次出现时复用 `debug::stack_trace` 捕获一次发生点栈，随首次告警打印并存入 `gpu_fallback_entry.stack`；`gpu_fallback_stack(op, category)` 供取证与断言。后续计数不再捕获，热路径零额外栈开销。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/compute/gpu_path_telemetry.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<chrono>` `<cstdint>` `<map>` `<string>` `<vector>` | 标准库 | 计时、计数、分桶快照 |
| `message/message.h` | 库内模块（实现文件） | `print(MES::_war/_err, ...)` 日志 |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |
| `debug/stacktrace.hpp` ＋ `mylib_debug` | 库内模块（实现文件） | T4 发生点栈捕获；AI 库 DEPENDS 已登记 `debug` |

## 3. 类型定义

命名空间 `AI::neural_network::diagnostics`。

### 3.1 `struct gpu_fallback_entry`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `op` | `std::string` | 空 | 算子类型或框架层标签（如 `"DAGTrainer"`、`"InferenceEngine"`） |
| `category` | `std::string` | 空 | 回退类别，稳定字符串；去重键为 `(op, category)` |
| `detail` | `std::string` | 空 | 该类首次出现时的具体消息，仅供打印，不参与去重键 |
| `count` | `uint64_t` | `0` | 该组合累计回退次数 |

### 3.2 `struct gpu_observation`

`gpu_observation_snapshot()` 的返回结构，字段全为计数（默认 0）：

| 字段 | 说明 |
|---|---|
| `flush_count` | 批内 `flush_batch_if_active` 实际触发次数 |
| `bytes_up` / `bytes_down` | 成功上/下载字节累计，口径 `GpuTensor::size_bytes()` |
| `weight_reupload_count` / `weight_reupload_bytes` | 权重真上传次数与字节（版本缓存命中不计，字节是 `bytes_up` 子集） |
| `batch_io_count` | `download + weight_upload + upload` 合计 |
| `batch_io_download` / `batch_io_weight_upload` / `batch_io_upload` | 按 kind 分项 |
| `terminal_dl_ok` | 批外合法终端预测读次数 |
| `terminal_dl_mid_batch` | 批内违规终端读次数，目标恒 0 |
| `batch_io_dl_sites` / `batch_io_up_sites` | 批内 download / upload 按 site 分桶 |
| `prologue_upload_count` / `prologue_upload_bytes` | Prologue 批量上传窗口内次数与字节 |
| `batch_split_count` / `batch_split_sites` | 为 CPU 边界关批的拆批次数与 site 分桶 |
| `multi_download_count` / `multi_download_bytes` | 批外多缓冲合并读回（Detect 三图等）次数与字节 |
| `fence_wait_count` | DX12/gl 批尾等待次数；`fence_wait_batch_tail` / `fence_wait_transfer` / `fence_wait_other` 为分项 |
| `desc_cache_clear` / `desc_cache_keep` | 描述符缓存批尾 clear/keep 计数 |
| `segment_ms` | 分段墙钟毫秒累计，键见 §4.8 |

> `fence_wait_*` 与 `desc_cache_*` 字段在快照中透出，但本头未声明写入接口，写入方在 dispatcher 侧（字段填充入口待确认）。

## 4. API 参考

### 4.1 回退台账

```cpp
void note_gpu_fallback(const char* op, const std::string& category,
                       const std::string& detail = std::string());
uint64_t gpu_fallback_count(const char* op, const std::string& category);
uint64_t gpu_fallback_count_for_op(const char* op);
uint64_t gpu_fallback_total();
std::vector<gpu_fallback_entry> gpu_fallback_snapshot();
```

| API | 语义 |
|---|---|
| `note_gpu_fallback` | 记一次 GPU→CPU 回退，`detail` 随首次打印输出 |
| `gpu_fallback_count` | 指定 `(op, category)` 累计次数，无记录返回 0 |
| `gpu_fallback_count_for_op` | 指定算子全部类别合计 |
| `gpu_fallback_total` | 全进程合计 |
| `gpu_fallback_snapshot` | 台账快照，按 `(op, category)` 字典序 |

### 4.2 GPU 常驻反向

```cpp
void note_gpu_resident_backward(const char* op, bool ok);
uint64_t gpu_resident_backward_attempts(const char* op = nullptr);
uint64_t gpu_resident_backward_successes(const char* op = nullptr);
```

`op == nullptr` 表示全算子合计。`ok` 为 `backward_gpu_tensor` 是否成功。

### 4.3 传输与权重上传（T-P0）

```cpp
void note_batch_flush();
void note_bytes_up(uint64_t bytes);
void note_bytes_down(uint64_t bytes);
void note_weight_reupload(uint64_t bytes);
void note_batch_io(const char* kind, uint64_t bytes);
uint64_t gpu_flush_count();
uint64_t gpu_bytes_up();
uint64_t gpu_bytes_down();
uint64_t gpu_weight_reupload_count();
uint64_t gpu_weight_reupload_bytes();
uint64_t gpu_batch_io_count(const char* kind = nullptr);
```

| API | 语义 |
|---|---|
| `note_batch_flush` | 批内临时同步实际执行一次（调用方须已确认 `is_batching`） |
| `note_bytes_up` / `note_bytes_down` | 成功传输后按 `GpuTensor::size_bytes()` 口径累计 |
| `note_weight_reupload` | 权重真正上传一次，字节同时计入 `bytes_up` |
| `note_batch_io` | Compute 段违规 IO 记账。`kind` 取 `"download"`、`"weight_upload"`、`"upload"`；download 按当前 `download_site_scope` 分桶，upload 按 `upload_site_scope` 分桶 |
| `gpu_batch_io_count(kind)` | `kind == nullptr` 为全部合计 |

Prologue 批外上传不记 `batch_io`（`upload_to_gpu` / `ensure_params_on_gpu` 仅在 `is_batching()` 时调用）。

### 4.4 下载站点与终端读守卫（T-P1C）

```cpp
class download_site_scope;                    // RAII，线程局部
void note_terminal_prediction_read(bool mid_batch);
uint64_t gpu_terminal_dl_ok();
uint64_t gpu_terminal_dl_mid_batch();
std::map<std::string, uint64_t> gpu_batch_io_dl_sites();
```

| API | 语义 |
|---|---|
| `download_site_scope(site)` | 标注随后 download 的调用站点；拷贝构造与拷贝赋值已删除 |
| `note_terminal_prediction_read` | 训练路径 `get_as_cpu(last_name)` 等价终端读。`mid_batch=true` 为违规（终端读必须在 `end_batch_submit` 之后），计数并以 `_err` 提示；`false` 为合法 Epilogue 边界 |

典型 site 常量：`"terminal_pred"`、`"fwd_multi_cpu"`、`"fwd_single_cpu"`、`"bwd_grad_in"`、`"bwd_accum"`、`"bwd_run_gpu"`、`"op_internal"`、`"unscoped"`。

### 4.5 上传站点（T-P2）

```cpp
class upload_site_scope;                      // RAII，线程局部
std::map<std::string, uint64_t> gpu_batch_io_up_sites();
```

典型 site：`"bn_params"`、`"run_gpu_fwd"`、`"fwd_from_cpu"`、`"bwd_grad_in"`、`"bwd_accum"`、`"op_internal"`、`"unscoped"`。

### 4.6 拆批与多缓冲读回（DX2）

```cpp
void note_batch_split(const char* site = nullptr);
uint64_t gpu_batch_split_count();
std::map<std::string, uint64_t> gpu_batch_split_sites();
void note_multi_download(uint64_t bytes);
uint64_t gpu_multi_download_count();
uint64_t gpu_multi_download_bytes();
```

| API | 语义 |
|---|---|
| `note_batch_split` | 一次为 CPU 边界关批的拆分（调用方已确认此前 `is_batching`；Prologue 防御关批不计）。`site` 如 `"fwd_single_cpu"`、`"bwd_grad"`、`"bwd_accum"`，空记 `"unscoped"` |
| `note_multi_download` | 批外多缓冲合并读回一次（如 Detect 三图），与逐条 download 区分 |

### 4.7 Prologue 批量上传（DX1）

```cpp
class prologue_upload_scope;                  // RAII，可嵌套，线程局部
bool in_prologue_upload();
void note_prologue_upload(uint64_t bytes);
uint64_t gpu_prologue_upload_count();
uint64_t gpu_prologue_upload_bytes();
```

窗口内成功上传才计入；字节同时已计入 `bytes_up`。观测与 `begin/end_upload_batch` 控制流解耦。

### 4.8 分段墙钟（R8）

```cpp
void note_segment_ms(const char* segment, uint64_t ms);
std::map<std::string, uint64_t> gpu_segment_ms();
class segment_timer;                          // RAII，steady_clock
```

| 稳定键 | 分段 |
|---|---|
| `"prologue_upload"` | Prologue 输入/权重上传窗口 |
| `"compute_batch"` | Compute 批（`begin_batch` 到批尾 end/flush 内的提交执行） |
| `"close_drain"` | 关批 drain（`end_batch_for_cpu` + 关批窗口预传） |
| `"terminal_dl"` | 终端预测下载 |
| `"grad_epilogue"` | 梯度 Epilogue（pending 参数梯度 multi 读回） |
| `"cpu_taa_loss"` | CPU TAA loss/grad（含切片与梯度写回） |
| `"opt_step"` | `optimizer.step` + `zero_grad` |

`segment_timer` 析构时把本作用域墙钟累加到对应 segment。

### 4.9 快照与清零

```cpp
gpu_observation gpu_observation_snapshot();
void reset_gpu_telemetry();
```

| API | 语义 |
|---|---|
| `gpu_observation_snapshot` | 一次性读取全部观测计数，供 benchmark 打印 |
| `reset_gpu_telemetry` | 清零全部计数，含去重状态（下一次 `note` 重新打印一条）。生产不需要调用 |

## 5. 行为详解

### 5.1 去重与打印节奏

| 时机 | 级别 | 内容 |
|---|---|---|
| 某 `(op, category)` 首次回退 | `_war` | 带 `detail` 的完整消息 |
| 计数越过 2 的幂 | `_war` | `<NN_GPU> [回退可见化] 算子=... 类别=... 累计=...` |
| 批内终端读违规 | `_err` | 首次与 2 的幂次提示 |

长训下日志条数是对数级，不会洪泛。

### 5.2 并发模型

| 机制 | 实现 |
|---|---|
| 全局计数 | 单互斥锁保护的进程内状态 |
| 站点标签 | `thread_local`（`t_download_site`、`t_upload_site`、`t_prologue_upload_depth`） |
| RAII 作用域 | 析构恢复前值；禁止拷贝 |

### 5.3 语义边界

计数只在真实事件上调用：版本缓存命中的权重上传不调 `note_weight_reupload`，Prologue 批外上传不进 `batch_io`，批外 download 不进 `batch_io` 与 site 分桶。

> ⚠️ 调用方必须自己保证时机（如 `note_batch_flush` 要求已确认 `is_batching`）。遥测不校验上下文，传错事件会污染口径。

## 6. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/compute/gpu_path_telemetry.h"

using namespace AI::neural_network::diagnostics;

int main() {
    // ① 记两次同类回退（只打印一次详情）
    note_gpu_fallback("conv2d", "kernel_missing", "GLSL 编译失败");
    note_gpu_fallback("conv2d", "kernel_missing", "GLSL 编译失败");

    // ② 查计数
    std::cout << gpu_fallback_count("conv2d", "kernel_missing") << "\n";  // 2

    // ③ 用 RAII 标注下载站点
    {
        download_site_scope site("terminal_pred");
        note_batch_io("download", 4096);
    }

    // ④ 读快照并清零
    auto snap = gpu_observation_snapshot();
    std::cout << snap.batch_io_download << " " << snap.batch_io_dl_sites["terminal_pred"] << "\n";
    reset_gpu_telemetry();
    std::cout << gpu_fallback_total() << "\n";                             // 0
    return 0;
}
```

预期输出（日志另计）：

```text
2
1 1
0
```

> 示例未在本环境编译，属源码推导。

## 7. 常见问题

**回退计数能当断言用吗？**
能，这正是设计目的：`gpu_fallback_count*` 与 `gpu_resident_backward_*` 区分“新路径被走到”与“静默回退到 CPU”。测试两轮之间用 `reset_gpu_telemetry()` 取增量。

**站点字符串有枚举约束吗？**
没有。约定是稳定字符串字面量，分桶按字符串键聚合。用 §4.4、§4.5 的典型值保持口径统一。

**遥测会不会拖慢训练？**
热路径上每次事件是一次加锁的 map 查找，无竞争时开销可忽略。设计取舍在文件头注释中说明：宁可少打印，不可加控制流。

## 8. 变更记录（2026-10-16 · GPU 负载与显存优化 T1–T6）

- **R8 新增 11 个独占口径分段键（T2-D，`attr_segment_timer` 机制）**：口径 =「区域整墙钟 − 区间内其余各键增量」，嵌套不重复计、内层先析构；键 = `fwd_overhead` / `bwd_overhead` / `batch_cpu_misc` / `epoch_misc`（R1 粗桶）+ `bwd_prologue` / `bwd_gpu_core` / `bwd_cpu_path` / `bwd_drain`（R2）+ `bwd_grad_fetch` / `bwd_old_channel` / `bwd_cpu_compute`（R3）。**禁止同键嵌套**（会双计）。R8 旧 7 键（§4.8）位置与累计口径不变。
- **T4 动态算子桶**：`bwd_cpu_multi_<op->type()>`（如 `bwd_cpu_multi_detect_head`）嵌套于 `bwd_cpu_compute` 内自动扣除；`bwd_cpu_merge` 独立。detect_head 反向 R2 并行后该桶残差化。
- **T6 epoch 四细键**：`epoch_ckpt_save` / `epoch_val` / `epoch_best_export` / `epoch_vis` 嵌套于 `epoch_misc` 内；事件强制全开实测 2.3–2.8s/轮（JSON 检查点 97.62MiB 为病灶）。
- **T5 拆批站点计时**：`split_<site>` 刻意**不入** `segment_ms`（`close_drain` 已完整包含，入图会双计破 remainder），归因在 `[t5r0-attr]` 打印侧做扣除；run 入口清静态台账。
- **RHI fence 耗时（非本模块，配合理解）**：`rhi::fence_wait_us/ms(kind)` 按 batch_tail/transfer/other 累计，次数口径与 §4.9 计数完全一致，`reset_fence_wait_count` 一并清零。
- **收口打印行**（探针/测试用，run 末一次性）：`[vram-attr]`（total_run − Σ全键 = remainder，验收 ≈0.1%）、`[t4-attr]`、`[t5r0-attr]/[t5r0-fence]`、`[t6r0-evt]`。等价验收标准手段 = 30 轮 `avg_loss` 序列逐位比对。

## 9. 变更记录（2026-10-20 · Phase 1-P1-A 旧通道收口）

- **新分段键（纯增量，Σ守恒）**：`bwd_oc_run_<op->type()>`（旧通道 run_gpu_backward 本体，嵌套于 `bwd_old_channel` 自动扣除；M1 取证客源=deps==0 源算子 `bwd_oc_run_conv2d` 186.5ms A 轨，G1 修复后生产趋 0、键保留观测 run-fail 残留）；`bwd_cpu_sync_cache`（`sync_cpu_backward_cache_from_gpu` 新落点，嵌套于 `bwd_cpu_compute` 自动扣除；G2 迁移后仅真回退 CPU 时执行，生产全 GPU multi 命中 ⇒ 零执行零键）。
- **取证桶收口后不再生成**：`bwd_oc_sync_<op->type()>` 为 Phase 0 临时取证桶（从未进 git HEAD）；随 G2 把 sync 迁出旧通道后不再产生（M1 实测 `bwd_oc_sync_detect_head` 463.8ms A 轨 = 旧通道窗口 70.5%，提前 sync 100% 白传）；`bwd_old_channel` 键**位置不动**，P1-A 后仅装 run-fail 回退型残留，生产趋 0。
- **新拆批站点**：`split_bwd_cpu_sync`（sync 前关批，仅 CPU 回退路径触发）；配套 `end_batch_for_cpu_b` 观测面口径不变。
- 语义变更详情见 `training/dag_trainer.md` §5.3 反向三路径与 §9。

## 10. 变更记录（2026-12-21 · T4 证据复用）

- **回退台账补发生点栈**：`gpu_fallback_entry` 新增 `stack` 字段（首次发生点，复用 `debug::stack_trace::to_string()`）；首次告警多带一项 `发生点栈=`，后续 2 的幂次提示不变。去重键仍为 (op, category)，计数与快照既有字段零变化。
- **新接口**：`std::string gpu_fallback_stack(const char* op, const std::string& category)`，无记录返回空串；供回退取证与测试断言。
- **验收**：`tests/debug/test_joint_debug_layer.cpp` 断言回退记录含栈帧（与 RHI 分配点栈、profile 产出同用例）。
