// device_selector.cpp - 推理框架设备选择实现
//
// 复用：
// - gpu_backend.h::select_best_backend() 平台最优后端探测
// - full_trainer::init_device() 的 RHI 初始化语义（此处复用其探测逻辑，不重复注册）

#include "AI/inference/device_selector.h"
#include "AI/network/gpu/gpu_backend.h"
#include <algorithm>

namespace AI {
namespace inference {

// 设备请求别名归一化
std::string device_selector::normalize(const std::string& req) {
    std::string r = req;
    // 转小写
    std::transform(r.begin(), r.end(), r.begin(),
                   [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    // 别名合并：rhi / gpu / dx / d3d12 → 标准名
    if (r == "rhi" || r == "gpu") r = "auto";
    else if (r == "dx" || r == "d3d12" || r == "dx12" || r == "rhi-dx" || r == "rhi-dx12") r = "rhi-dx";
    else if (r == "gl" || r == "opengl" || r == "rhi-gl") r = "rhi-gl";
    else if (r == "cpu") r = "cpu";
    // 未知请求：归一化为 auto，由 resolve 兜底
    else r = "auto";
    return r;
}

device_config device_selector::resolve(const std::string& requested) {
    device_config dev;
    std::string r = normalize(requested);

    if (r == "cpu") { dev.type = "cpu"; return dev; }
    if (r == "rhi-gl") { dev.type = "rhi-gl"; return dev; }
    if (r == "rhi-dx") { dev.type = "rhi-dx"; return dev; }

    // "auto"：探测 RHI 可用后端 → 平台最优 → 回退 CPU
    using namespace AI::network::gpu;
    gpu_backend_type best = select_best_backend();
    if (best == gpu_backend_type::directx12) {
        dev.type = "rhi-dx";
    } else if (best == gpu_backend_type::opengl) {
        dev.type = "rhi-gl";
    } else {
        dev.type = "cpu";  // 无可用 RHI 后端 → CPU 回退
    }
    return dev;
}

network::device_type device_selector::to_network_device(const device_config& dev) {
    return is_rhi(dev) ? network::device_type::GPU : network::device_type::CPU;
}

bool device_selector::is_rhi(const device_config& dev) {
    std::string r = normalize(dev.type);
    return r == "rhi-gl" || r == "rhi-dx";
}

} // namespace inference
} // namespace AI