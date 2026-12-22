// dxgi_gpu_probe.cpp - 进程内 DXGI 显卡枚举后端实现
//
// 实现要点：枚举走 DXGI COM 接口，过滤与填充走纯函数；非 Windows 分支不引用
// dxgi.h，也不链接 dxgi.lib，默认接缝为空，DxgiGpuProbe 返回空列表优雅降级。

#include "runtime/device/dxgi_gpu_probe.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <dxgi.h>
#endif

namespace runtime::device {
namespace {

// DXGI_ADAPTER_FLAG_REMOTE = 1, DXGI_ADAPTER_FLAG_SOFTWARE = 2。
// 在纯函数侧用本地常量，避免非 Windows 编译依赖 dxgi.h。
constexpr uint32_t kDxgiAdapterFlagRemote = 0x1u;
constexpr uint32_t kDxgiAdapterFlagSoftware = 0x2u;

std::string lower_copy(const std::string& value) {
    std::string out(value);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool contains_ci(const std::string& lower_haystack, const std::string& lower_needle) {
    return lower_haystack.find(lower_needle) != std::string::npos;
}

bool is_basic_render_driver(const std::string& lower_description) {
    return contains_ci(lower_description, "microsoft basic render driver") ||
           contains_ci(lower_description, "microsoft basic display adapter");
}

bool amd_mobile_integrated(const std::string& lower_description) {
    const std::size_t space = lower_description.find_last_of(" \t");
    const std::string token =
        space == std::string::npos ? lower_description : lower_description.substr(space + 1);
    // 形如 amd radeon(tm) 610m 的移动核显：末段为三位数字加 m
    if (token.size() < 4 || token.back() != 'm') {
        return false;
    }
    for (std::size_t i = 0; i + 1 < token.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(token[i]))) {
            return false;
        }
    }
    return true;
}

bool looks_integrated(const std::string& lower_description, uint32_t vendor_id) {
    if (vendor_id == 0x8086u) {
        return contains_ci(lower_description, "graphics") ||
               contains_ci(lower_description, "iris");
    }
    if (vendor_id == 0x1002u) {
        // AMD 核显名为 Radeon Graphics 或 Radeon(TM) 610M；独显带 RX / PRO / XT 后缀。
        if (contains_ci(lower_description, " rx ") ||
            contains_ci(lower_description, " pro ") ||
            contains_ci(lower_description, " xt")) {
            return false;
        }
        return contains_ci(lower_description, "radeon graphics") ||
               amd_mobile_integrated(lower_description);
    }
    return false;
}

float bytes_to_mib(uint64_t bytes) {
    return static_cast<float>(static_cast<double>(bytes) / 1048576.0);
}

}  // namespace

bool dxgi_adapter_to_gpu_info(const DxgiAdapterDesc& desc, gpu_info& out) {
    const std::string lower = lower_copy(desc.description_);
    if ((desc.flags_ & kDxgiAdapterFlagSoftware) != 0u ||
        (desc.flags_ & kDxgiAdapterFlagRemote) != 0u || desc.remote_ ||
        is_basic_render_driver(lower) || desc.virtual_adapter_) {
        return false;
    }
    out = gpu_info{};
    out.name = desc.description_;
    const uint64_t max_size = static_cast<uint64_t>(static_cast<std::size_t>(-1));
    out.vram_bytes = static_cast<std::size_t>(desc.dedicated_video_memory_ > max_size
                                                  ? max_size
                                                  : desc.dedicated_video_memory_);
    out.available = true;
    out.has_compute = true;
    out.backend = gpu_backend::d3d12;
    switch (desc.vendor_id_) {
        case 0x10DEu:
            out.vendor = "NVIDIA";
            out.kind = gpu_kind::discrete;
            break;
        case 0x1002u:
            out.vendor = "AMD";
            out.kind = looks_integrated(lower, desc.vendor_id_) ? gpu_kind::integrated
                                                                 : gpu_kind::discrete;
            break;
        case 0x8086u:
            out.vendor = "Intel";
            out.kind = looks_integrated(lower, desc.vendor_id_) ? gpu_kind::integrated
                                                                 : gpu_kind::discrete;
            break;
        default:
            out.vendor = "Unknown";
            out.kind = gpu_kind::unknown;
            break;
    }
    return true;
}

