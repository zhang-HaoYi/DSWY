/**
 * @file resource_gate.cpp
 * @brief 统一资源闸门实现（gguf 元数据启发式预测 + T2 探测通道）
 */

#include "resource/resource_gate.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <sstream>

#include "commands/run_plan.h"
#include "commands/runtime_params.h"
#include "config/path_text.h"
#include "runtime/device/gpu_discovery.hpp"
#include "runtime/device/gpu_info.hpp"
#include "runtime/device/memory_info.hpp"

namespace fs = std::filesystem;

namespace lingshu {
namespace {

constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
// 每个参数按 0.5625 字节（Q4_K_M 约 4.5bit/权重）估算；每层约 12*hidden^2 参数
constexpr double kBytesPerWeight = 0.5625;
constexpr double kParamsPerHiddenSquare = 12.0;
// 缓存权重每 token 类型字节；bytes_per_kv 采用 K+V 两份
constexpr std::uint64_t kMinHidden = 256;
constexpr std::uint64_t kMaxHidden = 32768;

std::mutex g_snapshot_mutex;
ResourceSnapshot g_external_snapshot;
bool g_has_external_snapshot = false;

std::mutex g_committed_mutex;
std::uint64_t g_committed_vram = 0;
std::uint64_t g_committed_ram = 0;

// T3 外部 acquire/release 钩子：默认空（无外部注册时走内部预算）
std::mutex g_external_hooks_mutex;
ExternalAcquireHook g_external_acquire_hook = nullptr;
ExternalReleaseHook g_external_release_hook = nullptr;

bool parse_int(const std::string& text, long long& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const long long value = std::strtoll(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0') return false;
    out = value;
    return true;
}

std::string param_string(const std::map<std::string, std::string>& params,
                         const std::string& key, const std::string& fallback) {
    auto it = params.find(key);
    return it == params.end() || it->second.empty() ? fallback : it->second;
}

std::uint64_t bytes_per_kv(const std::string& name) {
    if (name == "f32" || name == "fp32") return 4;
    if (name == "q8_0" || name == "q8") return 1;
    if (name == "q4_0" || name == "q4") return 1;
    if (name == "bf16" || name == "f16" || name == "fp16") return 2;
    return 2;
}

std::uint64_t reserve(std::uint64_t value) {
    const std::uint64_t extra = value * static_cast<std::uint64_t>(kRequirementReservePercent) / 100ULL;
    return value + extra;
}

std::uint64_t file_size_bytes(const fs::path& path, std::error_code& ec) {
    return fs::file_size(path, ec);
}

std::string human_mib(std::uint64_t bytes) {
    std::ostringstream oss;
    oss << (bytes / kMiB) << " MiB";
    return oss.str();
}

GateDecision evaluate(const ResourceRequirement& requirement,
                      const std::uint64_t extra_vram,
                      const std::uint64_t extra_ram) {
    GateDecision decision;
    decision.detail = "显存需求=" + human_mib(requirement.vram_bytes) +
                      "，内存需求=" + human_mib(requirement.ram_bytes);
    if (!requirement.input_valid) {
        decision.status = GateStatus::invalid_input;
        decision.reason = "模型路径无效，无法加载";
        return decision;
    }

    // T4 KV 预算硬拒绝：判定唯一落点就在这里，requirement 只携带事实字段。
    // 超预算是资源类业务失败（rejected，退出码 1 / HTTP 200 + allowed=false），
    // 绝不是 invalid_input（2 / 400）——后者专指路径非法、非 .gguf、读不到大小。
    // 比较基准是原始 kv_cache_bytes（预测值），不是 reserve() 之后的 vram_bytes。
    if (requirement.kv_budget_bytes > 0 &&
        requirement.kv_cache_bytes > requirement.kv_budget_bytes) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "KV 缓存预算超限：预算 " + human_mib(requirement.kv_budget_bytes) +
                          "，预测需求 " + human_mib(requirement.kv_cache_bytes) + "，拒绝加载";
        decision.detail += "；KV 预算=" + human_mib(requirement.kv_budget_bytes) +
                           "，KV 预测=" + human_mib(requirement.kv_cache_bytes);
        return decision;
    }

    ResourceSnapshot snapshot;
    bool external = false;
    {
        std::lock_guard<std::mutex> lock(g_snapshot_mutex);
        if (g_has_external_snapshot) {
            snapshot = g_external_snapshot;
            external = true;
        }
    }
    if (!external) {
        snapshot = probe_resources_once();
    }

    // C5 分流第一步：GPU 探测失败（T1 失败信号）一律 fail-closed 退 3，
    // 绝不并入 RAM 判——「拿不到数据」与「确认无 GPU」是两回事。
    if (snapshot.probe_failed) {
        decision.status = GateStatus::probe_error;
        decision.allowed = false;
        decision.reason = "GPU 探测失败（fail-closed，退 3）：" +
                          (snapshot.probe_error.empty()
                               ? std::string("探测腿无可用数据")
                               : snapshot.probe_error) +
                          "，拒绝加载";
        decision.detail += "；判定口径=GPU 探测失败，显存需求不并入内存估算";
        return decision;
    }

    const bool have_gpu = snapshot.gpu_available && snapshot.total_vram_bytes > 0;
    const std::uint64_t need_vram = requirement.vram_bytes + extra_vram;
    std::uint64_t need_ram = requirement.ram_bytes + extra_ram;
    bool merged_cpu_fallback = false;

    // C5 分流第二步：确认无 GPU（probe_failed=false 且探不到设备）才走既有
    // CPU 回退口径把显存需求并入内存，显式标记降级。
    if (!have_gpu && need_vram > 0) {
        need_ram += need_vram;
        merged_cpu_fallback = true;
        decision.degraded = true;
        decision.detail += "；未检测到可用 GPU，显存需求并入内存（CPU 回退口径，合并口径）";
    }

    if (!snapshot.ram_valid && !have_gpu) {
        decision.status = GateStatus::probe_error;
        decision.reason = "资源探测失败：内存与显存数据均不可用，拒绝加载";
        return decision;
    }

    // ---- 三级判定（C3/C4）：权重硬判 -> 提交上限离谱线 -> 动态项告警放行 ----
    // 硬基线只算权重本体与最小驻留脚注（不含 KV 等动态估算项与 25% 余量）：
    // 合并口径下卸载到「显存」的权重也必须实际落在内存里，一并计入硬基线。
    const std::uint64_t hard_ram =
        requirement.weights_ram_bytes +
        (merged_cpu_fallback ? requirement.weights_vram_bytes : 0ULL) +
        requirement.ram_footnote_bytes + extra_ram;
    const std::uint64_t hard_vram = requirement.weights_vram_bytes + extra_vram;

    if (snapshot.ram_valid && hard_ram > snapshot.ram_available_bytes) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "内存不足（硬拒，RAM 口径：权重本体+最小驻留）：可用 " +
                          human_mib(snapshot.ram_available_bytes) + "，硬基线 " +
                          human_mib(hard_ram) + "，拒绝加载";
        decision.detail += "；判定口径=RAM 硬拒（权重本体+最小驻留），动态项不参与本级";
        return decision;
    }
    if (have_gpu && hard_vram > snapshot.total_vram_bytes) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "显存不足（硬拒，显存口径：权重本体）：总显存 " +
                          human_mib(snapshot.total_vram_bytes) + "，权重硬基线 " +
                          human_mib(hard_vram) + "，拒绝加载";
        decision.detail += "；判定口径=显存硬拒（权重本体）";
        return decision;
    }
    // C4 离谱线：总需求（权重+KV+25% 余量）超过物理内存+页面文件提交上限才拒。
    // 提交上限为 0（外部注入快照/非 Windows）时跳过本级。
    if (snapshot.ram_valid && snapshot.ram_commit_bytes > 0 &&
        need_ram > snapshot.ram_commit_bytes) {
        decision.status = GateStatus::rejected;
        decision.allowed = false;
        decision.reason = "需求离谱：内存总需求 " + human_mib(need_ram) +
                          " 超过提交上限 " + human_mib(snapshot.ram_commit_bytes) +
                          "（物理内存+页面文件），拒绝加载";
        decision.detail += "；判定口径=提交上限拒绝线（合并口径总需求 vs 物理内存+页面文件）";
        return decision;
    }
    // C3 动态项超出只告警：权重放得下，KV 等估算项超出可用 -> 放行 + 告警
    const bool ram_dynamic_over =
        snapshot.ram_valid && need_ram > snapshot.ram_available_bytes;
    const bool vram_dynamic_over = have_gpu && need_vram > snapshot.total_vram_bytes;
    if (ram_dynamic_over || vram_dynamic_over) {
        decision.status = GateStatus::ok;
        decision.allowed = true;
        decision.reason = "资源紧张告警（放行）：权重本体可驻留，KV 等动态估算项超出可用";
        if (ram_dynamic_over) {
            decision.reason += "；RAM 需求 " + human_mib(need_ram) + " > 可用 " +
                               human_mib(snapshot.ram_available_bytes);
        }
        if (vram_dynamic_over) {
            decision.reason += "；显存需求 " + human_mib(need_vram) + " > 总显存 " +
                               human_mib(snapshot.total_vram_bytes);
        }
        decision.detail += "；判定口径=动态估算项告警（硬基线已放行，估算超出只告警不拒绝）";
        if (!snapshot.ram_valid) {
            decision.degraded = true;
            decision.detail += "；内存探测无效，本次仅依据显存放行";
        }
        return decision;
    }

