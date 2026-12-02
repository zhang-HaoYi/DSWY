// test_rhi_fp16_ext_probe.cpp —— P6 阶段 B R1 前置探针：GL 原生 half 扩展矩阵 + DX12 DXC 可用性
//
// 目的（方案 §11 R1/R2 + 交接 §5 T6 前置）：
//   ① GL：初始化 OpenGL 后端，打印 renderer/vendor/version + 三个原生 half 候选扩展
//      （GL_EXT_float16 / GL_NV_gpu_shader5 / GL_AMD_gpu_shader_half_float）支持矩阵——
//      R2 GL 原生 half 变体按此决定降级链；同时把「任一扩展支持」写入
//      rhi::g_gl_native_fp16_avail 缓存位（pick_shader GL native 轴消费）。
//   ② DX12：打印 rhi::dx12_native_fp16_available() 0/1（dxcompiler 动态加载 +
//      DxcCreateInstance 编译最小 cs_6_2 half 测试的一次性预检结果）。
//
// 口径：
//   - 无参跑、秒级、CTest 登记；只打印不判后端强可用（矩阵是采集不是门禁）。
//   - GL 65542（远控虚拟显示无 OpenGL ICD）按 G-2 口径 SKIP 绿：真空跑计数 + 汇总行
//     （同 test_gl_bind_state 的 Important-1 模式）。
//   - DX12 可用性为纯 CPU 预检（不创建 DX12 设备），无 GPU 也能跑。

#include <cstdint>
#include <iostream>
#include <string>

// 顺序约束：① 标准头在前（glew_init.h 用 std::string 不自含）；
//           ② glew_init.h（GLEW）先于其它 GL 头
#include "rhi/opengl/glew_init.h"
#include "rhi/opengl/gl_context.h"
#include "rhi/fp16_env.h"
#ifdef _WIN32
// DX12 native FP16 探测实现（LoadLibrary dxcompiler + 最小 cs_6_2 half 编译）
#include "rhi/directx12/dx12_shader.h"
#endif

#include "debug/test.hpp"

using namespace rhi;
using namespace rhi::opengl;

namespace {

    // 真空跑计数（GL 不可用时用例提前返回仍记 PASSED——报覆盖须连汇总行一起读）
    constexpr int k_case_total = 2;
    int g_vacuous_case_count = 0;

    // 三个原生 half 候选扩展（方案 §8.2 GL 侧；R2 变体降级链按此矩阵定）
    const char* const k_native_half_exts[] = {
        "GL_EXT_float16",
        "GL_NV_gpu_shader5",
        "GL_AMD_gpu_shader_half_float",
    };

} // namespace

// ═══════════════════════════════════════════════════════════════════════════
// ① GL 原生 half 扩展矩阵（需真实 GL 上下文；65542 ⇒ 真空跑 PASS + 计数）
// ═══════════════════════════════════════════════════════════════════════════
DEBUG_TEST(fp16_ext_probe, gl_native_half_extension_matrix) {
    std::unique_ptr<gl_context> context;
    bool ready = false;
    try {
        context = std::make_unique<gl_context>();
        ready = context->initialize();
    } catch (const std::exception& e) {
        std::cout << "[fp16探针] GL 上下文初始化抛出异常: " << e.what() << std::endl;
        ready = false;
    }
    if (!ready) {
        ++g_vacuous_case_count;
        std::cout << "[fp16探针] GL 上下文不可用（65542 虚拟显示/无 ICD），"
                  << "GL 扩展矩阵跳过（真空跑）" << std::endl;
        DEBUG_EXPECT_TRUE(true);  // G-2 口径：SKIP 绿
        return;
    }

    auto& glew_mgr = glew_manager::get_instance();
    const char* vendor = glew_manager::get_opengl_vendor();
    const char* renderer = glew_manager::get_opengl_renderer();
    const char* version = glew_manager::get_opengl_version();
    const char* glsl = glew_manager::get_glsl_version();
    std::cout << "[fp16探针] GL vendor  = " << (vendor ? vendor : "<null>") << std::endl;
    std::cout << "[fp16探针] GL renderer= " << (renderer ? renderer : "<null>") << std::endl;
    std::cout << "[fp16探针] GL version = " << (version ? version : "<null>") << std::endl;
    std::cout << "[fp16探针] GLSL       = " << (glsl ? glsl : "<null>") << std::endl;

    bool any = false;
    for (const char* ext : k_native_half_exts) {
        const bool ok = glew_mgr.is_extension_supported(ext);
        any = any || ok;
        std::cout << "[fp16探针] 扩展 " << ext << " = " << (ok ? 1 : 0) << std::endl;
    }
    std::cout << "[fp16探针] GL native half 任一扩展 = " << (any ? 1 : 0) << std::endl;

    // 写入 pick_shader GL native 轴消费的缓存位（缺省 false=不可用；此处按真机矩阵置位）
    // 【P6-B R2】同时置 probed 标志：惰性查询（gl_native_fp16_available_lazily）据此
    // 区分「未探测」与「探测后不可用」，本探针结果直接被 ON 轨 pick 消费。
    rhi::g_gl_native_fp16_avail.store(any, std::memory_order_relaxed);
    rhi::g_gl_native_fp16_probed.store(true, std::memory_order_relaxed);
    std::cout << "[fp16探针] g_gl_native_fp16_avail 已置 " << (any ? 1 : 0) << std::endl;

    // 矩阵是采集不是门禁：任何组合都合法（按最弱卡决定 R2 降级链）
    DEBUG_EXPECT_TRUE(true);

    context->shutdown();
}

// ═══════════════════════════════════════════════════════════════════════════
// ② DX12 native FP16（DXC）可用性预检（纯 CPU：LoadLibrary dxcompiler + 最小
//    cs_6_2 half 编译；一次性线程安全缓存；不创建 DX12 设备）
// ═══════════════════════════════════════════════════════════════════════════
DEBUG_TEST(fp16_ext_probe, dx12_native_fp16_available) {
#ifdef _WIN32
    // 显式探测（幂等）：写 rhi::g_dx12_native_fp16_avail_cache；随后查询可用性
    const bool probed = rhi::probe_dx12_native_fp16();
    const bool ok = rhi::dx12_native_fp16_available();
    std::cout << "[fp16探针] DX12 native FP16 probe = " << (probed ? 1 : 0)
              << " available = " << (ok ? 1 : 0) << std::endl;
#else
    const bool ok = rhi::dx12_native_fp16_available();
    std::cout << "[fp16探针] DX12 native FP16 available = " << (ok ? 1 : 0)
              << "（非 WIN32 恒 0）" << std::endl;
#endif
    // 采集不判门禁（无 DXC 的机器记 0，R2 DX12 native 轴自然回退路线 A）
    DEBUG_EXPECT_TRUE(true);
}

// ═══════════════════════════════════════════════════════════════════════════
// 入口（自描述汇总：真空跑 N/2 —— N>0 ⇒ GL 矩阵未真跑，判读覆盖时连本行一起读）
// ═══════════════════════════════════════════════════════════════════════════
int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    const int rc = ::debug::test::run_all_tests();
    std::cout << "[fp16探针] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 ⇒ 本机无可用 GL 上下文，GL 矩阵用例 PASSED 不计覆盖）"
              << std::endl;
    return rc;
}
