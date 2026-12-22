// tests/runtime/test_dxgi_gpu_probe.cpp - DXGI 显卡枚举后端单元测试
//
// 过滤与字段填充走纯函数缝，枚举走可注入接缝；真机冒烟用例在 Windows 上打印
// 逐卡原始描述与过滤后字段，供对照实测表取证。非 Windows 分支只断言无效降级。
#include "debug/test.hpp"
#include "runtime/device/dxgi_gpu_probe.hpp"
#include "runtime/device/gpu_discovery.hpp"
#include "runtime/device/gpu_info.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace runtime::device;

namespace {

// 构造一条真实独显描述（NVIDIA，8 GiB 显存，验证 64 位不被截断）
DxgiAdapterDesc nvidia_adapter() {
    DxgiAdapterDesc desc;
    desc.description_ = "NVIDIA GeForce RTX 4070";
    desc.vendor_id_ = 0x10DEu;
    desc.device_id_ = 0x2786u;
    desc.dedicated_video_memory_ = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    desc.flags_ = 0u;
    return desc;
}

// 构造一条 Intel 核显描述（真实适配器，应保留并标 integrated）
DxgiAdapterDesc intel_igpu_adapter() {
    DxgiAdapterDesc desc;
    desc.description_ = "Intel(R) UHD Graphics 770";
    desc.vendor_id_ = 0x8086u;
    desc.device_id_ = 0xA7C0u;
    desc.dedicated_video_memory_ = 128ULL * 1024ULL * 1024ULL;
    desc.flags_ = 0u;
    return desc;
}

}  // namespace

// 测试：软件适配器（DXGI_ADAPTER_FLAG_SOFTWARE）被滤除
DEBUG_TEST(dxgi_gpu_probe, software_adapter_filtered) {
    DxgiAdapterDesc desc = nvidia_adapter();
    desc.flags_ = 0x2u;
    gpu_info info;
    DEBUG_EXPECT_FALSE(dxgi_adapter_to_gpu_info(desc, info));
    DEBUG_EXPECT_TRUE(info.name.empty());
}

// 测试：Microsoft Basic Render Driver 被滤除
DEBUG_TEST(dxgi_gpu_probe, basic_render_driver_filtered) {
    DxgiAdapterDesc desc = nvidia_adapter();
    desc.description_ = "Microsoft Basic Render Driver";
    gpu_info info;
    DEBUG_EXPECT_FALSE(dxgi_adapter_to_gpu_info(desc, info));
}

// 测试：远程适配器被滤除（flags 远程位与 remote_ 字段两条口径）
DEBUG_TEST(dxgi_gpu_probe, remote_adapter_filtered) {
    DxgiAdapterDesc desc = nvidia_adapter();
    desc.flags_ = 0x1u;
    gpu_info info;
    DEBUG_EXPECT_FALSE(dxgi_adapter_to_gpu_info(desc, info));

    DxgiAdapterDesc desc2 = nvidia_adapter();
    desc2.remote_ = true;
    gpu_info info2;
    DEBUG_EXPECT_FALSE(dxgi_adapter_to_gpu_info(desc2, info2));
}

// 测试：真实独显字段填充正确，8 GiB 显存不被 32 位截断
DEBUG_TEST(dxgi_gpu_probe, discrete_fields_and_64bit_vram) {
    const DxgiAdapterDesc desc = nvidia_adapter();
    gpu_info info;
    DEBUG_EXPECT_TRUE(dxgi_adapter_to_gpu_info(desc, info));
    DEBUG_EXPECT_STREQ(info.name.c_str(), "NVIDIA GeForce RTX 4070");
    DEBUG_EXPECT_STREQ(info.vendor.c_str(), "NVIDIA");
    DEBUG_EXPECT_EQ(static_cast<int>(info.kind), static_cast<int>(gpu_kind::discrete));
    DEBUG_EXPECT_EQ(static_cast<int>(info.backend), static_cast<int>(gpu_backend::d3d12));
    DEBUG_EXPECT_TRUE(info.available);
    DEBUG_EXPECT_EQ(info.vram_bytes, static_cast<std::size_t>(8ULL * 1024ULL * 1024ULL * 1024ULL));
    DEBUG_EXPECT_FALSE(info.vram_bytes == static_cast<std::size_t>(4095ULL * 1024ULL));
    DEBUG_EXPECT_FALSE(info.vram_bytes == static_cast<std::size_t>(4608ULL * 1024ULL));
}