    if (!snapshot.ram_valid) {
        decision.degraded = true;
        decision.detail += "；内存探测无效，本次仅依据显存放行";
    }

    decision.status = GateStatus::ok;
    decision.allowed = true;
    decision.reason = external ? "外部协调器快照：资源满足" : "资源满足";
    return decision;
}

} // namespace

int gate_exit_code(GateStatus status) {
    return static_cast<int>(status);
}

ResourceSnapshot probe_resources_once() {
    ResourceSnapshot snapshot;
    const auto memory = runtime::device::query_memory_usage();
    snapshot.ram_valid = memory.valid;
    snapshot.ram_total_bytes = memory.total_bytes;
    snapshot.ram_available_bytes = memory.available_bytes;
    // C4 拒绝线：物理内存 + 页面文件提交上限（非 Windows 为 0，evaluate 跳过）
    snapshot.ram_commit_bytes = memory.commit_limit_bytes;

    // 公共探测能力：显式候选 + DriverStore 搜索 + CIM 回退，
    // 解决 PATH 无 nvidia-smi 时显存需求被误并入 RAM 的问题。
    // T1 失败信号随快照带出：probe_failed=true 时 evaluate 走 probe_error（退 3），
    // 与「确认无 GPU」（probe_failed=false 且无设备，CPU 回退 degraded）分开（C5）。
    const auto gpu = runtime::device::query_gpu_usage();
    snapshot.probe_failed = gpu.probe_failed;
    snapshot.probe_error = gpu.probe_error;
    if (gpu.device_count > 0 && gpu.vram_total_mib > 0.0f) {
        snapshot.total_vram_bytes = static_cast<std::uint64_t>(gpu.vram_total_mib) * kMiB;
        snapshot.gpu_available = true;
    }
    return snapshot;
}

