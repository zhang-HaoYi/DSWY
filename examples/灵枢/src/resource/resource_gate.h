/**
 * @file resource_gate.h
 * @brief 统一资源闸门：模型加载前置的显存/内存需求预测与放行判断
 *
 * 设计口径（方案 §3 / §4 / §6 T5）：
 * - 预测只做 gguf 元数据启发式，不追求精确建模，误差由预留余量吸收；
 * - 探测分两路：外部协调器在启动时调用 probe_resources_once 探测一次并
 *   set_external_snapshot 注入；内部 can_load 仅在加载时判断，优先用注入
 *   的快照，没有则用 probe_resources_once 惰性探测（避免高频轮询）；
 * - 无有效 GPU 数据时只按 RAM 判断并显式标记 degraded，不误拒绝；
 * - 拒绝返回明确中文原因 + 退出码语义（1 业务失败 / 2 参数非法 / 3 探测失败）。
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

namespace lingshu {

/// 模型加载的显存/内存需求预测结果
struct ResourceRequirement {
    std::uint64_t vram_bytes = 0;       ///< 显存需求（预留余量后）
    std::uint64_t ram_bytes = 0;        ///< 内存需求（预留余量后）
    std::uint64_t weights_bytes = 0;    ///< 权重字节（≈ gguf 文件大小）
    std::uint64_t kv_cache_bytes = 0;   ///< KV cache 字节
    std::uint64_t hidden_estimate = 0;  ///< hidden 维度启发式估计
    std::string source;                 ///< gguf / default / not_found
    std::string note;                   ///< 降级说明（可为空）
    bool input_valid = true;            ///< 模型路径是否有效（false → 退 2）
};

/// 闸门判定状态（数值即退出码语义）
enum class GateStatus {
    ok = 0,             ///< 放行（退出 0）
    rejected = 1,       ///< 资源不足，业务失败（退出 1）
    invalid_input = 2,  ///< 模型路径/参数非法（退出 2）
    probe_error = 3,    ///< 探测失败/后端错误（退出 3）
};

/// 闸门判定结果
struct GateDecision {
    GateStatus status = GateStatus::ok;
    bool allowed = false;       ///< 是否放行加载
    bool degraded = false;      ///< 是否走了降级口径（无 GPU 数据 / RAM 探测无效）
    std::string reason;         ///< 明确中文原因（放行时为简述）
    std::string detail;         ///< 附加明细（数值口径）
};

/// GateStatus -> 进程退出码
int gate_exit_code(GateStatus status);

/// 一次资源探测快照（外部协调器可注入）
struct ResourceSnapshot {
    std::uint64_t ram_total_bytes = 0;
    std::uint64_t ram_available_bytes = 0;
    bool ram_valid = false;
    std::uint64_t total_vram_bytes = 0;
    bool gpu_available = false;
    bool from_external = false;
};

/// 惰性探测一次：query_memory_usage + GpuProbeService::query_all（T2 通道）
ResourceSnapshot probe_resources_once();

/// 外部协调器启动时探测结果注入（之后 can_load 用该快照，不再重复探测）
void set_external_snapshot(const ResourceSnapshot& snapshot);

/// 清掉外部快照（恢复惰性探测）
void clear_external_snapshot();

/// 是否存在外部快照
bool has_external_snapshot();

/// 预测模型加载需求：model_path 可为模型目录或直接的 .gguf 文件。
/// params 用 8 个运行参数键（context_length/gpu_layers/kv_cache_type/mlock/
/// offload_kv_to_gpu/n_batch 等）；错误写入 error，路径非法时
/// requirement.input_valid=false。不抛异常。
ResourceRequirement predict_requirement(const std::filesystem::path& model_path,
                                        const std::map<std::string, std::string>& params,
                                        std::string& error);

/// 闸门判断（不抛异常）；外部快照优先，否则惰性探测一次
GateDecision can_load(const ResourceRequirement& requirement);

/// 并发加载记账：在 can_load 放行基础上叠加已占用需求，放行则累加。
/// 用于多模型并发仅在闸门放行后允许。
GateDecision try_acquire(const ResourceRequirement& requirement);

/// 释放已占用的需求（下限截到 0）
void release(const ResourceRequirement& requirement);

/// 当前已占用需求（测试/诊断用）
std::pair<std::uint64_t, std::uint64_t> current_committed_bytes();

/// 预测预留余量百分比（默认 25）
inline constexpr int kRequirementReservePercent = 25;

} // namespace lingshu
