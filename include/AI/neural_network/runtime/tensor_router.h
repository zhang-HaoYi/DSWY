#pragma once
#include <string>
#include <map>
#include <vector>
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/compute_io.h"

namespace AI::neural_network::runtime {

class TensorRouter {
public:
    // CPU Tensor 接口（原有）
    void store(const std::string& name, const Tensor& t);
    const Tensor& get(const std::string& name) const;
    std::vector<Tensor> get_multi(const std::vector<std::string>& names) const;
    bool has(const std::string& name) const;

    // ComputeOutput 接口（GPU 最少传输：存储 GPU/CPU 混合结果）
    void store_compute(const std::string& name, const gpu::ComputeOutput& co);
    bool has_compute(const std::string& name) const;
    const gpu::ComputeOutput& get_compute(const std::string& name) const;
    // 获取 CPU 版本：如果有 GPU 数据则下载，返回 CPU Tensor
    Tensor get_as_cpu(const std::string& name) const;

    // 使 CPU 侧副本失效（删 `tensors_` 条目，**不**动 compute 侧）。
    //
    // 用途（单一权威原则）：`get_as_cpu()` 的取数顺序是「先 CPU map（`size()>0` 即返回）、
    // 缺失才用 compute 侧（下载 GPU / 取 cpu 字段）」。因此当同一名字先被 CPU 路径写过
    // （`store`）、又被 GPU 路径写回（`store_compute` + `gpu_result`）时，CPU 侧的旧值会被
    // `get_as_cpu` **优先命中** ⇒ 读到少累加的值（静默丢梯度，无报错无崩溃）。
    // 故 GPU 侧写回成功后必须调用本方法，使「权威副本」唯一 —— compute 侧持有完整 GPU 值，
    // CPU 侧无残留 ⇒ `get_as_cpu` 走下载分支拿到权威值。
    //
    // 约束：`has()` **保持为真**（`compute_outputs_` 条目仍在），因为 `has()` 是反向路径的
    // 「该名字是否已有梯度」门（`dag_trainer.cpp` 多处 `if (has(...))`），改坏它会让整段反向
    // 被静默跳过。CPU 写回路径（`store` + `store_compute(cpu_result)`）不需调用本方法：
    // 权威天然回到 CPU 侧。`get(name)` 只查 CPU map，故失效后返回空张量 —— 生产代码对
    // 可能失效的名字一律用 `get_as_cpu()`。
    void erase_cpu(const std::string& name);

    void clear();

private:
    std::map<std::string, Tensor> tensors_;
    std::map<std::string, gpu::ComputeOutput> compute_outputs_;
};

} // namespace AI::neural_network::runtime
