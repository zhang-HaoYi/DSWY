// tests/test_device.cpp - device 设备能力检测模块测试
#include "runtime/device/device.hpp"
#include "runtime/device/hwinfo_snapshot.hpp"

// ------------------------------------------------------------------------------
// 头文件声明区（DSWY_T4_DUMP_INVENTORY 由 debug/debug_config.hpp 统一声明）
// ------------------------------------------------------------------------------
#include "debug/debug_config.hpp"
#include "debug/env.hpp"
#include "debug/test.hpp"

// ------------------------------------------------------------------------------
// 变量别名向后兼容区（旧键 MYLIB_T4_DUMP_INVENTORY 由 env.hpp 自动回退）
// ------------------------------------------------------------------------------

// ------------------------------------------------------------------------------
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ------------------------------------------------------------------------------

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <type_traits>

using namespace runtime::device;

// 测试：CPU 探测基本字段
DEBUG_TEST(device, cpu_query_basic) {
    auto info = CpuProbe::query();
    DEBUG_EXPECT_TRUE(info.hw_threads >= 1);
    DEBUG_EXPECT_TRUE(!info.vendor.empty());
}

// 测试：特性检测函数可调用
DEBUG_TEST(device, cpu_supports_api) {
    // 至少能查询，不崩溃即可
    (void)CpuProbe::supports(cpu_feature::avx2);
    (void)CpuProbe::supports(cpu_feature::avx512f);
    DEBUG_EXPECT_TRUE(true);
}

// 测试：整机设备信息查询
DEBUG_TEST(device, query_device_ok) {
    auto info = query_device();
    DEBUG_EXPECT_TRUE(info.cpu.hw_threads >= 1);
    DEBUG_EXPECT_TRUE(!info.os_name.empty());
    DEBUG_EXPECT_TRUE(info.to_string().find("CPU") != std::string::npos);
}

// 测试：缓存查询可重复调用
DEBUG_TEST(device, cached_device_ok) {
    const auto& a = cached_device();
    const auto& b = cached_device();
    DEBUG_EXPECT_TRUE(&a == &b);
}

// 测试：GPU 探测注册表（可插拔）
namespace {
class fake_probe : public GpuProbe {
public:
    std::vector<gpu_info> query() const override {
        gpu_info g;
        g.name = "Fake GPU";
        g.vendor = "Fake";
        g.kind = gpu_kind::discrete;
        g.backend = gpu_backend::vulkan;
        g.vram_bytes = 4ull * 1024 * 1024 * 1024;
        g.has_compute = true;
        g.available = true;
        return {g};
    }
    std::string backend_name() const override { return "fake"; }
};

// T4 注入缝：构造一份可信字段快照，电池故意投毒 data_accurate_=true，
// 验证映射层强制改回 false。
HwinfoSnapshot make_inventory_snapshot() {
    HwinfoSnapshot snapshot;
    snapshot.mainboard.valid_ = true;
    snapshot.mainboard.vendor_ = "ASUS";
    snapshot.mainboard.name_ = "FA608FM";

    HwinfoDiskInfo disk;
    disk.valid_ = true;
    disk.vendor_ = "Vendor";
    disk.model_ = "SSD-TEST";
    disk.serial_number_ = "SER-1";
    disk.size_bytes_ = 512ll * 1024 * 1024;
    disk.free_size_bytes_ = 128ll * 1024 * 1024;
    snapshot.disks.push_back(disk);

    HwinfoNetworkInfo net;
    net.valid_ = true;
    net.interface_index_ = "12";
    net.description_ = "Ethernet";
    net.mac_ = "AA:BB:CC:DD:EE:FF";
    net.ip4_ = "192.168.1.10";
    net.ip6_ = "::1";
    snapshot.networks.push_back(net);

    HwinfoBatteryInfoInaccurate battery;
    battery.valid_ = true;
    battery.data_accurate_ = true;  // 故意投毒：映射层必须强制改回 false
    battery.model_ = "BAT-TEST";
    battery.vendor_ = "<unknwon>";
    snapshot.batteries.push_back(battery);
    return snapshot;
}
}

