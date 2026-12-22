// dxgi_gpu_probe.hpp - 进程内 DXGI 显卡枚举后端
//
// 说明：
//   本后端通过 CreateDXGIFactory1 / EnumAdapters1 在进程内枚举适配器，
//   从 DXGI_ADAPTER_DESC1 读取描述、VendorId、DeviceId、DedicatedVideoMemory 与 Flags。
//   显存总量取 64 位 DedicatedVideoMemory，避免 CIM Win32_VideoController.AdapterRAM
//   的 32 位截断与核显相加历史故障。软件适配器（DXGI_ADAPTER_FLAG_SOFTWARE、
//   Microsoft Basic Render Driver）与远程适配器一律滤除，保留真实独显与核显。
//
//   非 Windows 平台不链接 dxgi，默认枚举接缝为空（无效降级），不破坏 Linux 构建。
//   过滤与字段填充逻辑抽成纯函数，便于无 DXGI 环境下注入桩单测。
//
//   与 rhi 的 LUID 显存水位监视链职责分离：本后端只给静态清单，不绑定适配器上下文。

#pragma once

#include "config.hpp"
#include "runtime/device/gpu_info.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace runtime::device {

// DXGI 适配器原始描述：与平台无关的纯数据，便于注入桩测试过滤与填充逻辑
struct DxgiAdapterDesc {
    std::string description_;
    uint32_t vendor_id_ = 0;
    uint32_t device_id_ = 0;
    uint64_t dedicated_video_memory_ = 0;  // 64 位，不受 32 位截断影响
    uint32_t flags_ = 0;                   // DXGI_ADAPTER_FLAG 位掩码
    bool remote_ = false;
    uint64_t adapter_luid_ = 0;            // DXGI AdapterLuid 打包值：高 32 位 HighPart、低 32 位 LowPart；0 表示注入桩未设置
    bool virtual_adapter_ = false;         // Windows 侧 D3DKMT 识别的虚拟显示适配器；注入桩默认 false
};

// DXGI 静态清单：query_gpu_usage 的主腿结果（卡数、显存总量、是否检出 NVIDIA）
struct DxgiStaticInventory {
    int adapter_count_ = 0;
    float vram_total_mib_ = 0.0f;
    bool has_nvidia_ = false;
    bool enumeration_succeeded_ = false;
    bool environment_intercepted_ = false;  // additive 诊断：疑似环境拦截
    std::string detail_;                    // additive 诊断上下文
};

// 原始枚举接缝：返回全部适配器（含软件/远程），由调用方过滤
using DxgiAdapterEnumerator = std::function<std::vector<DxgiAdapterDesc>()>;

// 纯函数：把一条 DXGI 原始描述转换为 gpu_info；软件/远程/基本渲染驱动返回 false。
// vendor 按 VendorId 填 NVIDIA/AMD/Intel，kind 按描述与厂商填独显/核显，
// backend 填 d3d12（DXGI 是 D3D12 的枚举骨架），vram_bytes 取 64 位显存字节。
MYLIB_API bool dxgi_adapter_to_gpu_info(const DxgiAdapterDesc& desc, gpu_info& out);

// 纯函数：枚举 + 过滤 + 汇总为静态清单；枚举接缝为空返回默认无效清单。
// 枚举抛异常时置 environment_intercepted_ 与 detail_，不向外抛。
MYLIB_API DxgiStaticInventory collect_dxgi_inventory(const DxgiAdapterEnumerator& enumerate);

// 默认枚举接缝：Windows 走 CreateDXGIFactory1 / EnumAdapters1；非 Windows 返回空接缝。
MYLIB_API DxgiAdapterEnumerator default_dxgi_adapter_enumerator();

// 便利入口：用默认枚举接缝取静态清单，供 query_gpu_usage 注入。
MYLIB_API DxgiStaticInventory probe_dxgi_inventory();

// DXGI 探测后端（实现 GpuProbe 扩展点，作为 GpuProbeService 默认后端）
class MYLIB_API DxgiGpuProbe : public GpuProbe {
public:
    std::vector<gpu_info> query() const override;
    std::string backend_name() const override;
};

}  // namespace runtime::device