void set_external_snapshot(const ResourceSnapshot& snapshot) {
    std::lock_guard<std::mutex> lock(g_snapshot_mutex);
    g_external_snapshot = snapshot;
    g_has_external_snapshot = true;
}

void clear_external_snapshot() {
    std::lock_guard<std::mutex> lock(g_snapshot_mutex);
    g_external_snapshot = ResourceSnapshot{};
    g_has_external_snapshot = false;
}

bool has_external_snapshot() {
    std::lock_guard<std::mutex> lock(g_snapshot_mutex);
    return g_has_external_snapshot;
}

ResourceRequirement predict_requirement(const fs::path& model_path,
                                        const std::map<std::string, std::string>& params,
                                        std::string& error) {
    // 三参重载保留（向量兼容）：等价于两项预算都不设限
    return predict_requirement(model_path, params, MemoryBudget{}, error);
}

ResourceRequirement predict_requirement(const fs::path& model_path,
                                        const std::map<std::string, std::string>& params,
                                        const MemoryBudget& budget,
                                        std::string& error) {
    ResourceRequirement requirement;
    error.clear();
    std::error_code ec;
    const bool exists = fs::exists(model_path, ec);
    if (ec || !exists) {
        requirement.input_valid = false;
        requirement.source = "not_found";
        requirement.note = "模型路径不存在";
        error = "模型路径不存在: " + to_utf8(model_path);
        return requirement;
    }

    fs::path gguf_path = model_path;
    fs::path model_dir = model_path;
    if (fs::is_regular_file(model_path, ec)) {
        if (model_path.extension() != ".gguf") {
            requirement.input_valid = false;
            requirement.source = "not_found";
            requirement.note = "模型文件不是 .gguf";
            error = "模型文件不是 .gguf: " + to_utf8(model_path);
            return requirement;
        }
        model_dir = model_path.parent_path();
    } else {
        // 目录：复用 run_plan 的 find_weight_gguf（排序 + 排除 mmproj），
        // 与 --run 启动计划挑同一份权重，绝不把视觉投影文件当权重估体积。
        bool only_mmproj = false;
        const std::string weight = find_weight_gguf(model_path, &only_mmproj);
        if (weight.empty()) {
            requirement.input_valid = false;
            requirement.source = "not_found";
            requirement.note = only_mmproj ? "目录内只有 mmproj 视觉投影，缺少主权重 gguf"
                                          : "目录内没有可用的 .gguf 权重文件";
            error = requirement.note + ": " + to_utf8(model_path);
            return requirement;
        }
        gguf_path = path_from_utf8(weight);
    }

    std::uint64_t weights = file_size_bytes(gguf_path, ec);
    if (ec || weights == 0) {
        requirement.input_valid = false;
        requirement.source = "not_found";
        requirement.note = "无法读取 gguf 文件大小";
        error = "无法读取 gguf 文件大小: " + to_utf8(gguf_path);
        return requirement;
    }
    requirement.weights_bytes = weights;

    const auto fixed = inspect_model_fixed_params_in_dir(to_utf8(model_path), model_dir);
    int layers = 32;
    long long parsed = 0;

    // T4 三步串行的第 1 步：ctx 先钳制（只改实际 ctx，不拒绝）。
    // T2 C2 同源口径：闸门估算 ctx 与 build_server_extra_args 实际下发的
    // --ctx-size 共用 explicit_context_tokens（显式且落在 [1,1048576] 的
    // context_length 原样采用，含内置缺省 4096；缺键/非法回落内置 4096，
    // 与 llama-server 缺省一致）。绝不再走 effective_context_tokens 的
    // 「4096=哨兵回落 gguf 上限」路径——那会让闸门按 gguf 广告上限（131072
    // 等）算 KV，高估 32~64 倍；该函数本体与 history 预算用途不动（T10b 裁定）。
    // context_budget_tokens > 0 时仍只做上限钳制、不拒绝。
    long long configured_ctx = 0;
    const int requested_context =
        explicit_context_tokens(params, configured_ctx)
            ? static_cast<int>(configured_ctx)
            : kDefaultContextTokens;
    int context_length = std::min(requested_context, kMaxContextTokens);
    if (context_length <= 0) {
        context_length = kDefaultContextTokens;
    }
    int64_t effective_ctx = context_length;
    if (budget.context_budget_tokens > 0 && effective_ctx > budget.context_budget_tokens) {
        // 上下文预算只做上限钳制、不拒绝：这是让「超 KV 预算被 rejected」与
        // 「--ctx-size 实际值与预算一致」两条质量门同时成立的唯一组合。
        effective_ctx = budget.context_budget_tokens;
    }
    context_length = static_cast<int>(effective_ctx);

    if (fixed.total_layers > 0) {
        layers = std::max(1, fixed.total_layers);
    }
    const long long gpu_layers = parse_int(param_string(params, "gpu_layers", "-1"), parsed)
                                     ? parsed
                                     : -1;
    const std::string kv_type = param_string(params, "kv_cache_type", "f16");
    const std::uint64_t kv_unit = bytes_per_kv(kv_type);
    const double hidden_raw = std::sqrt(static_cast<double>(weights) /
                                       (static_cast<double>(layers) *
                                        kParamsPerHiddenSquare * kBytesPerWeight));
    const std::uint64_t hidden = static_cast<std::uint64_t>(std::llround(hidden_raw));
    requirement.hidden_estimate = std::clamp(hidden, kMinHidden, kMaxHidden);

    const long double kv = 2.0L * static_cast<long double>(layers) *
                           static_cast<long double>(context_length) *
                           static_cast<long double>(requirement.hidden_estimate) *
                           static_cast<long double>(kv_unit);
    requirement.kv_cache_bytes = static_cast<std::uint64_t>(kv);
    requirement.source = fixed.source == "gguf" ? "gguf" : "default";
    requirement.note = fixed.note;

    // T4：预算与钳制结果只作为事实字段带出，判定留给 evaluate()（第 3 步）
    requirement.kv_budget_bytes = budget.kv_cache_budget_bytes;
    requirement.ctx_budget_tokens = budget.context_budget_tokens;
    requirement.ctx_tokens_requested = requested_context;
    requirement.ctx_clamped = effective_ctx < static_cast<int64_t>(requested_context);

    std::uint64_t offloaded_weights = 0;
    std::uint64_t resident_weights = 0;
    if (gpu_layers < 0) {
        offloaded_weights = weights;
    } else if (gpu_layers == 0) {
        resident_weights = weights;
    } else {
        const std::uint64_t layers_gpu = static_cast<std::uint64_t>(gpu_layers);
        const std::uint64_t used_layers = std::min<std::uint64_t>(layers_gpu, layers);
        offloaded_weights = static_cast<std::uint64_t>(
            static_cast<long double>(weights) * used_layers / layers);
        resident_weights = weights - offloaded_weights;
    }

    const bool kv_to_gpu = param_string(params, "offload_kv_to_gpu", "1") != "0";
    std::uint64_t vram = offloaded_weights + (kv_to_gpu ? requirement.kv_cache_bytes : 0ULL);
    std::uint64_t ram = resident_weights + (kv_to_gpu ? 0ULL : requirement.kv_cache_bytes);
    // mlock=1 的权重必须常驻内存，计入 RAM 下限
    const bool mlock_on = param_string(params, "mlock", "0") != "0";
    if (mlock_on) {
        ram += resident_weights;
    }
    // T2 事实字段：权重驻留拆分与最小驻留脚注，供 evaluate 取三级判定的硬基线
    requirement.weights_ram_bytes = resident_weights + (mlock_on ? resident_weights : 0ULL);
    requirement.weights_vram_bytes = offloaded_weights;
    requirement.ram_footnote_bytes = ram == 0 ? 64ULL * kMiB : 0ULL;
    requirement.vram_bytes = reserve(vram);
    requirement.ram_bytes = reserve(ram);
    if (requirement.ram_bytes == 0) {
        // 至少预留一个最小运行脚注，避免空需求导致闸门失去意义
        requirement.ram_bytes = reserve(64ULL * kMiB);
    }
    return requirement;
}

