// device.cpp - 设备能力检测统一入口实现

#include "runtime/device/device.hpp"

#include <mutex>
#include <string>

namespace runtime::device {

namespace {

// 获取操作系统名称（编译时宏）
std::string detect_os_name() {
#if defined(_WIN32) || defined(_WIN64)
    return "Windows";
#elif defined(__APPLE__) || defined(__MACH__)
    return "macOS";
#elif defined(__ANDROID__)
    return "Android";
#elif defined(__linux__) || defined(__gnu_linux__)
    return "Linux";
#elif defined(__FreeBSD__)
    return "FreeBSD";
#elif defined(__unix__)
    return "Unix";
#else
    return "Unknown";
#endif
}

const char* kind_name(gpu_kind k) {
    switch (k) {
        case gpu_kind::integrated: return "集显";
        case gpu_kind::discrete:   return "独显";
        case gpu_kind::software:   return "软件渲染";
        case gpu_kind::virtualized:return "虚拟GPU";
        case gpu_kind::unknown:    break;
    }
    return "未知";
}

const char* backend_name(gpu_backend b) {
    switch (b) {
        case gpu_backend::vulkan:  return "Vulkan";
        case gpu_backend::d3d11:   return "D3D11";
        case gpu_backend::d3d12:   return "D3D12";
        case gpu_backend::opengl:  return "OpenGL";
        case gpu_backend::metal:   return "Metal";
        case gpu_backend::opencl:  return "OpenCL";
        case gpu_backend::none:    break;
    }
    return "None";
}

}  // namespace

// device_info 语义化描述
std::string device_info::to_string() const {
    std::string out = cpu.to_string();
    out += "\nOS: " + os_name;
    if (!os_version.empty()) out += " " + os_version;
    out += "\nGPU 数量: " + std::to_string(gpus.size());
    for (const auto& g : gpus) {
        if (!g.available) continue;
        out += "\n  - " + g.name +
               (g.vendor.empty() ? "" : (" (" + g.vendor + ")")) +
               " [" + kind_name(g.kind) + ", 后端=" + backend_name(g.backend) + "]";
        if (g.vram_bytes > 0) {
            out += ", 显存=" + std::to_string(g.vram_bytes / (1024 * 1024)) + "MB";
        }
        if (g.has_compute) out += ", 支持计算";
    }
    if (gpus.empty()) out += " (未探测到；可注册 GpuProbe)";
    return out;
}

device_info query_device() {
    device_info info;
    info.cpu = CpuProbe::query();
    info.os_name = detect_os_name();
    info.gpus = GpuProbeService::query_all();
    return info;
}

const device_info& cached_device() {
    static const device_info s = query_device();
    return s;
}

}  // namespace runtime::device