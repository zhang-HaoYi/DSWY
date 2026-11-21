// ==============================================================================
// test_rhi_fallback_matrix.cpp
// T10.2（C9 修复 + G4）设备选择回退矩阵单元测试
//
// 验证目标（不依赖真实 GPU：用后端注册表登记「假后端」模拟各种环境）：
//   1) fallback_no_vk_throw：auto 候选链里 dx12 初始化失败、vk 已注册但 initialize
//      失败、gl 可用 ⇒ **不得抛异常**、不得选中 vk、必须回退到 gl（vk 不挡路）。
//   2) vk_excluded：调用方显式 excluded={vulkan} 时，即使 vk initialize 成功也不选中
//      （AI compute 口径：vk=placeholder）；逐候选报告里 vk 记为 excluded。
//   3) dx12_preferred_excludes_vk：preferred=directx12 的候选链 = {dx12, gl}，
//      **天然不含 vk**；dx12 失败回退 gl、dx12 可用则选 dx12。
//   4) all_fail_throws_with_reasons：全部候选失败时 create_with_fallback 返回
//      nullptr（不抛）；create_with_fallback_or_throw 抛 rhi_error 且文案含
//      候选链与逐候选失败原因。
//   5) unregistered_recorded：未注册候选在报告里记为「未注册」并继续后续候选。
//
// 手法：backend_registry 为进程级单例，测试前后 clear + force_register_all 恢复，
// 与 test_rhi_register_fallback 的既有模式一致（同一进程内串行用例）。
// ==============================================================================

#include "rhi/context.h"
#include "rhi/backend_registry.h"
#include "rhi/force_register_all.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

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

    static int shutdown_count_total;
    static int created_count_total;

private:
    rhi::backend_type m_type;
    bool m_init_ok;
    int m_shutdowns = 0;
};

int fake_context::shutdown_count_total = 0;
int fake_context::created_count_total = 0;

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
            ++fake_context::created_count_total;
            return std::make_unique<fake_context>(s.type, s.init_ok);
        });
    }
}

void restore_real_registry() {
    rhi::backend_registry::instance().clear();
    rhi::force_register_all();
}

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

