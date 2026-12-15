// ==============================================================================
// test_device_caps.cpp
// T10.2（G8）设备能力查询 API 单元测试（DX12 真机）
//
// 覆盖：
//   1) device_info 结构化字段存在 + 值域合理：backend / 真实 adapter 名 /
//      feature_level（>= 12_0，编码 major*10+minor）/ feature_level_name /
//      fp16 三层（设备、编译链 DXC、交集 native）/ compute_queue_count /
//      SSBO 上限 / 专用显存；既有字段（workgroup 等）向后兼容。
//   2) supports_capability 可扩展能力键：与 device_info 逐项一致；未知键 false；
//      图形特性表 supports_feature 不受影响（fp16/feature level 不是图形特性键）。
//   3) probe_backend / probe_backends：注册≠可用的判定面（真实 create→initialize→
//      shutdown），dx12 在真机上 available()==true。
//   4) rhi::buffer_handle（G3）结构语义：空句柄 / element_count / size_bytes。
//
// 无 DX12 环境行为（方案 §10-2 裁定）：打印 `[SKIP] no dx12 (feature_level
// unavailable)` 并 **exit 77**（CTest SKIP_RETURN_CODE=77，见 tests/rhi/CMakeLists.txt），
// 不静默、不算失败。
// ==============================================================================

#include "rhi/context.h"
#include "rhi/device.h"
#include "rhi/backend_registry.h"
#include "rhi/buffer_pool.h"
#include "rhi/force_register_all.h"

#include "debug/test.hpp"

#include <cstdint>
#include <iostream>
#include <memory>
#include <string>

namespace {

std::unique_ptr<rhi::context> g_ctx;
std::unique_ptr<rhi::device> g_dev;
rhi::device_info g_info;

// feature_level 编码校验：major*10+minor（12_2 => 122）
bool feature_level_encoding_ok(uint32_t level) {
    return level == 0 || (level >= 91 && level <= 122);
}

} // namespace

// ═══════════════════════════════════════════════════════════════════════════
// 1) device_info：结构与值域
// ═══════════════════════════════════════════════════════════════════════════
DEBUG_TEST(device_caps, device_info_fields_present_and_in_range) {
    std::cout << "[CAP] device_info: backend=" << static_cast<int>(g_info.backend)
              << " name=\"" << g_info.device_name << "\""
              << " feature_level=" << g_info.feature_level
              << " (" << g_info.feature_level_name << ")"
              << " fp16_native=" << (g_info.fp16_native_available ? 1 : 0)
              << "(dev=" << (g_info.fp16_device_support ? 1 : 0)
              << ",compiler=" << (g_info.fp16_shader_compiler_available ? 1 : 0) << ")"
              << " compute_queue=" << g_info.compute_queue_count
              << " ssbo=" << g_info.max_storage_buffer_size
              << " vram=" << g_info.dedicated_video_memory
              << " sysmem=" << g_info.dedicated_system_memory << std::endl;

    // 字段存在且非占位
    DEBUG_EXPECT_TRUE(g_info.backend == rhi::backend_type::directx12);
    DEBUG_EXPECT_TRUE(!g_info.device_name.empty());
    DEBUG_EXPECT_TRUE(g_info.device_name != "DirectX 12 Device");  // 旧占位串必须消失
    std::cout << "[CAP] adapter 真名 = \"" << g_info.device_name << "\"" << std::endl;

    // feature_level：>= 12_0（方案 G8 门）且编码合法、名字非空
    DEBUG_EXPECT_TRUE(g_info.feature_level >= 120);
    DEBUG_EXPECT_TRUE(feature_level_encoding_ok(g_info.feature_level));
    DEBUG_EXPECT_TRUE(!g_info.feature_level_name.empty());
    DEBUG_EXPECT_TRUE(g_info.feature_level_name == "12_0" ||
                      g_info.feature_level_name == "12_1" ||
                      g_info.feature_level_name == "12_2");

    // fp16：三层自洽（native = 设备 ∩ 编译链）；真机探针实测两层均可用
    DEBUG_EXPECT_TRUE(g_info.fp16_device_support);
    DEBUG_EXPECT_TRUE(g_info.fp16_shader_compiler_available);
    DEBUG_EXPECT_TRUE(g_info.fp16_native_available);
    DEBUG_EXPECT_EQ(g_info.fp16_native_available,
                    g_info.fp16_device_support && g_info.fp16_shader_compiler_available);

    // compute queue：真机三队列实现 ⇒ 1 条独立 compute 队列
    DEBUG_EXPECT_TRUE(g_info.compute_queue_count >= 1);

    // 显存 / SSBO 已上报（非 0）
    DEBUG_EXPECT_TRUE(g_info.dedicated_video_memory > 0);
    DEBUG_EXPECT_TRUE(g_info.max_storage_buffer_size > 0);

    // 向后兼容：既有字段位置/语义未变
    DEBUG_EXPECT_TRUE(g_info.max_compute_work_group_size >= 64);
    DEBUG_EXPECT_TRUE(g_info.max_compute_work_group_count[0] > 0);

    // T1：DX12 无用户可寻址的共享内存（LDS）上限概念，D3D12 不提供对应查询接口，
    // 故该字段保持默认 0（未知）；GL/VK 后端才上报真值。
    DEBUG_EXPECT_EQ(g_info.max_compute_shared_memory_size, 0u);

    // 与设备自身后端类型一致
    DEBUG_EXPECT_TRUE(g_dev->get_backend_type() == g_info.backend);
}

