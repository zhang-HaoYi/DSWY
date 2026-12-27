// ==============================================================================
// test_rhi_register_fallback.cpp
// RHI 显式注册机制 · 防剥离回退测试（兜底口径）
//
// 验证目标（对应 RHI 注册显式化验收 + C9 注册≠可用动态口径）：
//   1) 正向：普通链接（不加 WHOLE_ARCHIVE）+ 不调 force_register_all，
//      直接 rhi::create_context() 也能成功——backend_registry::instance()
//      首用防御注册兜底，注册符号引用本身拉入各后端 register TU，
//      不依赖静态自动注册对象、不依赖链接器 WHOLE_ARCHIVE 行为。
//   2) 报错口径（双断言动态，随本构建实际注册状态判定，带 vk / 不带 vk
//      两种构建都要绿）：
//      ① 本构建中未注册的后端必须抛「未注册」类 rhi_error
//         （文案含"未注册"；非静默空注册、非空指针崩溃）；
//      ② 已注册的后端不得抛「未注册」——骨架期 Vulkan 抛
//         backend_not_implemented 或其他初始化异常（独立于未注册信号，
//         测试可区分）。不带 vk 构建下 vulkan 未注册 ⇒ 由 ① 覆盖，
//         并断言「宏未定义 ⇒ vulkan 不注册（自动跳过）」。
//   3) 幂等：force_register_all() 反复调用返回值稳定，注册表不膨胀。
//
// 链接要求：触达 instance() 的目标须链接本构建中全部已构建后端
// （符号「声明在头、实现随库、最终 exe 解析」拓扑的直接推论）。
// ==============================================================================

#include "debug/test.hpp"
#include "rhi/context.h"
#include "rhi/force_register_all.h"
#include "rhi/backend_registry.h"
#include "rhi/vulkan/vk_backend.h"   // vk_backend_not_implemented_message（带/不带 vk 两分支均可用）

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

// DEBUG_EXPECT_TRUE 在调用点记录行号与失败计数；失败时补打上下文说明
#define RHI_CHECK(cond, what)                                                  \
    do {                                                                       \
        const bool rhi_check_value = (cond);                                   \
        DEBUG_EXPECT_TRUE(rhi_check_value);                                    \
        if (!rhi_check_value) {                                                \
            std::cout << "  [FAIL] " << (what) << "\n";                       \
        }                                                                      \
    } while (0)

// 本构建中第一个可用的后端（由存在性宏决定，与链接的后端库一致）
rhi::backend_type first_available_backend() {
#if defined(DSWY_RHI_HAS_OPENGL)
    return rhi::backend_type::opengl;
#elif defined(DSWY_RHI_HAS_DX12)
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
        case rhi::backend_type::metal:     return "metal";
        case rhi::backend_type::webui:     return "webui";
        default:                           return "none";
    }
}

} // namespace

