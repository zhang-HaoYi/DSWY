// ==============================================================================
// test_rhi_fallback_matrix.cpp
// T10.2（C9 修复 + G4）设备选择回退矩阵单元测试（debug::test 框架）
//
// 验证目标（不依赖真实 GPU：用后端注册表登记假后端模拟各种环境）：
//   1) fallback_no_vk_throw：auto 候选链里 dx12 初始化失败、vk 已注册但 initialize
//      失败、gl 可用 => 不得抛异常、不得选中 vk、必须回退到 gl（vk 不挡路）。
//   2) vk_excluded：调用方显式 excluded={vulkan} 时，即使 vk initialize 成功也不选中；
//      逐候选报告里 vk 记为 excluded。
//   3) dx12_preferred_excludes_vk：preferred=directx12 的候选链 = {dx12, gl}，
//      天然不含 vk；dx12 失败回退 gl、dx12 可用则选 dx12。
//   4) all_fail_throws_with_reasons：全部候选失败时 create_with_fallback 返回
//      nullptr（不抛）；create_with_fallback_or_throw 抛 rhi_error 且文案含
//      候选链与逐候选失败原因。
//   5) unregistered_recorded：未注册候选在报告里记为「未注册」并继续后续候选。
//
// 手法：backend_registry 为进程级单例，每个用例用 registry_restore_guard 在
// 析构时 clear + force_register_all 恢复，避免污染进程内其他用例。
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/context.h"
#include "rhi/backend_registry.h"
#include "rhi/force_register_all.h"

#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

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

// 假后端上下文：initialize 结果由登记时指定（get_device 返回空，仅用于选择矩阵）
class fake_context : public rhi::context {
public:
    fake_context(rhi::backend_type type, bool init_ok)
        : m_type(type), m_init_ok(init_ok) {}

    bool initialize() override { return m_init_ok; }
    void shutdown() override { m_shutdowns++; }
    std::unique_ptr<rhi::device> get_device() override { return nullptr; }
    rhi::backend_type get_backend_type() const override { return m_type; }
    bool is_valid() const override { return m_init_ok; }

private:
    rhi::backend_type m_type;
    bool m_init_ok;
    int m_shutdowns = 0;
};

struct fake_spec {
    rhi::backend_type type;
    bool init_ok;
};

// 清空注册表并登记假后端（同一类型重复登记由 emplace 幂等）
void install_fakes(const std::vector<fake_spec>& specs) {
    auto& reg = rhi::backend_registry::instance();
    reg.clear();
    for (const auto& s : specs) {
        reg.register_backend(s.type, [s]() -> std::unique_ptr<rhi::context> {
            return std::make_unique<fake_context>(s.type, s.init_ok);
        });
    }
}

void restore_real_registry() {
    rhi::backend_registry::instance().clear();
    rhi::force_register_all();
}

struct registry_restore_guard {
    registry_restore_guard() = default;
    ~registry_restore_guard() { restore_real_registry(); }
    registry_restore_guard(const registry_restore_guard&) = delete;
    registry_restore_guard& operator=(const registry_restore_guard&) = delete;
};

const rhi::backend_attempt* find_attempt(const rhi::backend_selection& sel,
                                         rhi::backend_type type) {
    for (const auto& a : sel.attempts) {
        if (a.type == type) return &a;
    }
    return nullptr;
}

std::string chain_string(const rhi::backend_selection& sel) {
    std::string s;
    for (auto c : sel.candidates) {
        if (!s.empty()) s += ",";
        s += backend_name(c);
    }
    return s;
}

} // namespace

// ---- 1) vk 已注册但 initialize 失败不得挡路、不得抛穿 ----
DEBUG_TEST(rhi_fallback_matrix, fallback_no_vk_throw) {
    registry_restore_guard restore;
    install_fakes({
        {rhi::backend_type::directx12, false},
        {rhi::backend_type::vulkan,    false},
        {rhi::backend_type::opengl,    true},
    });

    bool threw = false;
    std::string msg;
    rhi::backend_selection sel;
    try {
        sel = rhi::context_factory::select_with_report(rhi::backend_type::none);
    } catch (const std::exception& e) {
        threw = true;
        msg = e.what();
    }

    DEBUG_EXPECT_FALSE(threw);
    if (threw) std::cout << "  auto selection threw: " << msg << "\n";
    DEBUG_EXPECT_TRUE(sel.selected == rhi::backend_type::opengl);
    DEBUG_EXPECT_TRUE(sel.selected != rhi::backend_type::vulkan);
    DEBUG_EXPECT_TRUE(sel.ctx != nullptr);
    if (sel.ctx) {
        DEBUG_EXPECT_TRUE(sel.ctx->get_backend_type() == rhi::backend_type::opengl);
        sel.ctx->shutdown();
        sel.ctx.reset();
    }

    const auto* dx12 = find_attempt(sel, rhi::backend_type::directx12);
    const auto* vk = find_attempt(sel, rhi::backend_type::vulkan);
    const auto* gl = find_attempt(sel, rhi::backend_type::opengl);
    DEBUG_EXPECT_TRUE(dx12 && dx12->registered && !dx12->available() && !dx12->reason.empty());
    DEBUG_EXPECT_TRUE(vk && vk->registered && !vk->available() && !vk->reason.empty());
    DEBUG_EXPECT_TRUE(gl && gl->available());

    // 不抛版本（create_with_fallback）与报告版一致
    install_fakes({
        {rhi::backend_type::directx12, false},
        {rhi::backend_type::vulkan,    false},
        {rhi::backend_type::opengl,    true},
    });
    bool threw_nonthrowing = false;
    std::unique_ptr<rhi::context> c;
    try {
        c = rhi::context_factory::create_with_fallback(rhi::backend_type::none);
    } catch (...) {
        threw_nonthrowing = true;
    }
    DEBUG_EXPECT_FALSE(threw_nonthrowing);
    DEBUG_EXPECT_TRUE(c != nullptr && c->get_backend_type() == rhi::backend_type::opengl);
    if (c) c->shutdown();
}

