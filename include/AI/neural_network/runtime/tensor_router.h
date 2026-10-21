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

    // P1-B（2026-10-20）：仅查 CPU map 并返回**可变指针**，供梯度合并点做
    // `add_inplace` 原地累加（消 `get_as_cpu` 按值返回的整张量拷贝 + `add` 的
    // 临时分配）。命中谓词与 `get_as_cpu` 的 CPU 分支**逐字一致**（存在且
    // `size()>0`）；未命中（含 size()==0 空条目）返回 nullptr，调用方回退
    // `get_as_cpu` 值语义路径（下载/取回 → add → store）。
    // 纯新增接口：不改变 store/get/get_as_cpu/has/erase_cpu 任何既有语义，
    // 返回的指针指向 map 节点，条目在 clear/erase_cpu 前稳定有效。
    Tensor* get_cpu_mut(const std::string& name);

    // DX2：是否会触发 GPU→CPU 下载（与 get_as_cpu 取数顺序一致：
    // CPU map 命中 → false；仅 compute 侧有 GPU → true；否则 false）。
    // 供 dag_trainer「仅当真要下载才关批」判断，避免空拆批。
    bool needs_gpu_download(const std::string& name) const;

    // DX2：多名字批量取 CPU —— 先分类，再对全部需下载的 GPU 张量做**一次**
    // 多缓冲合并读回（Detect 三图等），最后按原顺序拼装。语义与逐个 get_as_cpu 等价。
    std::vector<Tensor> get_as_cpu_multi(const std::vector<std::string>& names) const;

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
