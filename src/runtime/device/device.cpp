// device.cpp - 设备能力检测统一入口实现

#include "runtime/device/device.hpp"

#include <mutex>
#include <string>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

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

// 从 Windows 运行时 API 读取真实 OS 版本，不使用编译期宏拼装。
// RtlGetVersion 不受 manifest 兼容性 shielding 影响；经 GetProcAddress 取得函数指针，
// 不引入新的链接依赖（ntdll 常驻进程，kernel32 已在平台库中链接）。
std::string detect_os_version() {
#if defined(_WIN32)
    // RTL_OSVERSIONINFOW 的最小等价布局，避免引入 winternl.h 与 windows.h 的定义冲突。
    struct rtl_os_version_info_w {
        ULONG dwOSVersionInfoSize;
        ULONG dwMajorVersion;
        ULONG dwMinorVersion;
        ULONG dwBuildNumber;
        ULONG dwPlatformId;
        WCHAR szCSDVersion[128];
    };
    using RtlGetVersionFn = LONG(WINAPI*)(rtl_os_version_info_w*);

    HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr) return std::string();
    auto fn = reinterpret_cast<RtlGetVersionFn>(::GetProcAddress(ntdll, "RtlGetVersion"));
    if (fn == nullptr) return std::string();

    rtl_os_version_info_w ver{};
    ver.dwOSVersionInfoSize = sizeof(ver);
    if (fn(&ver) != 0) return std::string();
    return detail::format_os_version(ver.dwMajorVersion, ver.dwMinorVersion, ver.dwBuildNumber);
#else
    // 非 Windows 维持空口径（C7），不新增依赖。
    return std::string();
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

// 静态清单进程内只采集一次：hwinfo 每次查询都会开一轮 WMI/COM，
// 重复采集既耗时又可能与宿主 COM 生命周期冲突（T1 质量轮提示）。
const HwinfoSnapshot& cached_hwinfo_snapshot() {
    static const HwinfoSnapshot snapshot = collect_hwinfo_snapshot();
    return snapshot;
}

std::string format_mb(std::int64_t bytes) {
    if (bytes <= 0) return "0";
    return std::to_string(bytes / (1024 * 1024));
}

// 只映射 T1 已证实可信的字段；显存、CPU 缓存与利用率、GPU 频率等不可信字段一律不取。
// 电池为 Windows 桩值，data_accurate_ 无条件置 false，不信任上游标志。
void fill_static_inventory(const HwinfoSnapshot& src, StaticInventory& out) {
    out = StaticInventory{};

    out.mainboard_.valid_ = src.mainboard.valid_;
    out.mainboard_.vendor_ = src.mainboard.vendor_;
    out.mainboard_.model_ = src.mainboard.name_;

    for (const auto& d : src.disks) {
        DiskInventory item;
        item.valid_ = d.valid_;
        item.vendor_ = d.vendor_;
        item.model_ = d.model_;
        item.serial_number_ = d.serial_number_;
        item.size_bytes_ = d.size_bytes_ > 0 ? d.size_bytes_ : 0;
        item.free_bytes_ = d.free_size_bytes_ > 0 ? d.free_size_bytes_ : 0;
        out.disks_.push_back(std::move(item));
    }

    for (const auto& n : src.networks) {
        NetworkInventory item;
        item.valid_ = n.valid_;
        item.interface_index_ = n.interface_index_;
        item.description_ = n.description_;
        item.mac_ = n.mac_;
        item.ip4_ = n.ip4_;
        item.ip6_ = n.ip6_;
        out.networks_.push_back(std::move(item));
    }

    for (const auto& b : src.batteries) {
        BatteryInventoryInaccurate item;
        item.valid_ = b.valid_;
        item.data_accurate_ = false;  // 恒为 false：数据不准确
        item.model_ = b.model_;
        item.vendor_ = b.vendor_;
        item.serial_number_ = b.serial_number_;
        item.technology_ = b.technology_;
        item.energy_full_ = b.energy_full_;
        item.charging_ = b.charging_;
        out.batteries_.push_back(std::move(item));
    }

    out.valid_ = out.any_valid();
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

    out += "\n静态清单:";
    if (!inventory_.any_valid()) {
        out += " 未取到（非 Windows 或采集失败）";
    } else {
        if (inventory_.mainboard_.valid_) {
            out += "\n  - 主板: " + inventory_.mainboard_.vendor_ + " " + inventory_.mainboard_.model_;
        }
        for (const auto& d : inventory_.disks_) {
            if (!d.valid_) continue;
            out += "\n  - 磁盘: " + d.model_ +
                   " 容量=" + format_mb(d.size_bytes_) + "MB" +
                   " 剩余=" + format_mb(d.free_bytes_) + "MB";
        }
        for (const auto& n : inventory_.networks_) {
            if (!n.valid_) continue;
            out += "\n  - 网络: " + n.description_ +
                   " 接口=" + n.interface_index_ +
                   " MAC=" + n.mac_ + " IPv4=" + n.ip4_;
            if (!n.ip6_.empty()) out += " IPv6=" + n.ip6_;
        }
        for (const auto& b : inventory_.batteries_) {
            if (!b.valid_) continue;
            out += "\n  - 电池: " + b.model_ + "（数据不准确）";
        }
    }
    return out;
}

device_info query_device(const HwinfoSnapshot& snapshot) {
    device_info info;
    info.cpu = CpuProbe::query();
    info.os_name = detect_os_name();
    info.os_version = detect_os_version();
    info.gpus = GpuProbeService::query_all();
    fill_static_inventory(snapshot, info.inventory_);
    return info;
}

device_info query_device() {
    return query_device(cached_hwinfo_snapshot());
}

const device_info& cached_device() {
    static const device_info s = query_device();
    return s;
}

}  // namespace runtime::device