DxgiStaticInventory collect_dxgi_inventory(const DxgiAdapterEnumerator& enumerate) {
    DxgiStaticInventory inv;
    if (!enumerate) {
        return inv;
    }
    std::vector<DxgiAdapterDesc> adapters;
    try {
        adapters = enumerate();
    } catch (const std::exception& e) {
        inv.environment_intercepted_ = true;
        inv.detail_ = std::string("DXGI 枚举异常：") + e.what();
        return inv;
    } catch (...) {
        inv.environment_intercepted_ = true;
        inv.detail_ = "DXGI 枚举异常：未知异常";
        return inv;
    }
    inv.enumeration_succeeded_ = true;
    std::vector<uint64_t> seen_luids;
    for (const auto& desc : adapters) {
        gpu_info info;
        if (!dxgi_adapter_to_gpu_info(desc, info)) {
            continue;
        }
        // 同一 LUID 代表同一适配器；虚拟显示驱动会复用宿主 GPU 描述生成重复条目。
        // 注入桩未设置 LUID（0）时不参与去重，保持既有测试口径。
        if (desc.adapter_luid_ != 0u) {
            if (std::find(seen_luids.begin(), seen_luids.end(), desc.adapter_luid_) !=
                seen_luids.end()) {
                continue;
            }
            seen_luids.push_back(desc.adapter_luid_);
        }
        ++inv.adapter_count_;
        inv.vram_total_mib_ += bytes_to_mib(static_cast<uint64_t>(info.vram_bytes));
        if (info.vendor == "NVIDIA") {
            inv.has_nvidia_ = true;
        }
    }
    return inv;
}

#if defined(_WIN32)
namespace {

std::string wide_to_utf8(const wchar_t* text) {
    if (text == nullptr) {
        return std::string();
    }
    const int required =
        ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (required <= 1) {
        return std::string();
    }
    std::string out(static_cast<std::size_t>(required), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text, -1, &out[0], required, nullptr, nullptr);
    out.resize(static_cast<std::size_t>(required) - 1);
    return out;
}

// D3DKMT 用户态查询所需的最小 ABI 结构，布局与 Windows SDK d3dkmthk.h 一致：
// D3DKMT_HANDLE 为 UINT，KMTQAITYPE_ADAPTERTYPE 为 15。用 GetProcAddress 动态取函数，
// 不在 C++ 侧包含该 C 头文件，也不引入任何新的链接依赖。
using D3dkmtHandle = uint32_t;

struct D3dkmtOpenAdapterFromLuid {
    uint32_t low_part_;
    int32_t high_part_;
    D3dkmtHandle adapter_handle_;
};

struct D3dkmtAdapterType {
    union {
        struct {
            uint32_t render_supported_ : 1;
            uint32_t display_supported_ : 1;
            uint32_t software_device_ : 1;
            uint32_t post_device_ : 1;
            uint32_t hybrid_discrete_ : 1;
            uint32_t hybrid_integrated_ : 1;
            uint32_t indirect_display_device_ : 1;
            uint32_t reserved_ : 25;
        };
        uint32_t value_;
    };
};

struct D3dkmtQueryAdapterInfo {
    D3dkmtHandle adapter_handle_;
    int32_t type_;
    void* private_driver_data_;
    uint32_t private_driver_data_size_;
};

struct D3dkmtCloseAdapter {
    D3dkmtHandle adapter_handle_;
};

constexpr int32_t kKmtQueryAdapterInfoAdapterType = 15;  // KMTQAITYPE_ADAPTERTYPE

using OpenAdapterFromLuidFn = int32_t(__stdcall*)(const D3dkmtOpenAdapterFromLuid*);
using QueryAdapterInfoFn = int32_t(__stdcall*)(const D3dkmtQueryAdapterInfo*);
using CloseAdapterFn = int32_t(__stdcall*)(const D3dkmtCloseAdapter*);

// 用 D3DKMT 适配器类型识别虚拟显示适配器：间接显示设备（IDD）与纯软件设备
// 没有独立物理 GPU，其 DXGI 描述会复用宿主 GPU 名称，必须滤除。
// 判据边界：查询失败或函数不可用时保守返回 false（不误删真卡）。
bool is_virtual_adapter_by_luid(uint64_t packed_luid) {
    if (packed_luid == 0u) {
        return false;
    }
    HMODULE gdi_module = ::LoadLibraryA("gdi32.dll");
    if (gdi_module == nullptr) {
        return false;
    }
    auto open_fn = reinterpret_cast<OpenAdapterFromLuidFn>(
        ::GetProcAddress(gdi_module, "D3DKMTOpenAdapterFromLuid"));
    auto query_fn = reinterpret_cast<QueryAdapterInfoFn>(
        ::GetProcAddress(gdi_module, "D3DKMTQueryAdapterInfo"));
    auto close_fn = reinterpret_cast<CloseAdapterFn>(
        ::GetProcAddress(gdi_module, "D3DKMTCloseAdapter"));
    if (open_fn == nullptr || query_fn == nullptr || close_fn == nullptr) {
        ::FreeLibrary(gdi_module);
        return false;
    }
    D3dkmtOpenAdapterFromLuid open_request{};
    open_request.low_part_ = static_cast<uint32_t>(packed_luid & 0xFFFFFFFFu);
    open_request.high_part_ = static_cast<int32_t>(static_cast<uint32_t>(packed_luid >> 32));
    if (open_fn(&open_request) != 0 || open_request.adapter_handle_ == 0u) {
        ::FreeLibrary(gdi_module);
        return false;
    }
    D3dkmtAdapterType adapter_type{};
    D3dkmtQueryAdapterInfo query{};
    query.adapter_handle_ = open_request.adapter_handle_;
    query.type_ = kKmtQueryAdapterInfoAdapterType;
    query.private_driver_data_ = &adapter_type;
    query.private_driver_data_size_ = sizeof(adapter_type);
    const int32_t query_status = query_fn(&query);
    D3dkmtCloseAdapter close_request{};
    close_request.adapter_handle_ = open_request.adapter_handle_;
    close_fn(&close_request);
    ::FreeLibrary(gdi_module);
    if (query_status < 0) {
        return false;
    }
    return adapter_type.indirect_display_device_ != 0u || adapter_type.software_device_ != 0u;
}

std::vector<DxgiAdapterDesc> enumerate_windows_adapters() {
    std::vector<DxgiAdapterDesc> result;
    IDXGIFactory1* factory = nullptr;
    const HRESULT hr = ::CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr) || factory == nullptr) {
        return result;
    }
    for (UINT index = 0;; ++index) {
        IDXGIAdapter1* adapter = nullptr;
        if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (adapter != nullptr) {
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(adapter->GetDesc1(&desc))) {
                DxgiAdapterDesc item;
                item.description_ = wide_to_utf8(desc.Description);
                item.vendor_id_ = desc.VendorId;
                item.device_id_ = desc.DeviceId;
                item.dedicated_video_memory_ = static_cast<uint64_t>(desc.DedicatedVideoMemory);
                item.flags_ = desc.Flags;
                item.remote_ = (desc.Flags & DXGI_ADAPTER_FLAG_REMOTE) != 0u;
                item.adapter_luid_ =
                    (static_cast<uint64_t>(static_cast<uint32_t>(desc.AdapterLuid.HighPart)) << 32) |
                    static_cast<uint64_t>(desc.AdapterLuid.LowPart);
                item.virtual_adapter_ = is_virtual_adapter_by_luid(item.adapter_luid_);
                result.push_back(std::move(item));
            }
            adapter->Release();
        }
    }
    factory->Release();
    return result;
}

}  // namespace
#endif

