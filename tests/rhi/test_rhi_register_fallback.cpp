// ==============================================================================
// test_rhi_register_fallback.cpp
// RHI 显式注册机制 · 防剥离回退测试（兜底口径）
//
// 验证目标（对应 RHI 注册显式化验收）：
//   1) 正向：普通链接（不加 WHOLE_ARCHIVE）+ 不调 force_register_all，
//      直接 rhi::create_context() 也能成功——backend_registry::instance()
//      首用防御注册兜底，注册符号引用本身拉入各后端 register TU，
//      不依赖静态自动注册对象、不依赖链接器 WHOLE_ARCHIVE 行为。
//   2) 反转（防剥离门）：同一程序全程不调 force_register_all —— 兜底口径
//      「链了后端即可用」成立；未注册的后端类型（vulkan）必须抛出明确的
//      rhi_error（非静默空注册、非空指针崩溃）。
//   3) 幂等：force_register_all() 反复调用返回值稳定，注册表不膨胀。
//
// 链接要求：触达 instance() 的目标须链接本构建中全部已构建后端
// （符号「声明在头、实现随库、最终 exe 解析」拓扑的直接推论）。
// ==============================================================================

#include "rhi/context.h"
#include "rhi/force_register_all.h"
#include "rhi/backend_registry.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

int g_failures = 0;

void check(bool cond, const std::string& what) {
    if (cond) {
        std::cout << "  [PASS] " << what << "\n";
    } else {
        std::cout << "  [FAIL] " << what << "\n";
        ++g_failures;
    }
}

// 本构建中第一个可用的后端（由存在性宏决定，与链接的后端库一致）
rhi::backend_type first_available_backend() {
#if defined(MYLIB_RHI_HAS_OPENGL)
    return rhi::backend_type::opengl;
#elif defined(MYLIB_RHI_HAS_DX12)
    return rhi::backend_type::directx12;
#else
    return rhi::backend_type::none;
#endif
}

const char* backend_name(rhi::backend_type t) {
    switch (t) {
        case rhi::backend_type::opengl:    return "opengl";
        case rhi::backend_type::directx12: return "directx12";
        case rhi::backend_type::vulkan:    return "vulkan";
        default:                           return "none";
    }
}

} // namespace

int main() {
    std::cout << "=== RHI register fallback test (defensive path, no force_register_all) ===\n";

    const rhi::backend_type target = first_available_backend();
    if (target == rhi::backend_type::none) {
        std::cout << "  [SKIP] no RHI backend built in this configuration\n";
        return 0;
    }

    // ── 反转（防剥离门）：全程不调 force_register_all，直接走 create ──
    // 若防御注册失效，注册表为空 → 此处抛 rhi_error（兜底失效即失败）。
    std::unique_ptr<rhi::context> ctx;
    try {
        ctx = rhi::context_factory::create(target);
    } catch (const std::exception& e) {
        std::cout << "  [FAIL] create_context(" << backend_name(target)
                  << ") threw without explicit force_register_all: " << e.what() << "\n";
        return EXIT_FAILURE;
    }
    check(ctx != nullptr, std::string("create_context(") + backend_name(target) +
                              ") succeeded without force_register_all (defensive fallback)");
    if (ctx) {
        check(ctx->get_backend_type() == target,
              "created context reports the requested backend type");
        ctx->shutdown();
        ctx.reset();
    }

    // ── 幂等：显式 force_register_all 反复调用，注册表不膨胀 ──
    const int first  = rhi::force_register_all();
    const int second = rhi::force_register_all();
    check(first > 0, "force_register_all() registers at least one backend");
    check(first == second, "force_register_all() is idempotent (stable return count)");

    const auto types = rhi::backend_registry::instance().get_registered_types();
    check(static_cast<int>(types.size()) == first,
          "registry size equals force_register_all() count (no duplicate inserts)");

    // ── 报错口径：未注册类型必须明确抛错，不得静默返回空 ──
    bool threw = false;
    std::string msg;
    try {
        auto other = rhi::context_factory::create(rhi::backend_type::vulkan);
        (void)other;
    } catch (const rhi::rhi_error& e) {
        threw = true;
        msg = e.what();
    } catch (const std::exception& e) {
        threw = true;
        msg = e.what();
    }
    check(threw, "create_context(unregistered vulkan) throws instead of silent empty registration");
    check(!msg.empty(), "thrown error carries a non-empty message");

    std::cout << (g_failures == 0 ? "=== ALL PASSED ===\n"
                                  : "=== FAILED: " + std::to_string(g_failures) + " ===\n");
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
