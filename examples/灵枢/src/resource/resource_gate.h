/**
 * @file resource_gate.h
 * @brief 统一资源闸门：模型加载前置的显存/内存需求预测与放行判断
 *
 * 设计口径（方案 §3 / §4 / §6 T5，T2 返工后）：
 * - 预测只做 gguf 元数据启发式，不追求精确建模，误差由预留余量吸收；
 * - 探测分两路：外部协调器在启动时调用 probe_resources_once 探测一次并
 *   set_external_snapshot 注入；内部 can_load 仅在加载时判断，优先用注入
 *   的快照，没有则用 probe_resources_once 惰性探测（避免高频轮询）；
 * - GPU 探测失败（probe_failed，T1 失败信号）一律 probe_error 退 3 fail-closed，
 *   不并入 RAM；只有确认无 GPU（probe_failed=false 且无设备）才走 CPU 回退
 *   把显存需求并入内存并标记 degraded；
 * - 判定三级（C3/C4）：权重本体+最小驻留放不下才硬拒；权重放得下但 KV 等
 *   动态估算项超出可用只告警放行；总需求超过物理内存+页面文件提交上限才拒；
 * - 拒绝/告警文案一律点明口径（RAM / 显存 / 合并口径）与裁决级别（硬拒/告警）；
 * - 拒绝返回明确中文原因 + 退出码语义（1 业务失败 / 2 参数非法 / 3 探测失败）。
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

namespace lingshu {

/// 模型加载的显存/内存需求预测结果
///
/// T4 口径：本结构只携带「事实字段」（预算值与钳制后的请求值都是事实），
/// 一律不携带判定结果状态。判定唯一落点是 evaluate()：
/// - kv_cache_budget_bytes 超限 -> GateStatus::rejected（退出码 1，不是 2）；
/// - context_budget_tokens 只做上限钳制、不拒绝（钳制结果由 ctx_clamped 标记）。
/// 两个预算键互相正交，管线固定三步串行：先钳制 ctx -> 再算 KV -> 最后比 KV 预算。
struct ResourceRequirement {
    std::uint64_t vram_bytes = 0;       ///< 显存需求（预留余量后）
    std::uint64_t ram_bytes = 0;        ///< 内存需求（预留余量后）
    std::uint64_t weights_bytes = 0;    ///< 权重字节（≈ gguf 文件大小）
    std::uint64_t kv_cache_bytes = 0;   ///< KV cache 字节
    std::uint64_t hidden_estimate = 0;  ///< hidden 维度启发式估计
    std::string source;                 ///< gguf / default / not_found
    std::string note;                   ///< 降级说明（可为空）
    bool input_valid = true;            ///< 模型路径是否有效（false → 退 2）

    // ---- T4 事实字段（尾部追加，保持既有字段顺序与聚合初始化兼容）----
    std::uint64_t kv_budget_bytes = 0;      ///< KV 预算上限（0 = 不设限）
    std::int64_t ctx_budget_tokens = 0;     ///< 上下文预算上限（0 = 不设限）
    std::int64_t ctx_tokens_requested = 0;  ///< 钳制前请求的上下文 token 数
    bool ctx_clamped = false;               ///< 是否被 context_budget_tokens 钳制

    // ---- T2 事实字段（权重驻留拆分，供 evaluate 三级判定取硬基线）----
    std::uint64_t weights_ram_bytes = 0;    ///< 计入 RAM 需求的权重字节（常驻+mlock）
    std::uint64_t weights_vram_bytes = 0;   ///< 计入显存需求的权重字节（卸载到 GPU 部分）
    std::uint64_t ram_footnote_bytes = 0;   ///< 最小运行驻留脚注（基础需求为 0 时补 64 MiB，否则 0）
};

/// 资源预算上限（T4）：两项预算互相正交，0 表示该项不设限
struct MemoryBudget {
    std::uint64_t kv_cache_budget_bytes = 0;  ///< KV cache 字节预算（超限硬拒绝）
    std::int64_t context_budget_tokens = 0;   ///< 上下文 token 预算（超限钳制不拒绝）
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
    std::string task_token;     ///< T3 外部任务 token（外部模式放行时由外部回显）
};

/// T3 外部 acquire 钩子：返回 true 表示外部已裁决（out 填好），false 表示走内部预算。
/// 由 external_memory_client 安装；闸门不反向依赖客户端模块（避免测试链接环）。
using ExternalAcquireHook = bool (*)(const ResourceRequirement& requirement,
                                     GateDecision& out);
/// T3 外部 release 钩子：撤销 acquire 回显的任务 token（内部记账仍照常回滚）。
using ExternalReleaseHook = void (*)(const std::string& task_token);

/// 安装/卸载外部钩子（进程内存态，重启失效；测试可注入假实现）
void set_external_acquire_hook(ExternalAcquireHook hook);
void set_external_release_hook(ExternalReleaseHook hook);

/// 撤销一次外部 acquire 的任务 token（无钩子时空操作；不抛异常）
void release_external_token(const std::string& task_token);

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
    // T1 失败信号：GPU 探测失败（device_count==0 且至少一条探测腿报错）。
    // true 时 evaluate 一律 probe_error 退 3（fail-closed），不并入 RAM；
    // 判定只看本字段，probe_error 在已探到设备时也可能带说明（T1 口径）。
    bool probe_failed = false;
    std::string probe_error;  ///< GPU 探测失败原因（probe_failed=true 时必非空）
    // 提交上限（物理内存+页面文件，memory_usage::commit_limit_bytes）。
    // 0 = 未知（外部注入快照/非 Windows），此时跳过超提交上限的离谱线判定。
    std::uint64_t ram_commit_bytes = 0;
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
///
/// T4 预算口径（三参重载等价于预算全 0 = 不设限）：
/// - ctx 来源走 run_plan 的 explicit_context_tokens（与实际下发的 --ctx-size
///   同值同源：显式且合法的 context_length 原样采用、含内置缺省 4096，缺键/
///   非法回落 4096），不再经 effective_context_tokens 的 4096 哨兵回落 gguf
///   上限（C2；该函数本体与 history 预算用途不动，T10b 裁定）；再做 1048576
///   防御上限；context_budget_tokens > 0 时钳制，只改实际 ctx、只置
///   ctx_clamped，不拒绝；
/// - 目录输入复用 run_plan 的 find_weight_gguf（排序 + 排除 mmproj）挑权重；
/// - KV 字节按钳制后的 ctx 计算，最后把 kv_cache_budget_bytes 原样带进
///   requirement，由 evaluate() 做唯一的超预算判定。
ResourceRequirement predict_requirement(const std::filesystem::path& model_path,
                                        const std::map<std::string, std::string>& params,
                                        std::string& error);

/// 带预算的预测重载（T4）：预算只做上限，不改变非预算路径的既有行为
ResourceRequirement predict_requirement(const std::filesystem::path& model_path,
                                        const std::map<std::string, std::string>& params,
                                        const MemoryBudget& budget,
                                        std::string& error);

/// 闸门判断（不抛异常）；外部快照优先，否则惰性探测一次
/// T3：can_load 不触发外部 acquire（只做静态判定）；try_acquire 才走外部协议。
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