// ═══════════════════════════════════════════════════════════════════════════
// 2) supports_capability：可扩展能力键与 device_info 一致
// ═══════════════════════════════════════════════════════════════════════════
DEBUG_TEST(device_caps, supports_capability_matches_device_info) {
    DEBUG_EXPECT_EQ(g_dev->supports_capability("fp16_native"), g_info.fp16_native_available);
    DEBUG_EXPECT_EQ(g_dev->supports_capability("fp16_device"), g_info.fp16_device_support);
    DEBUG_EXPECT_EQ(g_dev->supports_capability("fp16_compiler"),
                    g_info.fp16_shader_compiler_available);
    DEBUG_EXPECT_EQ(g_dev->supports_capability("compute_queue"),
                    g_info.compute_queue_count > 0);
    DEBUG_EXPECT_EQ(g_dev->supports_capability("feature_level_12_0"),
                    g_info.feature_level >= 120);
    DEBUG_EXPECT_EQ(g_dev->supports_capability("ssbo_size_reported"),
                    g_info.max_storage_buffer_size > 0);
    DEBUG_EXPECT_EQ(g_dev->supports_capability("vram_reported"),
                    g_info.dedicated_video_memory > 0);

    // 未知键一律 false（不虚报）
    DEBUG_EXPECT_FALSE(g_dev->supports_capability(""));
    DEBUG_EXPECT_FALSE(g_dev->supports_capability("fp16"));
    DEBUG_EXPECT_FALSE(g_dev->supports_capability("compute"));
    DEBUG_EXPECT_FALSE(g_dev->supports_capability("no_such_capability"));

    // 图形特性表不受影响：能力键不是图形特性键（诚实表外 false）
    DEBUG_EXPECT_FALSE(g_dev->supports_feature("fp16_native"));
    DEBUG_EXPECT_FALSE(g_dev->supports_feature("feature_level_12_0"));
    DEBUG_EXPECT_FALSE(g_dev->supports_feature("compute_queue"));
    // 图形特性表既有项仍为 true（compute_shader 是 DX12 基础能力）
    DEBUG_EXPECT_TRUE(g_dev->supports_feature("compute_shader"));
}

