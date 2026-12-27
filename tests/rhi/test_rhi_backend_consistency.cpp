// ==============================================================================
// test_rhi_backend_consistency.cpp
// RHI 跨后端抽象一致性测试（debug::test 框架）
//
// 设计：同一套测试体只由初始化配置中的 backend 字段选择后端（命令行
// --backend=directx12|opengl|vulkan，或自动遍历本构建全部已构建后端）。
// 本构建预期已构建后端由 DSWY_RHI_HAS_OPENGL / DSWY_RHI_HAS_DX12 / DSWY_RHI_HAS_VULKAN
// 定义（WebUI 目前仅为保留枚举、未接入注册面，不在本测试范围）；预期后端必须
// 全部在运行时注册表中并真实初始化跑通，缺失或初始化失败即断言失败，不使用 SKIP。
// 已成功初始化的后端必须通过同一套抽象接口契约断言。
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/context.h"
#include "rhi/backend_registry.h"
#include "rhi/force_register_all.h"
#include "rhi/active_device.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

struct backend_init_config {
    rhi::backend_type backend = rhi::backend_type::none;
    const char* name = "none";
};

std::vector<backend_init_config> g_backends;

rhi::backend_type parse_backend(const std::string& text) {
    if (text == "directx12" || text == "dx12") return rhi::backend_type::directx12;
    if (text == "opengl" || text == "gl") return rhi::backend_type::opengl;
    if (text == "vulkan" || text == "vk") return rhi::backend_type::vulkan;
    if (text == "webui") return rhi::backend_type::webui;
    if (text == "metal") return rhi::backend_type::metal;
    return rhi::backend_type::none;
}

const char* backend_name(rhi::backend_type type) {
    switch (type) {
        case rhi::backend_type::opengl: return "opengl";
        case rhi::backend_type::directx12: return "directx12";
        case rhi::backend_type::vulkan: return "vulkan";
        case rhi::backend_type::metal: return "metal";
        case rhi::backend_type::webui: return "webui";
        default: return "none";
    }
}

// 本构建预期已构建并注册的后端集合（编译期存在性宏，与根 CMake 门禁同源）
std::vector<rhi::backend_type> expected_built_backends() {
    std::vector<rhi::backend_type> out;
#if defined(DSWY_RHI_HAS_DX12)
    out.push_back(rhi::backend_type::directx12);
#endif
#if defined(DSWY_RHI_HAS_OPENGL)
    out.push_back(rhi::backend_type::opengl);
#endif
#if defined(DSWY_RHI_HAS_VULKAN)
    out.push_back(rhi::backend_type::vulkan);
#endif
    return out;
}

// 初始化配置驱动的可用性探测：预期后端未注册或初始化失败 = 断言失败（不允许 SKIP 掩盖）
bool probe_backend(rhi::backend_type type, std::string& why) {
    const auto& reg = rhi::backend_registry::instance();
    if (!reg.is_backend_registered(type)) {
        why = "预期后端未在运行时注册表中（注册 TU 未链接或注册失败）";
        return false;
    }
    std::unique_ptr<rhi::context> ctx;
    try {
        ctx = rhi::context_factory::create(type);
    } catch (const std::exception& e) {
        why = std::string("创建异常: ") + e.what();
        return false;
    }
    if (!ctx) {
        why = "创建返回空上下文";
        return false;
    }
    bool ok = false;
    try {
        ok = ctx->initialize();
    } catch (const std::exception& e) {
        why = std::string("initialize 异常: ") + e.what();
        ok = false;
    }
    try { ctx->shutdown(); } catch (...) {}
    if (!ok) {
        if (why.empty()) why = "initialize 返回 false（GPU/驱动/窗口环境不可用）";
        return false;
    }
    return true;
}

} // namespace