DEBUG_TEST(rhi_register_fallback, defensive_path_and_error_semantics) {
    std::cout << "=== RHI register fallback test (defensive path, no force_register_all) ===\n";

    const rhi::backend_type target = first_available_backend();
    if (target == rhi::backend_type::none) {
        std::cout << "  [SKIP] no RHI backend built in this configuration\n";
        return;
    }

    // ── 反转（防剥离门）：全程不调 force_register_all，直接走 create ──
    // 若防御注册失效，注册表为空 → 此处抛 rhi_error（兜底失效即失败）。
    std::unique_ptr<rhi::context> ctx;
    try {
        ctx = rhi::context_factory::create(target);
    } catch (const std::exception& e) {
        std::cout << "  [FAIL] create_context(" << backend_name(target)
                  << ") threw without explicit force_register_all: " << e.what() << "\n";
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    RHI_CHECK(ctx != nullptr, std::string("create_context(") + backend_name(target) +
                              ") succeeded without force_register_all (defensive fallback)");
    if (ctx) {
        RHI_CHECK(ctx->get_backend_type() == target,
              "created context reports the requested backend type");
        ctx->shutdown();
        ctx.reset();
    }

    // ── 幂等：显式 force_register_all 反复调用，注册表不膨胀 ──
    const int first  = rhi::force_register_all();
    const int second = rhi::force_register_all();
    RHI_CHECK(first > 0, "force_register_all() registers at least one backend");
    RHI_CHECK(first == second, "force_register_all() is idempotent (stable return count)");

    const auto types = rhi::backend_registry::instance().get_registered_types();
    RHI_CHECK(static_cast<int>(types.size()) == first,
          "registry size equals force_register_all() count (no duplicate inserts)");

    // ── 报错口径（双断言动态，C9 注册≠可用）──
    // 「未注册」信号：backend_registry::create_context 抛"未注册的渲染后端类型"、
    // context_factory::create 抛"后端未注册…"——两者文案均含"未注册"；
    // 骨架期 Vulkan 的 backend_not_implemented 文案不含"未注册" ⇒ 可区分。
    auto is_unregistered_msg = [](const std::string& m) {
        return m.find("未注册") != std::string::npos;
    };

    const rhi::backend_type all_types[] = {
        rhi::backend_type::vulkan, rhi::backend_type::metal, rhi::backend_type::webui,
        rhi::backend_type::directx12, rhi::backend_type::opengl
    };

    const auto& reg = rhi::backend_registry::instance();

    // ① 未注册后端必须抛「未注册」（动态挑选：带 vk 构建下 vulkan 已注册 ⇒
    //    自动落到 metal/webui；不带 vk 构建下 vulkan 即为未注册项）
    rhi::backend_type unregistered = rhi::backend_type::none;
    for (rhi::backend_type t : all_types) {
        if (!reg.is_backend_registered(t)) { unregistered = t; break; }
    }
    if (unregistered == rhi::backend_type::none) {
        RHI_CHECK(true, "assertion 1 skipped: every candidate backend is registered in this build");
    } else {
        bool threw = false;
        bool unreg = false;
        std::string msg;
        try {
            auto other = rhi::context_factory::create(unregistered);
            (void)other;
        } catch (const std::exception& e) {
            threw = true;
            msg = e.what();
            unreg = is_unregistered_msg(msg);
        }
        RHI_CHECK(threw, std::string("assertion 1: create(") + backend_name(unregistered) +
                         ") [unregistered] throws instead of silent empty registration");
        RHI_CHECK(unreg, std::string("assertion 1: create(") + backend_name(unregistered) +
                         ") [unregistered] error is the '未注册' class, msg=" + msg);
        RHI_CHECK(!msg.empty(), "thrown error carries a non-empty message");
    }

    // ② 已注册后端不得抛「未注册」（遍历本构建全部已注册后端；骨架期 vk 抛
    //    backend_not_implemented 或其他初始化异常，只要不是「未注册」即通过）
    bool any_registered = false;
    for (rhi::backend_type t : all_types) {
        if (!reg.is_backend_registered(t)) continue;
        any_registered = true;
        bool threw = false;
        bool unreg = false;
        std::string msg;
        try {
            auto created = rhi::context_factory::create(t);
            (void)created;
        } catch (const std::exception& e) {
            threw = true;
            msg = e.what();
            unreg = is_unregistered_msg(msg);
        }
        std::string suffix = threw ? (", threw: " + msg) : std::string(", did not throw");
        RHI_CHECK(!unreg, std::string("assertion 2: registered backend create(") +
                          backend_name(t) + ") must NOT throw the '未注册' error" + suffix);
    }
    RHI_CHECK(any_registered, "assertion 2: at least one backend is registered in this build");

    // ③ T4 语义（C9 注册≠可用 的下一阶段）：已注册的 vulkan 创建必须成功
    //    返回 vk_context（工厂真实化，T4 起不再抛 backend_not_implemented——
    //    该信号为 T3 骨架期语义，常量保留但工厂不再抛出）；创建出的上下文
    //    尚未经 initialize（is_valid false）。不带 vk 构建下宏未定义 ⇒
    //    vulkan 不得注册（自动跳过口径不变）。
    if (reg.is_backend_registered(rhi::backend_type::vulkan)) {
        bool threw = false;
        bool unreg = false;
        std::string msg;
        std::unique_ptr<rhi::context> vkctx;
        try {
            vkctx = rhi::context_factory::create(rhi::backend_type::vulkan);
        } catch (const std::exception& e) {
            threw = true;
            msg = e.what();
            unreg = is_unregistered_msg(msg);
        }
        RHI_CHECK(!threw, std::string("T4: create(vulkan) succeeds (real vk_context factory), msg=") + msg);
        RHI_CHECK(!unreg, "T4: create(vulkan) does NOT throw the '未注册' error");
        if (vkctx) {
            RHI_CHECK(vkctx->get_backend_type() == rhi::backend_type::vulkan,
                  "T4: created context reports backend_type::vulkan");
            RHI_CHECK(!vkctx->is_valid(),
                  "T4: created context is not valid until initialize() (factory returns uninitialized)");
            vkctx->shutdown();
        }
    } else {
#if defined(DSWY_RHI_HAS_VULKAN)
        RHI_CHECK(false, "DSWY_RHI_HAS_VULKAN is defined but vulkan is NOT registered (gate mismatch)");
#else
        RHI_CHECK(true, "no-vk build: vulkan not registered (auto-skipped, DSWY_RHI_HAS_VULKAN undefined)");
#endif
    }

    // ── ④ auto 顺序可验证（C8/关键决策）：Win = dx12 → vulkan → gl ──
    // 手法：clear() 后只登记候选子集，select_backend(none) 必须返回平台优先级
    // 中最靠前的已注册项 ⇒ 以运行时可观测方式验证优先级数组的相对顺序。
    // （Linux 分支 vulkan → gl 为编译期 #else，见 context.h::select_backend；
    //  本测试运行于 Windows ⇒ 验证 Win 顺序；无 DX12 构建下同款子集断言
    //  自动落到 {vulkan, gl} 分支。）
    {
        auto& registry = rhi::backend_registry::instance();
        registry.clear();

#if defined(DSWY_RHI_HAS_DX12) && defined(DSWY_RHI_HAS_VULKAN)
        rhi::directx12::register_backend();
        rhi::vulkan::register_vulkan_backend();
        RHI_CHECK(rhi::context_factory::select_backend() == rhi::backend_type::directx12,
              "auto order: {dx12, vulkan} -> select_backend picks directx12 (dx12 precedes vulkan)");
        registry.clear();
#endif

#if defined(DSWY_RHI_HAS_VULKAN) && defined(DSWY_RHI_HAS_OPENGL)
        rhi::vulkan::register_vulkan_backend();
        rhi::opengl::register_backend();
        RHI_CHECK(rhi::context_factory::select_backend() == rhi::backend_type::vulkan,
              "auto order: {vulkan, gl} -> select_backend picks vulkan (vulkan precedes opengl)");
        registry.clear();
#endif

#if defined(DSWY_RHI_HAS_DX12) && defined(DSWY_RHI_HAS_OPENGL) && !defined(DSWY_RHI_HAS_VULKAN)
        // 不带 vk 构建：Win 顺序仍为 dx12 → gl（vulkan 位自动跳过）
        rhi::directx12::register_backend();
        rhi::opengl::register_backend();
        RHI_CHECK(rhi::context_factory::select_backend() == rhi::backend_type::directx12,
              "auto order (no-vk): {dx12, gl} -> select_backend picks directx12");
        registry.clear();
#endif

        // 恢复完整注册（force_register_all 幂等 emplace），供后续/复跑使用
        const int restored = rhi::force_register_all();
        RHI_CHECK(restored == first, "registry restored after auto-order probe (force_register_all count stable)");
    }

    // ── ⑤ C9 修复（T10.2）：已注册 vk 创建/initialize 失败 ⇒ 不再「不回退直接抛」──
    // 旧语义（T3–T8 开发期）是「已注册 vk 失败即原样抛错、不 continue」；T10.2 起改为：
    //   记录原因 → 继续尝试后续候选；create_with_fallback 全部失败返回 nullptr（不抛），
    //   create_with_fallback_or_throw 全部失败才抛 rhi_error（文案带逐候选原因）。
    // 本段只登记 vk（auto 候选 dx12/vk/gl 中仅 vk 已注册）验证：
    //   ① auto create_with_fallback 不抛异常；
    //   ② 结果只可能是「vk initialize 成功」或「nullptr（vk 失败，无其他候选）」；
    //   ③ select_with_report 的 vk 条目带 available 或可读失败原因；
    //   ④ 全失败时 or_throw 抛错且文案含候选链/原因。
#if defined(DSWY_RHI_HAS_VULKAN)
    {
        auto& registry = rhi::backend_registry::instance();
        registry.clear();
        rhi::vulkan::register_vulkan_backend();  // 只登记 vk（auto 候选中它已注册）

        bool threw = false;
        std::string msg;
        std::unique_ptr<rhi::context> c;
        try {
            c = rhi::context_factory::create_with_fallback();  // auto：直达 vk
        } catch (const std::exception& e) {
            threw = true;
            msg = e.what();
        }
        RHI_CHECK(!threw,
              "T10.2/C9: auto create_with_fallback does NOT throw when vk fails, msg=" + msg);
        if (c) {
            // vk initialize 成功路径：无其他候选 ⇒ 选中 vk（RHI 通用工厂语义；
            // AI compute 侧另有排除，见 tests/rhi/test_rhi_fallback_matrix）
            RHI_CHECK(c->get_backend_type() == rhi::backend_type::vulkan,
                  "T10.2/C9: only registered candidate is vulkan ⇒ selected context is vk");
            c->shutdown();
        } else {
            RHI_CHECK(true,
                  "T10.2/C9: vk initialize failed ⇒ nullptr (no throw, no exception穿出)");
        }

        // ③ 逐候选报告：vk 在候选链且原因可读（available=true 或 reason 非空）
        auto sel = rhi::context_factory::select_with_report();
        bool vk_seen = false;
        bool vk_reason_ok = false;
        std::string vk_reason;
        for (const auto& a : sel.attempts) {
            if (a.type == rhi::backend_type::vulkan) {
                vk_seen = true;
                vk_reason = a.reason;
                vk_reason_ok = a.available() || !a.reason.empty();
            }
        }
        RHI_CHECK(vk_seen, "T10.2/C9: selection report contains the vulkan candidate");
        RHI_CHECK(vk_reason_ok,
              "T10.2/C9: vulkan attempt carries available=true or a non-empty reason, reason=" +
                  vk_reason);
        if (sel.ctx) sel.ctx->shutdown();

        // ④ 全失败才抛：or_throw 抛 rhi_error 且文案含候选链与原因
        bool or_threw = false;
        std::string or_msg;
        std::unique_ptr<rhi::context> oc;
        try {
            oc = rhi::context_factory::create_with_fallback_or_throw();
        } catch (const std::exception& e) {
            or_threw = true;
            or_msg = e.what();
        }
        if (oc) {
            RHI_CHECK(!or_threw,
                  "T10.2/C9: or_throw returns vk context when vk initialize succeeds");
            oc->shutdown();
        } else {
            RHI_CHECK(or_threw, "T10.2/C9: all candidates failed ⇒ or_throw throws rhi_error");
            RHI_CHECK(or_msg.find("候选链") != std::string::npos,
                  "T10.2/C9: or_throw message contains the candidate chain, msg=" + or_msg);
            RHI_CHECK(or_msg.find("Vulkan") != std::string::npos,
                  "T10.2/C9: or_throw message contains the vulkan failure reason, msg=" + or_msg);
        }

        registry.clear();
        rhi::force_register_all();  // 恢复
    }
#endif

}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