// ═══════════════════════════════════════════════════════════════════════════
// 3) 后端可用性（注册≠可用）：probe_backend / probe_backends
// ═══════════════════════════════════════════════════════════════════════════
DEBUG_TEST(device_caps, probe_backend_reports_availability) {
    const rhi::backend_attempt dx12 =
        rhi::context_factory::probe_backend(rhi::backend_type::directx12);
    std::cout << "[CAP] probe(directx12): registered=" << dx12.registered
              << " created=" << dx12.created
              << " initialized=" << dx12.initialized
              << " available=" << dx12.available()
              << " reason=\"" << dx12.reason << "\"" << std::endl;
    DEBUG_EXPECT_TRUE(dx12.registered);
    DEBUG_EXPECT_TRUE(dx12.created);
    DEBUG_EXPECT_TRUE(dx12.initialized);
    DEBUG_EXPECT_TRUE(dx12.available());
    DEBUG_EXPECT_TRUE(dx12.reason.empty());

    // 未注册后端：available()==false 且带原因（不得静默成功）
    const rhi::backend_attempt webui =
        rhi::context_factory::probe_backend(rhi::backend_type::webui);
    DEBUG_EXPECT_FALSE(webui.available());
    DEBUG_EXPECT_TRUE(!webui.reason.empty());

    // 平台候选链探测：dx12 在链内且可用
    bool dx12_in_chain = false;
    for (const auto& a : rhi::context_factory::probe_backends()) {
        std::cout << "[CAP] probe_backends: " << a.name
                  << " registered=" << a.registered
                  << " available=" << a.available()
                  << " reason=\"" << a.reason << "\"" << std::endl;
        if (a.type == rhi::backend_type::directx12) {
            dx12_in_chain = true;
            DEBUG_EXPECT_TRUE(a.available());
        }
    }
    DEBUG_EXPECT_TRUE(dx12_in_chain);
}

// ═══════════════════════════════════════════════════════════════════════════
// 4) buffer_handle（G3）：RHI 通用句柄结构语义（纯结构，无需 GPU 分配）
// ═══════════════════════════════════════════════════════════════════════════
DEBUG_TEST(device_caps, buffer_handle_shape) {
    rhi::buffer_handle empty;
    DEBUG_EXPECT_TRUE(!empty);
    DEBUG_EXPECT_TRUE(empty.buffer == nullptr);
    DEBUG_EXPECT_EQ(empty.element_count, 0u);
    DEBUG_EXPECT_EQ(empty.size_bytes(), 0u);

    rhi::buffer_handle h;
    h.element_count = 1024;                 // 4 字节元素口径
    DEBUG_EXPECT_EQ(h.size_bytes(), 4096u); // element_count * sizeof(float)

    h.reset();
    DEBUG_EXPECT_TRUE(!h);
    DEBUG_EXPECT_EQ(h.element_count, 0u);
}

// ═══════════════════════════════════════════════════════════════════════════
// 入口：建立 DX12 上下文；不可用 ⇒ SKIP + exit 77（不静默、不算失败）
// ═══════════════════════════════════════════════════════════════════════════
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    const int registered = rhi::force_register_all();
    std::cout << "[CAP] 已注册后端数 = " << registered << std::endl;

    rhi::backend_selection sel =
        rhi::context_factory::select_with_report(rhi::backend_type::directx12);
    if (!sel.ctx || sel.ctx->get_backend_type() != rhi::backend_type::directx12) {
        std::cout << "[SKIP] no dx12 (feature_level unavailable)" << std::endl;
        return 77;   // CTest SKIP_RETURN_CODE=77
    }

    g_ctx = std::move(sel.ctx);
    auto raw = g_ctx->get_device();
    if (!raw) {
        std::cout << "[SKIP] no dx12 (device creation failed)" << std::endl;
        g_ctx.reset();
        return 77;
    }
    g_dev = std::move(raw);
    g_info = g_dev->get_device_info();
    if (g_info.feature_level < 120) {
        std::cout << "[SKIP] no dx12 (feature_level=" << g_info.feature_level
                  << " < 12_0)" << std::endl;
        g_dev.reset();
        g_ctx->shutdown();
        g_ctx.reset();
        return 77;
    }
    // feature_level >= 12_0 但 DXC 不可用：G8 的 fp16 三层断言（设备 ∩ 编译链）
    // 在无 DXC 的机器上不可能为真，硬失败会把「环境缺件」误报成代码缺陷。
    // 与 G8 的确定性要求一致：打印具体原因后 skip(77)，不算失败（同 CMake SKIP_RETURN_CODE）。
    if (!g_info.fp16_shader_compiler_available) {
        std::cout << "[SKIP] dx12 feature_level=" << g_info.feature_level
                  << " (" << g_info.feature_level_name
                  << ") but DXC unavailable: fp16_shader_compiler_available=0"
                  << " (fp16 三层无法确定性覆盖，不判失败)" << std::endl;
        g_dev.reset();
        g_ctx->shutdown();
        g_ctx.reset();
        return 77;
    }

    const int rc = debug::test::run_all_tests(config);

    g_dev.reset();
    if (g_ctx) g_ctx->shutdown();
    g_ctx.reset();
    return rc;
}