// 测试：核显字段填充为 integrated，vendor=Intel
DEBUG_TEST(dxgi_gpu_probe, integrated_igpu_fields) {
    const DxgiAdapterDesc desc = intel_igpu_adapter();
    gpu_info info;
    DEBUG_EXPECT_TRUE(dxgi_adapter_to_gpu_info(desc, info));
    DEBUG_EXPECT_STREQ(info.vendor.c_str(), "Intel");
    DEBUG_EXPECT_EQ(static_cast<int>(info.kind), static_cast<int>(gpu_kind::integrated));
    DEBUG_EXPECT_EQ(static_cast<int>(info.backend), static_cast<int>(gpu_backend::d3d12));
}

// 测试：AMD 独显与 AMD 核显的 kind 区分
DEBUG_TEST(dxgi_gpu_probe, amd_vendor_and_kind) {
    DxgiAdapterDesc dgpu;
    dgpu.description_ = "AMD Radeon RX 7800 XT";
    dgpu.vendor_id_ = 0x1002u;
    dgpu.dedicated_video_memory_ = 16ULL * 1024ULL * 1024ULL * 1024ULL;
    gpu_info dinfo;
    DEBUG_EXPECT_TRUE(dxgi_adapter_to_gpu_info(dgpu, dinfo));
    DEBUG_EXPECT_STREQ(dinfo.vendor.c_str(), "AMD");
    DEBUG_EXPECT_EQ(static_cast<int>(dinfo.kind), static_cast<int>(gpu_kind::discrete));

    const DxgiAdapterDesc igpu = intel_igpu_adapter();
    gpu_info iinfo;
    DEBUG_EXPECT_TRUE(dxgi_adapter_to_gpu_info(igpu, iinfo));
    DEBUG_EXPECT_EQ(static_cast<int>(iinfo.kind), static_cast<int>(gpu_kind::integrated));
}

// 测试：AMD 移动核显 Radeon(TM) 610M 按实义标 integrated（真机回归）
DEBUG_TEST(dxgi_gpu_probe, amd_mobile_igpu_is_integrated) {
    DxgiAdapterDesc desc;
    desc.description_ = "AMD Radeon(TM) 610M";
    desc.vendor_id_ = 0x1002u;
    desc.device_id_ = 0x13c0u;
    desc.dedicated_video_memory_ = 506896384ULL;
    gpu_info info;
    DEBUG_EXPECT_TRUE(dxgi_adapter_to_gpu_info(desc, info));
    DEBUG_EXPECT_STREQ(info.vendor.c_str(), "AMD");
    DEBUG_EXPECT_EQ(static_cast<int>(info.kind), static_cast<int>(gpu_kind::integrated));
}

// 测试：collect_dxgi_inventory 汇总卡数/显存总量/是否 NVIDIA，并滤除软件适配器
DEBUG_TEST(dxgi_gpu_probe, collect_inventory_filters_and_sums) {
    const DxgiAdapterEnumerator enumerate = []() -> std::vector<DxgiAdapterDesc> {
        std::vector<DxgiAdapterDesc> adapters;
        adapters.push_back(nvidia_adapter());
        adapters.push_back(intel_igpu_adapter());
        DxgiAdapterDesc software = nvidia_adapter();
        software.flags_ = 0x2u;
        adapters.push_back(software);
        return adapters;
    };
    const DxgiStaticInventory inv = collect_dxgi_inventory(enumerate);
    DEBUG_EXPECT_TRUE(inv.enumeration_succeeded_);
    DEBUG_EXPECT_FALSE(inv.environment_intercepted_);
    DEBUG_EXPECT_EQ(inv.adapter_count_, 2);
    DEBUG_EXPECT_TRUE(inv.has_nvidia_);
    DEBUG_EXPECT_FLOAT_EQ(inv.vram_total_mib_, 8.0f * 1024.0f + 128.0f, 0.5f);
}

// 测试：枚举接缝为空时返回无效清单，不抛异常
DEBUG_TEST(dxgi_gpu_probe, empty_enumerator_is_invalid) {
    const DxgiStaticInventory inv = collect_dxgi_inventory(DxgiAdapterEnumerator{});
    DEBUG_EXPECT_FALSE(inv.enumeration_succeeded_);
    DEBUG_EXPECT_EQ(inv.adapter_count_, 0);
    DEBUG_EXPECT_FALSE(inv.has_nvidia_);
}

