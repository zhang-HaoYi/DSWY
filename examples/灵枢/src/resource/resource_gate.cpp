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

#include "commands/runtime_params.h"
#include "config/path_text.h"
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

    const bool have_gpu = snapshot.gpu_available && snapshot.total_vram_bytes > 0;
    const std::uint64_t need_vram = requirement.vram_bytes + extra_vram;
    std::uint64_t need_ram = requirement.ram_bytes + extra_ram;

    // 无 GPU 数据：按 CPU 回退口径把显存需求并入内存，显式标记降级
    if (!have_gpu && need_vram > 0) {
        need_ram += need_vram;
        decision.degraded = true;
        decision.detail += "；未检测到可用 GPU，显存需求并入内存（CPU 回退口径）";
    }

    if (!snapshot.ram_valid && !have_gpu) {
        decision.status = GateStatus::probe_error;
        decision.reason = "资源探测失败：内存与显存数据均不可用，拒绝加载";
        return decision;
    }

    if (snapshot.ram_valid && need_ram > snapshot.ram_available_bytes) {
        decision.status = GateStatus::rejected;
        decision.reason = "内存不足：可用 " + human_mib(snapshot.ram_available_bytes) +
                          "，需求 " + human_mib(need_ram) + "，拒绝加载";
        if (!snapshot.ram_valid) {
            decision.degraded = true;
        }
        return decision;
    }
    if (have_gpu && need_vram > snapshot.total_vram_bytes) {
        decision.status = GateStatus::rejected;
        decision.reason = "显存不足：可用 " + human_mib(snapshot.total_vram_bytes) +
                          "，需求 " + human_mib(need_vram) + "，拒绝加载";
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

    const auto gpus = runtime::device::GpuProbeService::query_all();
    for (const auto& gpu : gpus) {
        if (!gpu.available || !gpu.has_compute) continue;
        snapshot.total_vram_bytes += static_cast<std::uint64_t>(gpu.vram_bytes);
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
        // 目录：复用 T4 的固定内参 reader 找 gguf；文件体积单独取实际 gguf
        std::error_code dir_ec;
        for (const auto& item : fs::directory_iterator(model_path, dir_ec)) {
            if (dir_ec) break;
            if (item.is_regular_file() && item.path().extension() == ".gguf") {
                gguf_path = item.path();
                break;
            }
        }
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
    int context_length = 4096;
    int layers = 32;
    long long parsed = 0;
    if (parse_int(param_string(params, "context_length", "4096"), parsed) && parsed > 0) {
        context_length = static_cast<int>(std::min<long long>(parsed, 1000000));
    }
    if (fixed.max_context_length > 0) {
        context_length = std::min(context_length, fixed.max_context_length);
    }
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
    if (param_string(params, "mlock", "0") != "0") {
        ram += resident_weights;
    }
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

std::pair<std::uint64_t, std::uint64_t> current_committed_bytes() {
    std::lock_guard<std::mutex> lock(g_committed_mutex);
    return {g_committed_vram, g_committed_ram};
}

} // namespace lingshu
