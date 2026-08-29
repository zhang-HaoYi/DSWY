// tests/test_device.cpp - device 设备能力检测模块测试
#include "debug/test.hpp"
#include "runtime/device/device.hpp"

#include <chrono>
#include <cstddef>
#include <string>
#include <thread>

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
}

DEBUG_TEST(device, gpu_probe_register) {
    fake_probe fake;
    auto r = GpuProbeService::register_probe("fake_test", &fake);
    DEBUG_EXPECT_TRUE(r.ok());

    // 重复注册应失败
    auto dup = GpuProbeService::register_probe("fake_test", &fake);
    DEBUG_EXPECT_FALSE(dup.ok());

    auto gpus = GpuProbeService::query_all();
    size_t count = 0;
    for (const auto& g : gpus) if (g.name == "Fake GPU") ++count;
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

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}