// 测试：枚举抛异常时降级为可辨识诊断，不向外抛
DEBUG_TEST(dxgi_gpu_probe, enumerator_exception_degrades_with_diagnostic) {
    const DxgiAdapterEnumerator enumerate = []() -> std::vector<DxgiAdapterDesc> {
        throw std::runtime_error("simulated dxgi failure");
    };
    const DxgiStaticInventory inv = collect_dxgi_inventory(enumerate);
    DEBUG_EXPECT_TRUE(inv.environment_intercepted_);
    DEBUG_EXPECT_FALSE(inv.enumeration_succeeded_);
    DEBUG_EXPECT_TRUE(inv.detail_.find("DXGI") != std::string::npos);
}

// 测试：DxgiGpuProbe 后端名固定 dxgi，query 不抛异常
DEBUG_TEST(dxgi_gpu_probe, probe_backend_name_and_safe_query) {
    DxgiGpuProbe probe;
    DEBUG_EXPECT_STREQ(probe.backend_name().c_str(), "dxgi");
    bool threw = false;
    std::vector<gpu_info> gpus;
    try {
        gpus = probe.query();
    } catch (...) {
        threw = true;
    }
    DEBUG_EXPECT_FALSE(threw);
    DEBUG_EXPECT_TRUE(gpus.size() < 1024);
}

// 测试：默认后端已注册 dxgi，且 nvidia_smi 仍可注册（兼容既有调用方）
DEBUG_TEST(dxgi_gpu_probe, dxgi_default_registered) {
    const auto backends = GpuProbeService::registered_backends();
    bool has_dxgi = false;
    bool has_nvidia_smi = false;
    for (const auto& name : backends) {
        if (name == "dxgi") has_dxgi = true;
        if (name == "nvidia_smi") has_nvidia_smi = true;
    }
    DEBUG_EXPECT_TRUE(has_dxgi);
    DEBUG_EXPECT_TRUE(has_nvidia_smi);
}

// 测试：additive 诊断——nvidia-smi 未定位时给出信号，但不改 probe_failed
DEBUG_TEST(dxgi_gpu_probe, smi_not_located_diagnostic_only) {
    DxgiStaticInventory inv;
    inv.adapter_count_ = 1;
    inv.vram_total_mib_ = 8151.0f;
    inv.has_nvidia_ = true;
    inv.enumeration_succeeded_ = true;
    gpu_discovery_io io;
    io.probe_dxgi_ = [inv]() -> DxgiStaticInventory { return inv; };
    io.locate_smi = []() -> std::string { return std::string(); };

    const gpu_usage usage = query_gpu_usage(io);
    DEBUG_EXPECT_EQ(usage.device_count, 1);
    DEBUG_EXPECT_FALSE(usage.probe_failed);
    DEBUG_EXPECT_TRUE(usage.nvidia_driver_detected_);
    DEBUG_EXPECT_TRUE(usage.diagnostic_detail_.find("nvidia-smi 未定位") != std::string::npos);
}

// 测试：虚拟显示适配器（D3DKMT 间接显示设备）被滤除
DEBUG_TEST(dxgi_gpu_probe, virtual_adapter_filtered) {
    DxgiAdapterDesc desc = nvidia_adapter();
    desc.virtual_adapter_ = true;
    gpu_info info;
    DEBUG_EXPECT_FALSE(dxgi_adapter_to_gpu_info(desc, info));
}

// 测试：相同 LUID 的重复条目按 LUID 去重；真实同型号多卡 LUID 不同，不会被误折叠
DEBUG_TEST(dxgi_gpu_probe, same_luid_duplicates_deduped) {
    const DxgiAdapterEnumerator enumerate = []() -> std::vector<DxgiAdapterDesc> {
        std::vector<DxgiAdapterDesc> adapters;
        for (int i = 0; i < 3; ++i) {
            DxgiAdapterDesc amd;
            amd.description_ = "AMD Radeon(TM) 610M";
            amd.vendor_id_ = 0x1002u;
            amd.device_id_ = 0x13c0u;
            amd.dedicated_video_memory_ = 506896384ULL;
            amd.adapter_luid_ = 0x2001u;
            adapters.push_back(amd);
        }
        return adapters;
    };
    const DxgiStaticInventory inv = collect_dxgi_inventory(enumerate);
    DEBUG_EXPECT_TRUE(inv.enumeration_succeeded_);
    DEBUG_EXPECT_EQ(inv.adapter_count_, 1);
    DEBUG_EXPECT_FLOAT_EQ(inv.vram_total_mib_, 483.4140625f, 0.5f);
}

