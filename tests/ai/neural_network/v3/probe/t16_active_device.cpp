// t16_active_device.cpp - T16 取证探针：设备发布时机 / 幂等 / 生命周期 / 无设备安全
//
// 目的（对应 T16 验证 2/3/4；验证 1「时间轴真产出」由 bench 的 v3_profile.json 举证）：
//   A. 发布时机：compute_context 初始化成功出口之后，rhi::get_active_device() 必须
//      指到本上下文的设备。
//   B. 无设备安全：没有任何活跃设备时，rhi 时间轴报 available=0 / backend 带原因，
//      打点全部安全空转、collect 不返回任何条目（不伪造）。
//   C. 幂等：重复 initialize、宿主先自行发布同一设备后再 initialize ⇒ 活跃设备
//      仍指向同一对象、世代不虚增。
//   D. 生命周期：initialize -> shutdown 反复三轮，shutdown 出口活跃设备必须已被撤销
//      （不留悬垂），全程不崩。
//
// 不进 ctest、不进默认构建（EXCLUDE_FROM_ALL）；定向：
//   cmake --build build --config Release --target t16_active_device
//   build\tests\Release\neural_network\t16_active_device.exe
//
// 退出码：0 全过；2 有硬失败；77 无可用 DX12 设备（跳过语义，同既有测试）。

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "AI/neural_network/compute/compute_context.h"
#include "rhi/active_device.h"
#include "rhi/backend_registry.h"
#include "rhi/device.h"
#include "rhi/force_register_all.h"

#if defined(__has_include)
#  if __has_include("rhi/debug/perf_timeline.h")
#    include "rhi/debug/perf_timeline.h"
#  endif
#endif

namespace nn = AI::neural_network;

namespace {

int g_fail = 0;

void say(const std::string& s) {
    std::printf("%s\n", s.c_str());
    std::fflush(stdout);
}

void expect(bool ok, const char* what, const std::string& detail) {
    if (!ok) ++g_fail;
    say(std::string("[") + (ok ? "PASS" : "FAIL") + "] " + what +
        (detail.empty() ? "" : " : " + detail));
}

// ── A：初始化成功出口之后的发布状态 ────────────────────────────────────────
void case_publish() {
    say("---- A: 发布时机 ----");
    auto& ctx = nn::compute::compute_context::instance();
    ctx.shutdown();  // 从干净状态起步
    if (!ctx.initialize(rhi::backend_type::directx12)) {
        say("[SKIP] 无可用 DX12 上下文: " + ctx.last_error());
        std::exit(77);
    }
    rhi::device* act = rhi::get_active_device();
    const bool same = (act != nullptr) && (act == ctx.device().get());
    expect(same, "active_device_points_to_ctx_device",
           "ctx_device=" + std::to_string(static_cast<unsigned long long>(
                              reinterpret_cast<std::uintptr_t>(ctx.device().get()))) +
               " active=" + std::to_string(static_cast<unsigned long long>(
                                 reinterpret_cast<std::uintptr_t>(act))));
    expect(act != nullptr && act->get_backend_type() == rhi::backend_type::directx12,
           "active_device_backend_dx12", "");
}

// ── B：无设备安全 ─────────────────────────────────────────────────────────
void case_no_device() {
    say("---- B: 无活跃设备时的安全方向 ----");
    nn::compute::compute_context::instance().shutdown();
    expect(rhi::get_active_device() == nullptr, "active_device_null", "");
    say("[B] 说明：本分支同时覆盖 shutdown 出口的撤销（不留悬垂）");
}

// ── C：幂等 ───────────────────────────────────────────────────────────────
void case_idempotent() {
    say("---- C: 幂等 ----");
    auto& ctx = nn::compute::compute_context::instance();
    ctx.shutdown();
    if (!ctx.initialize(rhi::backend_type::directx12)) {
        say("[SKIP] 幂等分支无可用上下文: " + ctx.last_error());
        return;
    }
    rhi::device* first = rhi::get_active_device();
    const std::uint64_t gen1 = ctx.generation();
    (void)ctx.initialize(rhi::backend_type::directx12);   // 重复初始化
    expect(rhi::get_active_device() == first, "repeat_initialize_same_active_device", "");
    expect(ctx.generation() == gen1, "repeat_initialize_generation_unchanged", "");
    // 宿主已自行发布同一设备（UI/CV 宿主路径的形态），再 initialize
    rhi::set_active_device(first);
    (void)ctx.initialize(rhi::backend_type::directx12);
    expect(rhi::get_active_device() == first, "host_published_then_initialize_stable", "");
}

// ── D：生命周期 ───────────────────────────────────────────────────────────
void case_lifecycle() {
    say("---- D: 生命周期（initialize -> shutdown 三轮）----");
    auto& ctx = nn::compute::compute_context::instance();
    ctx.shutdown();
    for (int i = 0; i < 3; ++i) {
        if (!ctx.initialize(rhi::backend_type::directx12)) {
            say("[SKIP] 第 " + std::to_string(i) + " 轮重建失败: " + ctx.last_error());
            return;
        }
        expect(rhi::get_active_device() != nullptr &&
                   rhi::get_active_device() == ctx.device().get(),
               "round_reinit_publishes_device", "round=" + std::to_string(i));
        ctx.shutdown();
        expect(rhi::get_active_device() == nullptr,
               "round_shutdown_withdraws_device", "round=" + std::to_string(i));
    }
    say("[D] 三轮完成，无崩溃");
}

// ── E：时间轴在「无设备」与「有设备」两种状态下的读数 ──────────────────────
void case_timeline_state() {
    say("---- E: 时间轴状态读数 ----");
#if defined(MYLIB_PERF_TIMELINE) && MYLIB_PERF_TIMELINE
    auto* tl = rhi::debug::get_perf_timeline();
    expect(tl != nullptr, "perf_timeline_mounted", tl ? "yes" : "no");
    if (!tl) return;
    // 无设备
    nn::compute::compute_context::instance().shutdown();
    const bool av_no = tl->available();
    say("[TL] no-device: available=" + std::to_string(av_no ? 1 : 0) +
        " backend=" + tl->backend_name());
    std::vector<rhi::debug::timeline_mark> marks0;
    tl->collect(marks0);
    say("[TL] no-device: collect_marks=" + std::to_string(marks0.size()));
    expect(!av_no, "nodevice_available_false", tl->backend_name());
    expect(marks0.empty(), "nodevice_no_marks", "");
    // 有设备
    auto& ctx = nn::compute::compute_context::instance();
    if (!ctx.initialize(rhi::backend_type::directx12)) {
        say("[TL] 有设备分支跳过（无 DX12 上下文）");
        return;
    }
    const bool av_yes = tl->available();
    say("[TL] with-device: available=" + std::to_string(av_yes ? 1 : 0) +
        " backend=" + tl->backend_name());
    expect(av_yes, "withdevice_available_true", tl->backend_name());
#else
    say("[TL] 本构建 MYLIB_PERF_TIMELINE=0（时间轴未编入，跳过）");
#endif
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    rhi::force_register_all();
    case_publish();
    case_no_device();
    case_idempotent();
    case_lifecycle();
    case_timeline_state();
    say("==== g_fail=" + std::to_string(g_fail) + " ====");
    return g_fail == 0 ? 0 : 2;
}
