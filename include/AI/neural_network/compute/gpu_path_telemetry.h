// gpu_path_telemetry.h - GPU 路径遥测（「静默回退可见化」+ 常驻路径命中计数）
//
// 背景（spec S7「静默回退可见化」/ 计划 Task 7 Step 1）：
//   GPU 链路的安全策略是「任一步 failure → 该算子整体回退 CPU」，但回退点此前**零告警**
//   （`_log` 级或完全没有日志），导致「GPU 占用≈0、却看不出为什么」的盲区 —— 这正是
//   Task 1-3 定位 C2f 未 GPU 化时耗费最多的那类问题。
//
// 设计取舍（**避免日志洪泛**）：
//   · 回退发生在「每层 × 每 batch」，逐次打印会瞬间淹没日志。故按 **(算子, 回退类别)** 去重：
//     仅**首次**以 `_war`（默认可见）打印一条，此后静默累计；计数每越过 2 的幂再提示一条
//     （长训下仍能看到量级增长，代价是对数条日志）。
//   · 计数器可被测试读取：`gpu_fallback_count*` / `gpu_resident_backward_*` 提供硬门禁
//     （Task 7 Step 1b）—— 「新路径确实被走到」与「静默回退到 CPU」由此可区分。
//   · 纯观测：不影响任何控制流 / 返回语义（调用点均在分支内部、且不使用返回值）。
//   · 线程安全：内部单锁（调用点在训练热路径但仅一次 map 查找，无竞争时开销可忽略）。
//
// 计数语义：
//   · `note_gpu_fallback`          —— 记录一次「本可走 GPU、实际落到 CPU」的回退。
//   · `note_gpu_resident_backward` —— 记录一次「GPU 常驻反向」尝试及其成败
//     （`dag_trainer.cpp` 反向循环新块的唯一入口，Task 6 缺运行时证据的那条路径）。
//
// 清零：`reset_gpu_telemetry()`（供测试在两轮之间取增量；生产不需要调用）。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace AI::neural_network::diagnostics {

// 一条 (算子, 回退类别) 的回退台账
struct gpu_fallback_entry {
    std::string op;        ///< 算子类型（或框架层标签，如 "DAGTrainer"/"InferenceEngine"）
    std::string category;  ///< 回退类别（稳定字符串；去重键 = (op, category)）
    std::string detail;    ///< 该类首次出现时的具体消息（仅供打印，不参与去重键）
    uint64_t    count = 0; ///< 该组合累计回退次数
};

// ==============================================================================
// 回退台账
// ==============================================================================

// 记录一次 GPU→CPU 回退（含首次打印。detail 为「可选」的具体消息，会随首次那条一起打印）
void note_gpu_fallback(const char* op, const std::string& category,
                       const std::string& detail = std::string());

// 指定 (op, category) 的累计回退次数（无记录返回 0）
uint64_t gpu_fallback_count(const char* op, const std::string& category);

// 指定算子的全部类别累计回退次数
uint64_t gpu_fallback_count_for_op(const char* op);

// 全进程累计回退次数（所有算子、所有类别）
uint64_t gpu_fallback_total();

// 台账快照（供断言/报告；按 (op, category) 字典序）
std::vector<gpu_fallback_entry> gpu_fallback_snapshot();

// ==============================================================================
// GPU 常驻路径命中计数（DAGTrainer 反向新块）
// ==============================================================================

// 记录一次「GPU 常驻反向」尝试：op 为算子类型，ok 表示 `backward_gpu_tensor` 是否成功
void note_gpu_resident_backward(const char* op, bool ok);

// 尝试次数（op == nullptr 表示全算子合计）
uint64_t gpu_resident_backward_attempts(const char* op = nullptr);

// 成功次数（op == nullptr 表示全算子合计）
uint64_t gpu_resident_backward_successes(const char* op = nullptr);

// ==============================================================================
// 公共
// ==============================================================================

// 清零全部计数（含去重状态：下一次 note 会重新打印一条）
void reset_gpu_telemetry();

}  // namespace AI::neural_network::diagnostics