// ── 1) vk 已注册但 initialize 失败不得挡路、不得抛穿 ──
void case_fallback_no_vk_throw() {
    std::cout << "== fallback_no_vk_throw ==\n";
    install_fakes({
        {rhi::backend_type::directx12, false},   // dx12 不可用（模拟无 GPU / 初始化失败）
        {rhi::backend_type::vulkan,    false},   // vk 已注册但 initialize 失败（占位）
        {rhi::backend_type::opengl,    true},    // gl 可用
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

    check(!threw, "auto selection does NOT throw when vk initialize fails, msg=" + msg);
    check(sel.selected == rhi::backend_type::opengl,
          std::string("selected backend falls through vk to opengl, got=") +
              backend_name(sel.selected) + " chain=" + chain_string(sel));
    check(sel.selected != rhi::backend_type::vulkan, "vulkan is never selected");
    check(sel.ctx != nullptr, "fallback produced an initialized context");
    if (sel.ctx) {
        check(sel.ctx->get_backend_type() == rhi::backend_type::opengl,
              "produced context reports opengl");
        sel.ctx->shutdown();
        sel.ctx.reset();
    }

    const auto* dx12 = find_attempt(sel, rhi::backend_type::directx12);
    const auto* vk = find_attempt(sel, rhi::backend_type::vulkan);
    const auto* gl = find_attempt(sel, rhi::backend_type::opengl);
    check(dx12 && dx12->registered && !dx12->available() && !dx12->reason.empty(),
          "dx12 attempt recorded as registered-but-unavailable with reason");
    check(vk && vk->registered && !vk->available() && !vk->reason.empty(),
          "vk attempt recorded as registered-but-unavailable with reason");
    check(gl && gl->available(), "gl attempt recorded as available");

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
    check(!threw_nonthrowing, "create_with_fallback never throws (legacy no-throw contract)");
    check(c != nullptr && c->get_backend_type() == rhi::backend_type::opengl,
          "create_with_fallback returns gl (vk skipped)");
    if (c) c->shutdown();
}

// ── 2) 调用方排除 vk（AI compute 口径）──
void case_vk_excluded() {
    std::cout << "== vk_excluded ==\n";
    install_fakes({
        {rhi::backend_type::directx12, false},
        {rhi::backend_type::vulkan,    true},    // vk 其实能 initialize
        {rhi::backend_type::opengl,    true},
    });

    // 不排除时：vk 在 dx12 之后 ⇒ 会选中 vk（证明「excluded」开关是必要的）
    auto without = rhi::context_factory::select_with_report(rhi::backend_type::none, {}, false);
    check(without.selected == rhi::backend_type::vulkan,
          std::string("without exclusion vk would be selected, got=") +
              backend_name(without.selected));
    if (without.ctx) without.ctx->shutdown();

    // 排除后：绝不选 vk，回退 gl；报告里 vk 记为 excluded
    const std::vector<rhi::backend_type> excluded = { rhi::backend_type::vulkan };
    auto sel = rhi::context_factory::select_with_report(
        rhi::backend_type::none, excluded, false);
    check(sel.selected == rhi::backend_type::opengl,
          std::string("excluded vk ⇒ selected opengl, got=") + backend_name(sel.selected));
    check(sel.selected != rhi::backend_type::vulkan, "excluded vk is not selected");
    const auto* vk = find_attempt(sel, rhi::backend_type::vulkan);
    check(vk && vk->excluded, "vk attempt recorded as excluded in the report");
    if (sel.ctx) sel.ctx->shutdown();
}

// ── 3) preferred=directx12 的候选链不含 vk；dx12 失败回退 gl ──
void case_dx12_preferred() {
    std::cout << "== dx12_preferred_excludes_vk ==\n";
    install_fakes({
        {rhi::backend_type::directx12, false},
        {rhi::backend_type::vulkan,    true},
        {rhi::backend_type::opengl,    true},
    });

    auto failed = rhi::context_factory::select_with_report(
        rhi::backend_type::directx12, {}, false);
    check(failed.candidates.size() == 2 &&
              failed.candidates[0] == rhi::backend_type::directx12 &&
              failed.candidates[1] == rhi::backend_type::opengl,
          "preferred=directx12 candidates are {directx12, opengl} (no vk), chain=" +
              chain_string(failed));
    check(failed.selected == rhi::backend_type::opengl,
          std::string("dx12 unavailable ⇒ fallback opengl, got=") +
              backend_name(failed.selected));
    check(find_attempt(failed, rhi::backend_type::vulkan) == nullptr,
          "vk never enters the preferred=directx12 candidate chain");
    if (failed.ctx) failed.ctx->shutdown();

    install_fakes({
        {rhi::backend_type::directx12, true},
        {rhi::backend_type::opengl,    true},
    });
    auto ok = rhi::context_factory::select_with_report(
        rhi::backend_type::directx12, {}, false);
    check(ok.selected == rhi::backend_type::directx12, "dx12 available ⇒ selected directx12");
    if (ok.ctx) ok.ctx->shutdown();
}

// ── 4) 全失败：no-throw 版返回 nullptr；or_throw 版抛原因 ──
void case_all_fail() {
    std::cout << "== all_fail_throws_with_reasons ==\n";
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
    check(!threw && c == nullptr, "all candidates failed ⇒ create_with_fallback returns nullptr, no throw");

    bool or_threw = false;
    std::string or_msg;
    try {
        auto oc = rhi::context_factory::create_with_fallback_or_throw(rhi::backend_type::none);
        if (oc) oc->shutdown();
    } catch (const std::exception& e) {
        or_threw = true;
        or_msg = e.what();
    }
    check(or_threw, "all candidates failed ⇒ or_throw throws rhi_error");
    check(or_msg.find("候选链") != std::string::npos,
          "or_throw message contains the candidate chain, msg=" + or_msg);
    check(or_msg.find("DirectX12") != std::string::npos &&
              or_msg.find("OpenGL") != std::string::npos,
          "or_throw message contains each candidate's name, msg=" + or_msg);
    check(or_msg.find("initialize 失败") != std::string::npos,
          "or_throw message contains each candidate's failure reason, msg=" + or_msg);
}

// ── 5) 未注册候选记录并继续 ──
void case_unregistered_recorded() {
    std::cout << "== unregistered_recorded ==\n";
    install_fakes({
        {rhi::backend_type::opengl, true},
    });

    auto sel = rhi::context_factory::select_with_report(rhi::backend_type::none, {}, false);
    check(sel.selected == rhi::backend_type::opengl, "gl selected when dx12/vk unregistered");
    const auto* dx12 = find_attempt(sel, rhi::backend_type::directx12);
    check(dx12 && !dx12->registered && !dx12->available() && !dx12->reason.empty(),
          "unregistered dx12 recorded with reason and skipped");
    if (sel.ctx) sel.ctx->shutdown();
}

int main() {
    std::cout << "=== RHI fallback matrix test (T10.2 / C9) ===\n";

    case_fallback_no_vk_throw();
    case_vk_excluded();
    case_dx12_preferred();
    case_all_fail();
    case_unregistered_recorded();

    restore_real_registry();

    std::cout << (g_failures == 0 ? "=== ALL PASSED ===\n"
                                  : "=== FAILED: " + std::to_string(g_failures) + " ===\n");
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