// ---- 2) 调用方排除 vk ----
DEBUG_TEST(rhi_fallback_matrix, vk_excluded) {
    registry_restore_guard restore;
    install_fakes({
        {rhi::backend_type::directx12, false},
        {rhi::backend_type::vulkan,    true},
        {rhi::backend_type::opengl,    true},
    });

    auto without = rhi::context_factory::select_with_report(rhi::backend_type::none, {}, false);
    DEBUG_EXPECT_TRUE(without.selected == rhi::backend_type::vulkan);
    if (without.ctx) without.ctx->shutdown();

    const std::vector<rhi::backend_type> excluded = { rhi::backend_type::vulkan };
    auto sel = rhi::context_factory::select_with_report(
        rhi::backend_type::none, excluded, false);
    DEBUG_EXPECT_TRUE(sel.selected == rhi::backend_type::opengl);
    DEBUG_EXPECT_TRUE(sel.selected != rhi::backend_type::vulkan);
    const auto* vk = find_attempt(sel, rhi::backend_type::vulkan);
    DEBUG_EXPECT_TRUE(vk && vk->excluded);
    if (sel.ctx) sel.ctx->shutdown();
}

// ---- 3) preferred=directx12 的候选链不含 vk；dx12 失败回退 gl ----
DEBUG_TEST(rhi_fallback_matrix, dx12_preferred_excludes_vk) {
    registry_restore_guard restore;
    install_fakes({
        {rhi::backend_type::directx12, false},
        {rhi::backend_type::vulkan,    true},
        {rhi::backend_type::opengl,    true},
    });

    auto failed = rhi::context_factory::select_with_report(
        rhi::backend_type::directx12, {}, false);
    DEBUG_EXPECT_EQ(failed.candidates.size(), static_cast<size_t>(2));
    if (failed.candidates.size() == 2) {
        DEBUG_EXPECT_TRUE(failed.candidates[0] == rhi::backend_type::directx12);
        DEBUG_EXPECT_TRUE(failed.candidates[1] == rhi::backend_type::opengl);
    }
    DEBUG_EXPECT_TRUE(failed.selected == rhi::backend_type::opengl);
    DEBUG_EXPECT_TRUE(find_attempt(failed, rhi::backend_type::vulkan) == nullptr);
    if (failed.ctx) failed.ctx->shutdown();

    install_fakes({
        {rhi::backend_type::directx12, true},
        {rhi::backend_type::opengl,    true},
    });
    auto ok = rhi::context_factory::select_with_report(
        rhi::backend_type::directx12, {}, false);
    DEBUG_EXPECT_TRUE(ok.selected == rhi::backend_type::directx12);
    if (ok.ctx) ok.ctx->shutdown();
}

// ---- 4) 全失败：no-throw 版返回 nullptr；or_throw 版抛原因 ----
DEBUG_TEST(rhi_fallback_matrix, all_fail_throws_with_reasons) {
    registry_restore_guard restore;
    install_fakes({
        {rhi::backend_type::directx12, false},
        {rhi::backend_type::opengl,    false},
    });

    bool threw = false;
    std::unique_ptr<rhi::context> c;
    try {
        c = rhi::context_factory::create_with_fallback(rhi::backend_type::none);
    } catch (...) {
        threw = true;
    }
    DEBUG_EXPECT_FALSE(threw);
    DEBUG_EXPECT_TRUE(c == nullptr);

    bool or_threw = false;
    std::string or_msg;
    try {
        auto oc = rhi::context_factory::create_with_fallback_or_throw(rhi::backend_type::none);
        if (oc) oc->shutdown();
    } catch (const std::exception& e) {
        or_threw = true;
        or_msg = e.what();
    }
    DEBUG_EXPECT_TRUE(or_threw);
    DEBUG_EXPECT_TRUE(or_msg.find("候选链") != std::string::npos);
    DEBUG_EXPECT_TRUE(or_msg.find("DirectX12") != std::string::npos &&
                      or_msg.find("OpenGL") != std::string::npos);
    DEBUG_EXPECT_TRUE(or_msg.find("initialize 失败") != std::string::npos);
    if (!or_threw || or_msg.find("候选链") == std::string::npos) {
        std::cout << "  or_throw msg=" << or_msg << "\n";
    }
}

// ---- 5) 未注册候选记录并继续 ----
DEBUG_TEST(rhi_fallback_matrix, unregistered_recorded) {
    registry_restore_guard restore;
    install_fakes({
        {rhi::backend_type::opengl, true},
    });

    auto sel = rhi::context_factory::select_with_report(rhi::backend_type::none, {}, false);
    DEBUG_EXPECT_TRUE(sel.selected == rhi::backend_type::opengl);
    const auto* dx12 = find_attempt(sel, rhi::backend_type::directx12);
    DEBUG_EXPECT_TRUE(dx12 && !dx12->registered && !dx12->available() && !dx12->reason.empty());
    if (sel.ctx) sel.ctx->shutdown();
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