DEBUG_TEST(device, gpu_probe_register) {
    fake_probe fake;
    auto r = GpuProbeService::register_probe("fake_test", &fake);
    DEBUG_EXPECT_TRUE(r.ok());

    // 重复注册应失败
    auto dup = GpuProbeService::register_probe("fake_test", &fake);
    DEBUG_EXPECT_FALSE(dup.ok());

    // T2 起 query_all 以 DXGI 枚举为准：本机有 DXGI 卡时不再汇总其它注册后端。
    // 本例口径聚焦注册 API 行为，改由 registered_backends 与直接调用 probe.query 验证，
    // 不改 GpuProbeService 实现（C1/C8）。
    auto names = GpuProbeService::registered_backends();
    size_t reg_count = 0;
    for (const auto& n : names) if (n == "fake_test") ++reg_count;
    DEBUG_EXPECT_EQ(reg_count, size_t(1));

    auto devices = fake.query();
    size_t count = 0;
    for (const auto& g : devices) if (g.name == "Fake GPU") ++count;
    DEBUG_EXPECT_EQ(count, size_t(1));

    DEBUG_EXPECT_TRUE(GpuProbeService::unregister_probe("fake_test"));
    DEBUG_EXPECT_FALSE(GpuProbeService::unregister_probe("fake_test"));
}

// 测试：性能监视器
DEBUG_TEST(device, performance_monitor) {
    PerformanceMonitor mon(16);
    for (int i = 0; i < 8; ++i) {
        mon.begin_frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        mon.end_frame();
    }
    DEBUG_EXPECT_EQ(mon.sample_count(), size_t(8));
    DEBUG_EXPECT_TRUE(mon.average_ms() > 0.0);
    DEBUG_EXPECT_TRUE(mon.min_ms() >= 0.0);
    DEBUG_EXPECT_TRUE(mon.max_ms() >= mon.average_ms() - 1e-9);

    // GPU 计时扩展点
    mon.register_gpu_timer("dummy", []() -> double { return 0.5; });
    DEBUG_EXPECT_TRUE(mon.last_gpu_ms() > 0.0);

    mon.reset();
    DEBUG_EXPECT_EQ(mon.sample_count(), size_t(0));
}

// 测试：OS 版本真实取数与纯函数格式缝（既有 6 例口径不变）
DEBUG_TEST(device, os_version_real_and_seam) {
    DEBUG_EXPECT_EQ(detail::format_os_version(10u, 0u, 26300u), std::string("10.0.26300"));
    DEBUG_EXPECT_EQ(detail::format_os_version(6u, 1u, 0u), std::string("6.1"));
    DEBUG_EXPECT_TRUE(detail::format_os_version(0u, 0u, 0u).empty());

    const auto info = query_device();
    const std::string& v = info.os_version;
#if defined(_WIN32)
    DEBUG_EXPECT_FALSE(v.empty());
    DEBUG_EXPECT_TRUE(v.find_first_not_of("0123456789.") == std::string::npos);
    DEBUG_EXPECT_TRUE(v.find('.') != std::string::npos);
    DEBUG_EXPECT_TRUE(v.front() != '.' && v.back() != '.');
    DEBUG_EXPECT_TRUE(v.find("..") == std::string::npos);
    DEBUG_EXPECT_TRUE(info.to_string().find(v) != std::string::npos);
#else
    DEBUG_EXPECT_TRUE(v.empty());
#endif
}

// 测试：基准频率纯函数缝与 x86 真机合理区间
DEBUG_TEST(device, base_freq_seam_and_x86) {
    DEBUG_EXPECT_FLOAT_EQ(detail::trusted_clock_to_ghz(3400), 3.4, 1e-9);
    DEBUG_EXPECT_FLOAT_EQ(detail::trusted_clock_to_ghz(2495), 2.495, 1e-9);
    DEBUG_EXPECT_FLOAT_EQ(detail::trusted_clock_to_ghz(0), 0.0, 1e-9);
    DEBUG_EXPECT_FLOAT_EQ(detail::trusted_clock_to_ghz(50), 0.0, 1e-9);
    DEBUG_EXPECT_FLOAT_EQ(detail::trusted_clock_to_ghz(20000), 0.0, 1e-9);

    const auto cpu = CpuProbe::query();
    if (cpu.arch == cpu_arch::x86_64 || cpu.arch == cpu_arch::x86_32) {
        DEBUG_EXPECT_TRUE(cpu.base_freq_ghz > 0.5);
        DEBUG_EXPECT_TRUE(cpu.base_freq_ghz < 10.0);
        DEBUG_EXPECT_TRUE(cpu.to_string().find("GHz") != std::string::npos);
    } else {
        DEBUG_EXPECT_FLOAT_EQ(cpu.base_freq_ghz, 0.0, 1e-9);
    }
}