GateDecision can_load(const ResourceRequirement& requirement) {
    return evaluate(requirement, 0, 0);
}

GateDecision try_acquire(const ResourceRequirement& requirement) {
    // T3：外部已注册时由外部协议裁决并旁路内部预算（read 钩子时持 g_committed_mutex
    // 无关；钩子自主负责 HTTP 与 fail-closed，不抛异常）。
    ExternalAcquireHook acquire_hook = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_external_hooks_mutex);
        acquire_hook = g_external_acquire_hook;
    }
    if (acquire_hook != nullptr) {
        GateDecision external_decision;
        bool handled = false;
        try {
            handled = acquire_hook(requirement, external_decision);
        } catch (...) {
            handled = true;
            external_decision.status = GateStatus::rejected;
            external_decision.allowed = false;
            external_decision.reason = "外部内存调控：客户端异常，拒绝加载";
        }
        if (handled) {
            // T3：任务 token 必须随决策返回给调用方，供 cleanup 阶段 release 上传撤销。
            // rejected 时 external_acquire 已保证 token 为空；放行时保留灵枢生成的 token。
            return external_decision;
        }
    }
    std::lock_guard<std::mutex> lock(g_committed_mutex);
    const GateDecision decision = evaluate(requirement, g_committed_vram, g_committed_ram);
    if (!decision.allowed) return decision;
    g_committed_vram += requirement.vram_bytes;
    g_committed_ram += requirement.ram_bytes;
    return decision;
}