DxgiAdapterEnumerator default_dxgi_adapter_enumerator() {
#if defined(_WIN32)
    return []() -> std::vector<DxgiAdapterDesc> { return enumerate_windows_adapters(); };
#else
    // 非 Windows 无 DXGI：空接缝即无效降级，collect_dxgi_inventory 返回
    // enumeration_succeeded_=false 的默认清单。
    return DxgiAdapterEnumerator{};
#endif
}

DxgiStaticInventory probe_dxgi_inventory() {
    return collect_dxgi_inventory(default_dxgi_adapter_enumerator());
}

std::vector<gpu_info> DxgiGpuProbe::query() const {
    const DxgiAdapterEnumerator enumerate = default_dxgi_adapter_enumerator();
    if (!enumerate) {
        return {};
    }
    std::vector<DxgiAdapterDesc> adapters;
    try {
        adapters = enumerate();
    } catch (...) {
        return {};
    }
    std::vector<gpu_info> result;
    std::vector<uint64_t> seen_luids;
    for (const auto& desc : adapters) {
        gpu_info info;
        if (!dxgi_adapter_to_gpu_info(desc, info)) {
            continue;
        }
        if (desc.adapter_luid_ != 0u) {
            if (std::find(seen_luids.begin(), seen_luids.end(), desc.adapter_luid_) !=
                seen_luids.end()) {
                continue;
            }
            seen_luids.push_back(desc.adapter_luid_);
        }
        result.push_back(std::move(info));
    }
    return result;
}

std::string DxgiGpuProbe::backend_name() const {
    return "dxgi";
}

}  // namespace runtime::device