// 测试：ARM brand 填充纯函数缝与 x86 隔离（不依赖真机 ARM）
DEBUG_TEST(device, arm_brand_seam) {
    DEBUG_EXPECT_EQ(detail::arm_brand_from_model_name("  Qualcomm   Snapdragon  X Elite \t"),
                    std::string("Qualcomm Snapdragon X Elite"));
    DEBUG_EXPECT_TRUE(detail::arm_brand_from_model_name("   ").empty());

    cpu_info arm;
    arm.arch = cpu_arch::arm_64;
    detail::fill_arm_brand(arm, "  ARM   Cortex-X4  ");
    DEBUG_EXPECT_EQ(arm.brand, std::string("ARM Cortex-X4"));
    DEBUG_EXPECT_TRUE(arm.to_string().find("ARM Cortex-X4") != std::string::npos);

    cpu_info x86;
    x86.arch = cpu_arch::x86_64;
    detail::fill_arm_brand(x86, "Should Not Apply");
    DEBUG_EXPECT_TRUE(x86.brand.empty());
}

// 测试：GPU kind/backend 经整机 to_string 透出（字段由 T2 DXGI 后端供给，本轮不改 T2 文件）
DEBUG_TEST(device, gpu_kind_backend_to_string) {
    device_info info;
    gpu_info g;
    g.name = "Probe GPU";
    g.vendor = "NVIDIA";
    g.kind = gpu_kind::discrete;
    g.backend = gpu_backend::d3d12;
    g.vram_bytes = 8ull * 1024 * 1024 * 1024;
    g.available = true;
    info.gpus.push_back(g);

    const std::string text = info.to_string();
    DEBUG_EXPECT_TRUE(text.find("独显") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("D3D12") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("8192MB") != std::string::npos);
}

// T4 静态清单：既有四字段布局与语义不变，新字段位于末尾（additive）
DEBUG_TEST(device, static_inventory_additive_layout) {
    static_assert(std::is_same_v<decltype(device_info::cpu), cpu_info>);
    static_assert(std::is_same_v<decltype(device_info::gpus), std::vector<gpu_info>>);
    static_assert(std::is_same_v<decltype(device_info::os_name), std::string>);
    static_assert(std::is_same_v<decltype(device_info::os_version), std::string>);
    static_assert(std::is_same_v<decltype(device_info::inventory_), StaticInventory>);
    static_assert(std::is_same_v<decltype(BatteryInventoryInaccurate::data_accurate_), bool>);

    cpu_info cpu;
    cpu.vendor = "LegacyVendor";
    gpu_info gpu;
    gpu.name = "Legacy GPU";
    gpu.available = true;
    std::vector<gpu_info> gpus{gpu};
    device_info legacy{cpu, gpus, "Windows", "10.0.26300"};  // 四字段聚合初始化仍成立

    DEBUG_EXPECT_EQ(legacy.os_name, std::string("Windows"));
    DEBUG_EXPECT_EQ(legacy.os_version, std::string("10.0.26300"));
    DEBUG_EXPECT_FALSE(legacy.inventory_.valid_);
    DEBUG_EXPECT_FALSE(legacy.inventory_.any_valid());
    const std::string text = legacy.to_string();
    DEBUG_EXPECT_TRUE(text.find("LegacyVendor") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("10.0.26300") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("静态清单: 未取到") != std::string::npos);
}

// T4 静态清单：注入快照逐字段映射与 to_string 透出
DEBUG_TEST(device, static_inventory_injected_fields) {
    const auto info = query_device(make_inventory_snapshot());
    const auto& inv = info.inventory_;
    DEBUG_EXPECT_TRUE(inv.valid_);
    DEBUG_EXPECT_TRUE(inv.any_valid());
    DEBUG_EXPECT_TRUE(inv.mainboard_.valid_);
    DEBUG_EXPECT_EQ(inv.mainboard_.vendor_, std::string("ASUS"));
    DEBUG_EXPECT_EQ(inv.mainboard_.model_, std::string("FA608FM"));

    DEBUG_EXPECT_EQ(inv.disks_.size(), size_t(1));
    DEBUG_EXPECT_TRUE(inv.disks_[0].valid_);
    DEBUG_EXPECT_EQ(inv.disks_[0].model_, std::string("SSD-TEST"));
    DEBUG_EXPECT_EQ(inv.disks_[0].size_bytes_, std::int64_t(512) * 1024 * 1024);
    DEBUG_EXPECT_EQ(inv.disks_[0].free_bytes_, std::int64_t(128) * 1024 * 1024);

    DEBUG_EXPECT_EQ(inv.networks_.size(), size_t(1));
    DEBUG_EXPECT_TRUE(inv.networks_[0].valid_);
    DEBUG_EXPECT_EQ(inv.networks_[0].interface_index_, std::string("12"));
    DEBUG_EXPECT_EQ(inv.networks_[0].mac_, std::string("AA:BB:CC:DD:EE:FF"));
    DEBUG_EXPECT_EQ(inv.networks_[0].ip4_, std::string("192.168.1.10"));
    DEBUG_EXPECT_EQ(inv.networks_[0].ip6_, std::string("::1"));

    // 既有字段语义不变：注入缝只影响静态清单
    DEBUG_EXPECT_TRUE(info.cpu.hw_threads >= 1);
    DEBUG_EXPECT_FALSE(info.os_name.empty());

    const std::string text = info.to_string();
    DEBUG_EXPECT_TRUE(text.find("主板: ASUS FA608FM") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("SSD-TEST") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("512MB") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("128MB") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("AA:BB:CC:DD:EE:FF") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("192.168.1.10") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("数据不准确") != std::string::npos);
}