// 测试：3 条 AMD 610M（1 物理 + 2 虚拟复用宿主描述）+ 1 条 NVIDIA，应只保留 2 卡
DEBUG_TEST(dxgi_gpu_probe, three_amd_clones_plus_nvidia_yields_two) {
    const DxgiAdapterEnumerator enumerate = []() -> std::vector<DxgiAdapterDesc> {
        std::vector<DxgiAdapterDesc> adapters;
        DxgiAdapterDesc nvidia = nvidia_adapter();
        nvidia.adapter_luid_ = 0x1001u;
        adapters.push_back(nvidia);
        const uint64_t amd_luids[3] = {0x2001u, 0x2002u, 0x2003u};
        for (int i = 0; i < 3; ++i) {
            DxgiAdapterDesc amd;
            amd.description_ = "AMD Radeon(TM) 610M";
            amd.vendor_id_ = 0x1002u;
            amd.device_id_ = 0x13c0u;
            amd.dedicated_video_memory_ = 506896384ULL;
            amd.adapter_luid_ = amd_luids[i];
            amd.virtual_adapter_ = (i != 0);
            adapters.push_back(amd);
        }
        return adapters;
    };
    const DxgiStaticInventory inv = collect_dxgi_inventory(enumerate);
    DEBUG_EXPECT_TRUE(inv.enumeration_succeeded_);
    DEBUG_EXPECT_EQ(inv.adapter_count_, 2);
    DEBUG_EXPECT_TRUE(inv.has_nvidia_);
    DEBUG_EXPECT_FLOAT_EQ(inv.vram_total_mib_, 8192.0f + 483.4140625f, 0.5f);
}

// 真机冒烟：打印逐卡原始描述与过滤后字段，作为对照实测表取证来源。
// 非 Windows 上默认接缝为空，只打印降级信息，不做真值断言。
DEBUG_TEST(dxgi_gpu_probe, live_enumeration_smoke) {
    const DxgiAdapterEnumerator enumerate = default_dxgi_adapter_enumerator();
    if (!enumerate) {
        std::cout << "[dxgi live] non-Windows: no DXGI backend, degraded" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    const auto adapters = enumerate();
    std::cout << "[dxgi live] raw_adapters=" << adapters.size() << std::endl;
    int kept_count = 0;
    for (const auto& desc : adapters) {
        gpu_info info;
        const bool kept = dxgi_adapter_to_gpu_info(desc, info);
        std::cout << "[dxgi live] raw name=" << desc.description_
                  << " vendor_id=0x" << std::hex << desc.vendor_id_ << std::dec
                  << " device_id=0x" << std::hex << desc.device_id_ << std::dec
                  << " dedicated_bytes=" << desc.dedicated_video_memory_
                  << " luid=0x" << std::hex << desc.adapter_luid_ << std::dec
                  << " flags=" << desc.flags_ << " remote=" << (desc.remote_ ? 1 : 0)
                  << " virtual=" << (desc.virtual_adapter_ ? 1 : 0)
                  << " kept=" << (kept ? 1 : 0)
                  << " -> vendor=" << info.vendor
                  << " kind=" << static_cast<int>(info.kind)
                  << " backend=" << static_cast<int>(info.backend)
                  << " vram_bytes=" << info.vram_bytes << std::endl;
        if (kept) {
            ++kept_count;
            DEBUG_EXPECT_TRUE(info.available);
            DEBUG_EXPECT_FALSE(info.name.empty());
            DEBUG_EXPECT_TRUE(info.vram_bytes > 0);
        }
    }
    const DxgiStaticInventory inv = collect_dxgi_inventory(enumerate);
    DEBUG_EXPECT_EQ(inv.adapter_count_, kept_count);
    std::cout << "[dxgi live] inventory adapters=" << inv.adapter_count_
              << " vram_mib=" << inv.vram_total_mib_
              << " nvidia=" << (inv.has_nvidia_ ? 1 : 0)
              << " succeeded=" << (inv.enumeration_succeeded_ ? 1 : 0) << std::endl;
}

int main(int argc, char** argv) {
    const auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