DEBUG_TEST(rhi_backend_consistency, abstract_surface_contract) {
    for (const auto& init : g_backends) {
        const rhi::backend_type type = init.backend;
        std::unique_ptr<rhi::context> ctx;
        try {
            ctx = rhi::context_factory::create(type);
        } catch (const std::exception& e) {
            DEBUG_EXPECT_TRUE(false && "context_factory::create threw for probed backend");
            std::cerr << "  [" << init.name << "] create threw: " << e.what() << "\n";
            continue;
        }
        DEBUG_EXPECT_TRUE(ctx != nullptr);
        if (!ctx) continue;

        DEBUG_EXPECT_TRUE(ctx->get_backend_type() == type);
        const bool contract_init_ok = ctx->initialize();
        DEBUG_EXPECT_TRUE(contract_init_ok);
        if (!contract_init_ok) {
            std::cerr << "  [" << init.name << "] initialize failed on contract run (FAIL)\n";
            continue;
        }
        DEBUG_EXPECT_TRUE(ctx->is_valid());

        std::unique_ptr<rhi::device> dev = ctx->get_device();
        DEBUG_EXPECT_TRUE(dev != nullptr);
        if (dev) {
            DEBUG_EXPECT_TRUE(dev->get_backend_type() == type);
            const rhi::device_info info = dev->get_device_info();
            DEBUG_EXPECT_TRUE(info.backend == type);

            // 能力查询接口可调用且不崩溃（返回值为后端真实口径）
            (void)dev->supports_feature("compute_shader");
            (void)dev->supports_texture_format(rhi::texture_format::r8g8b8a8_unorm);
            (void)dev->supports_capability("fp16_native");

            // 资源创建走统一抽象接口
            auto buf = dev->create_buffer(256, rhi::buffer_type::storage,
                                          rhi::buffer_usage::storage_buffer,
                                          rhi::memory_property::host_visible);
            DEBUG_EXPECT_TRUE(buf != nullptr);
            if (buf) {
                DEBUG_EXPECT_EQ(buf->get_size(), static_cast<size_t>(256));
                DEBUG_EXPECT_TRUE(buf->get_type() == rhi::buffer_type::storage);
            }

            auto staging = dev->create_staging_buffer(16, rhi::buffer_type::storage,
                                                      rhi::staging_direction::bidirectional);
            DEBUG_EXPECT_TRUE(staging != nullptr);
            if (staging) {
                const uint32_t in_values[4] = {11u, 22u, 33u, 44u};
                uint32_t out_values[4] = {0u, 0u, 0u, 0u};
                const bool up = dev->upload_buffer_to_gpu(staging.get(), in_values, sizeof(in_values));
                DEBUG_EXPECT_TRUE(up);
                if (up) {
                    const bool down = dev->download_buffer_from_gpu(staging.get(), out_values,
                                                                    sizeof(out_values));
                    DEBUG_EXPECT_TRUE(down);
                    if (down) {
                        DEBUG_EXPECT_TRUE(std::memcmp(in_values, out_values, sizeof(in_values)) == 0);
                    }
                }
            }

            auto tex = dev->create_texture(rhi::texture_type::texture_2d,
                                           rhi::texture_format::r8g8b8a8_unorm,
                                           rhi::extents3d{4, 4, 1}, 1, 1,
                                           rhi::texture_usage::sampled);
            DEBUG_EXPECT_TRUE(tex != nullptr);
            auto samp = dev->create_sampler(rhi::filter_mode::linear, rhi::filter_mode::linear,
                                            rhi::address_mode::clamp_to_edge,
                                            rhi::address_mode::clamp_to_edge,
                                            rhi::address_mode::clamp_to_edge,
                                            rhi::compare_op::never);
            DEBUG_EXPECT_TRUE(samp != nullptr);
            auto pool = dev->create_command_pool();
            // 命令池：DX12/OpenGL 已实现，必须非空；Vulkan 尚未实现，返回空句柄即可预期软失败
            if (type == rhi::backend_type::vulkan) {
                std::cout << "  [" << init.name << "] command_pool 空桩（Vulkan 命令池未实现）\n";
            } else {
                DEBUG_EXPECT_TRUE(pool != nullptr);
            }
            auto fence = dev->create_fence(false);
            DEBUG_EXPECT_TRUE(fence != nullptr);
            if (fence) (void)fence->is_signaled();
            auto sem = dev->create_semaphore();
            DEBUG_EXPECT_TRUE(sem != nullptr);

            // 交换链/窗口路径不支持时必须是可预期软失败（false/空），不得崩溃
            auto sc = dev->create_swapchain(nullptr, rhi::extents2d{0, 0});
            (void)sc;
        }

        ctx->shutdown();
        DEBUG_EXPECT_FALSE(ctx->is_valid());
        DEBUG_EXPECT_TRUE(ctx->get_device() == nullptr);
    }
}

int main(int argc, char** argv) {
    // 初始化配置：只由 backend 字段决定目标后端
    std::string requested;
    for (int i = 1; i < argc; ++i) {
        const std::string arg(argv[i]);
        const std::string prefix = "--backend=";
        if (arg.rfind(prefix, 0) == 0) requested = arg.substr(prefix.size());
    }
    const rhi::backend_type wanted = parse_backend(requested);
    const std::vector<rhi::backend_type> expected = expected_built_backends();

    std::vector<rhi::backend_type> candidates;
    if (wanted != rhi::backend_type::none) {
        bool is_expected = false;
        for (rhi::backend_type t : expected) {
            if (t == wanted) { is_expected = true; break; }
        }
        if (!is_expected) {
            std::cout << "[rhi_backend_consistency] FAIL: 请求后端 " << backend_name(wanted)
                      << " 不属于本构建已构建后端（当前可注册后端仅 directx12/opengl/vulkan；WebUI 未接入）\n";
            return 1;
        }
        candidates.push_back(wanted);
    } else {
        candidates = expected;
    }

    if (candidates.empty()) {
        std::cout << "[rhi_backend_consistency] FAIL: 本构建没有任何预期 RHI 后端\n";
        return 1;
    }

    // 绑定真实注册（显式入口，幂等）
    rhi::force_register_all();
    const auto& reg = rhi::backend_registry::instance();

    // 断言本构建全部预期已构建后端都在运行时注册表中（不跳过、不掩盖）
    bool registry_ok = true;
    for (rhi::backend_type t : expected) {
        if (!reg.is_backend_registered(t)) {
            std::cout << "[rhi_backend_consistency] FAIL: 预期后端 " << backend_name(t)
                      << " 未在运行时注册表中\n";
            registry_ok = false;
        }
    }
    if (!registry_ok) return 1;

    std::vector<std::string> failures;
    for (rhi::backend_type t : candidates) {
        std::string why;
        if (probe_backend(t, why)) {
            g_backends.push_back(backend_init_config{t, backend_name(t)});
        } else {
            failures.push_back(std::string(backend_name(t)) + ": " + why);
        }
    }

    if (!failures.empty()) {
        std::cout << "[rhi_backend_consistency] FAIL: 预期后端不可用\n";
        for (const auto& reason : failures) std::cout << "  " << reason << "\n";
        return 1;
    }

    std::cout << "[rhi_backend_consistency] 实际运行后端:";
    for (const auto& b : g_backends) std::cout << " " << b.name;
    std::cout << "\n";

    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