// T4 静态清单：无效缝与非 Windows valid=false 口径（C7）
DEBUG_TEST(device, static_inventory_invalid_seam_and_platform) {
    const HwinfoSnapshot empty;
    const auto injected = query_device(empty);
    DEBUG_EXPECT_FALSE(injected.inventory_.valid_);
    DEBUG_EXPECT_FALSE(injected.inventory_.any_valid());
    DEBUG_EXPECT_TRUE(injected.inventory_.mainboard_.model_.empty());
    DEBUG_EXPECT_TRUE(injected.inventory_.disks_.empty());
    DEBUG_EXPECT_TRUE(injected.inventory_.networks_.empty());
    DEBUG_EXPECT_TRUE(injected.inventory_.batteries_.empty());
    DEBUG_EXPECT_TRUE(injected.to_string().find("静态清单: 未取到") != std::string::npos);
#if !defined(_WIN32)
    const auto real = query_device();
    DEBUG_EXPECT_FALSE(real.inventory_.valid_);
    DEBUG_EXPECT_FALSE(real.inventory_.any_valid());
#endif
}

// T4 静态清单：电池不准确标志恒为 false，注入投毒也不得翻转
DEBUG_TEST(device, static_inventory_battery_inaccurate_marker) {
    const auto snapshot = make_inventory_snapshot();
    DEBUG_EXPECT_TRUE(snapshot.batteries.front().data_accurate_);
    const auto info = query_device(snapshot);
    DEBUG_EXPECT_EQ(info.inventory_.batteries_.size(), size_t(1));
    const auto& battery = info.inventory_.batteries_.front();
    DEBUG_EXPECT_TRUE(battery.valid_);
    DEBUG_EXPECT_FALSE(battery.data_accurate_);
    DEBUG_EXPECT_EQ(battery.model_, std::string("BAT-TEST"));
    DEBUG_EXPECT_TRUE(info.to_string().find("数据不准确") != std::string::npos);
#if defined(_WIN32)
    const auto real = query_device();
    for (const auto& b : real.inventory_.batteries_) {
        DEBUG_EXPECT_FALSE(b.data_accurate_);
    }
#endif
}

// T4 静态清单：真机取数旁证；设置 DSWY_T4_DUMP_INVENTORY=1 时打印读数供对照表取证
DEBUG_TEST(device, static_inventory_real_machine) {
    const auto info = query_device();
    const auto& inv = info.inventory_;
    DEBUG_EXPECT_TRUE(info.to_string().find("静态清单") != std::string::npos);
    if (inv.any_valid()) {
        DEBUG_EXPECT_TRUE(inv.mainboard_.valid_ || !inv.disks_.empty() || !inv.networks_.empty());
    }
    for (const auto& b : inv.batteries_) {
        DEBUG_EXPECT_FALSE(b.data_accurate_);
    }

    if (mylib::debug::env_on(DSWY_T4_DUMP_INVENTORY)) {
        std::cout << "[t4-inventory] valid=" << inv.valid_
                  << " mainboard=" << inv.mainboard_.vendor_ << ":" << inv.mainboard_.model_ << "\n";
        for (const auto& d : inv.disks_) {
            std::cout << "[t4-inventory] disk valid=" << d.valid_
                      << " model=" << d.model_ << " vendor=" << d.vendor_
                      << " serial=" << d.serial_number_
                      << " size_mb=" << d.size_bytes_ / (1024 * 1024)
                      << " free_mb=" << d.free_bytes_ / (1024 * 1024) << "\n";
        }
        for (const auto& n : inv.networks_) {
            std::cout << "[t4-inventory] net valid=" << n.valid_
                      << " if=" << n.interface_index_ << " desc=" << n.description_
                      << " mac=" << n.mac_ << " ip4=" << n.ip4_ << " ip6=" << n.ip6_ << "\n";
        }
        for (const auto& b : inv.batteries_) {
            std::cout << "[t4-inventory] battery valid=" << b.valid_
                      << " data_accurate=" << b.data_accurate_ << " model=" << b.model_
                      << " vendor=" << b.vendor_ << " serial=" << b.serial_number_
                      << " tech=" << b.technology_ << " energy_full=" << b.energy_full_
                      << " charging=" << b.charging_ << "\n";
        }
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}