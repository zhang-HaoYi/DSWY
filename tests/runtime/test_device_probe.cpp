// tests/runtime/test_device_probe.cpp - device 显存/内存探测反哺测试
#include "debug/test.hpp"
#include "runtime/device/gpu_info.hpp"
#include "runtime/device/memory_info.hpp"
#include "runtime/device/nvidia_smi_probe.hpp"

#include <cstddef>
#include <string>
#include <vector>

using namespace runtime::device;

// 测试：nvidia-smi 后端名称与默认注册
DEBUG_TEST(device_probe, nvidia_smi_backend_registered) {
    NvidiaSmiProbe probe;
    DEBUG_EXPECT_STREQ(probe.backend_name().c_str(), "nvidia_smi");

    auto backends = GpuProbeService::registered_backends();
    bool found = false;
    for (const auto& name : backends) {
        if (name == "nvidia_smi") {
            found = true;
        }
    }
    DEBUG_EXPECT_TRUE(found);
}

// 测试：query_all() 在无 GPU 时优雅降级，有 GPU 时填充 vram_bytes
DEBUG_TEST(device_probe, query_all_degrades_or_fills_vram) {
    auto gpus = GpuProbeService::query_all();
    // 无 NVIDIA GPU / 无驱动 / nvidia-smi 不在 PATH 时返回空列表属正常降级。
    // 不得因空列表而失败。
    for (const auto& g : gpus) {
        DEBUG_EXPECT_TRUE(g.available);
        DEBUG_EXPECT_TRUE(g.vram_bytes > 0);
        DEBUG_EXPECT_FALSE(g.name.empty());
    }
    DEBUG_EXPECT_TRUE(true);  // 能走到此处即未崩溃
}

// 测试：NvidiaSmiProbe 直接查询同样支持优雅降级
DEBUG_TEST(device_probe, nvidia_smi_probe_query_safe) {
    NvidiaSmiProbe probe;
    auto gpus = probe.query();
    // 无论是否有 GPU，均不得抛异常或崩溃。
    DEBUG_EXPECT_TRUE(gpus.size() < 1024);
}

// 测试：系统内存可用量查询（Windows 经 GlobalMemoryStatusEx）
DEBUG_TEST(device_probe, memory_usage_query) {
    memory_usage usage = query_memory_usage();
#ifdef MYLIB_PLATFORM_WINDOWS
    DEBUG_EXPECT_TRUE(usage.valid);
    DEBUG_EXPECT_TRUE(usage.total_bytes > 0);
    DEBUG_EXPECT_TRUE(usage.available_bytes > 0);
    DEBUG_EXPECT_TRUE(usage.available_bytes <= usage.total_bytes);
#else
    // 非 Windows 平台保留接口但返回 valid=false，不崩溃即为通过。
    DEBUG_EXPECT_FALSE(usage.valid);
#endif
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