void release(const ResourceRequirement& requirement) {
    std::lock_guard<std::mutex> lock(g_committed_mutex);
    g_committed_vram = requirement.vram_bytes > g_committed_vram
                           ? 0
                           : g_committed_vram - requirement.vram_bytes;
    g_committed_ram = requirement.ram_bytes > g_committed_ram
                          ? 0
                          : g_committed_ram - requirement.ram_bytes;
}

void set_external_acquire_hook(ExternalAcquireHook hook) {
    std::lock_guard<std::mutex> lock(g_external_hooks_mutex);
    g_external_acquire_hook = hook;
}

void set_external_release_hook(ExternalReleaseHook hook) {
    std::lock_guard<std::mutex> lock(g_external_hooks_mutex);
    g_external_release_hook = hook;
}

void release_external_token(const std::string& task_token) {
    if (task_token.empty()) {
        return;
    }
    ExternalReleaseHook release_hook = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_external_hooks_mutex);
        release_hook = g_external_release_hook;
    }
    if (release_hook != nullptr) {
        try {
            release_hook(task_token);
        } catch (...) {
            // 撤销失败不逃逸：仅日志，由外部侧超时回收兜底
        }
    }
}

std::pair<std::uint64_t, std::uint64_t> current_committed_bytes() {
    std::lock_guard<std::mutex> lock(g_committed_mutex);
    return {g_committed_vram, g_committed_ram};
}

} // namespace lingshu
