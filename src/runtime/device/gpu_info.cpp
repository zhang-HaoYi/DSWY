// gpu_info.cpp - GPU 能力探测服务实现
//
// 维护一个可插拔的 GpuProbe 注册表。默认注册 DXGI 后端（进程内枚举静态清单）
// 为主，nvidia-smi 后端保留可注册性以兼容既有调用方；query_all 采用 DXGI 优先短路，
// 仅当 DXGI 无结果才回退其余已注册后端，避免重复报卡；后端不可用时返回空列表（优雅降级）。
// 上层模块（如 RHI）可按名称注册自己的后端以复用统一查询入口。

#include "runtime/device/gpu_info.hpp"

#include "runtime/device/dxgi_gpu_probe.hpp"
#include "runtime/device/nvidia_smi_probe.hpp"

#include <mutex>
#include <unordered_map>

namespace runtime::device {

namespace {
// 后端探测器注册表（进程级单例）
std::unordered_map<std::string, GpuProbe*>& probe_map() {
    static std::unordered_map<std::string, GpuProbe*> s;
    return s;
}
std::mutex& probe_mutex() {
    static std::mutex s;
    return s;
}

// 默认探测器（函数内静态，进程生命周期常驻）。
// 在首次需要注册表时惰性注册，避免初始化顺序问题。
DxgiGpuProbe& default_dxgi_probe() {
    static DxgiGpuProbe probe;
    return probe;
}

NvidiaSmiProbe& default_nvidia_smi_probe() {
    static NvidiaSmiProbe probe;
    return probe;
}

// 确保默认后端已注册（由 query_all / registered_backends 调用）。
// DXGI 优先：静态清单由 DXGI 供给；nvidia-smi 保留可注册性以兼容既有调用方。
void ensure_default_probes() {
    static bool registered = false;
    if (registered) {
        return;
    }
    registered = true;
    GpuProbeService::register_probe("dxgi", &default_dxgi_probe());
    GpuProbeService::register_probe("nvidia_smi", &default_nvidia_smi_probe());
}
}  // namespace

mylib::result<void> GpuProbeService::register_probe(std::string backend_name,
                                                    GpuProbe* probe) {
    if (!probe) {
        return mylib::result<void>::failure(mylib::error_code::null_pointer,
                                            "GpuProbe 为空");
    }
    std::lock_guard<std::mutex> lock(probe_mutex());
    auto& map = probe_map();
    if (map.count(backend_name) != 0) {
        return mylib::result<void>::failure(mylib::error_code::already_exists,
                                            "该 GPU 探测后端已注册: " + backend_name);
    }
    map[backend_name] = probe;
    return mylib::result<void>::success();
}

bool GpuProbeService::unregister_probe(const std::string& backend_name) {
    std::lock_guard<std::mutex> lock(probe_mutex());
    return probe_map().erase(backend_name) != 0;
}

std::vector<gpu_info> GpuProbeService::query_all() {
    ensure_default_probes();
    std::vector<gpu_info> result;
    std::lock_guard<std::mutex> lock(probe_mutex());
    auto& map = probe_map();
    // DXGI 优先：DXGI 枚举到设备时以其静态清单为准，避免与 nvidia-smi 重复报卡。
    // 仅当 DXGI 无结果（非 Windows/无驱动）才回退其余后端。
    const auto dxgi_it = map.find("dxgi");
    if (dxgi_it != map.end() && dxgi_it->second) {
        result = dxgi_it->second->query();
    }
    if (result.empty()) {
        for (const auto& [name, probe] : map) {
            if (name == "dxgi" || !probe) {
                continue;
            }
            auto extra = probe->query();
            for (auto& g : extra) {
                result.push_back(std::move(g));
            }
        }
    }
    return result;
}

std::vector<std::string> GpuProbeService::registered_backends() {
    ensure_default_probes();
    std::vector<std::string> names;
    std::lock_guard<std::mutex> lock(probe_mutex());
    names.reserve(probe_map().size());
    for (const auto& [name, probe] : probe_map()) {
        (void)probe;
        names.push_back(name);
    }
    return names;
}

}  // namespace runtime::device