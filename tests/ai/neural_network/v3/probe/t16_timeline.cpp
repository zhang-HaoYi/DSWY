// t16_timeline.cpp - T16 取证探针：GPU 时间轴端到端产出（v3 纯 compute 路径）
//
// 目的（对应 T16 验证 1 的「timeline 真正产出」）：
//   在 debug 层与 rhi 时间轴同时编译开启的构建里，走与 bench V3 GPU 臂同形的路径
//   （compute_context 初始化 → office ONNX 计划 → GpuExecSession 逐节点 GPU 帧），
//   由调试层实例在退出期写出 v3_profile.json，本探针只负责跑帧并打印时间轴读数。
//   逐节点打点由执行器的 V3PROF_TL_* 插桩完成，不需要本探针自己打点。
//
// 与 bench 的关系：本探针是 bench 的代理证据——bench 目标被并行会话的运行实例
// 占用（exe 被锁）时仍能独立取证；口径与 bench 一致（同一份 office ONNX 图、同一
// GpuExecSession 路径、同一调试层开关）。
//
// 不进 ctest、不进默认构建（EXCLUDE_FROM_ALL）；定向：
//   cmake --build build --config Release --target t16_timeline
//   build\tests\Release\neural_network\t16_timeline.exe [profile_dir]
//
// 退出码：0 = 时间轴可用且产出条目；2 = 硬失败；77 = 无资产/无 DX12（跳过）。

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/gpu_device_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/gpu_executor.h"
#include "AI/neural_network/v3/run/profile_layer.h"
#include "rhi/active_device.h"
#include "rhi/force_register_all.h"

#ifndef SOURCE_DIR
#define SOURCE_DIR "."
#endif

namespace v3ns = AI::neural_network::v3;
namespace v3prof = AI::neural_network::v3::profile;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace nn = AI::neural_network;

// 调试层实例：进程级静态 ⇒ 析构在退出期写出 JSON/CSV（与 bench 同形）
#if MYLIB_V3_PROFILE
static std::unique_ptr<v3prof::layer> g_profile;
#endif

namespace {

int g_fail = 0;

void say(const std::string& s) {
    std::printf("%s\n", s.c_str());
    std::fflush(stdout);
}

using nn::Tensor;

Tensor synthetic_input(std::size_t c, std::size_t h, std::size_t w) {
    Tensor t({1, c, h, w});
    auto& v = t.values();
    std::uint32_t s = 0x9E3779B9u;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = static_cast<float>((s >> 16) & 0x3FFF) / 16383.0f;
    }
    return t;
}

}  // namespace

int main(int argc, char** argv) {
    std::string profile_dir = "build/_t16/profile_out";
    bool no_device = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--no-device") == 0) no_device = true;
        else profile_dir = argv[i];
    }
    std::error_code ec;
    std::filesystem::create_directories(profile_dir, ec);

#if MYLIB_V3_PROFILE
    g_profile = std::make_unique<v3prof::layer>(profile_dir.c_str());
    say("[probe] MYLIB_V3_PROFILE=1 profile_dir=" + profile_dir);
#else
    say("[probe] MYLIB_V3_PROFILE=0 —— 本探针必须在 =1 下构建，否则无逐节点打点");
#endif

    rhi::force_register_all();
    // 算子实现注册（与 bench 的 ensure_built_in_registered() 同源）
    nn::ensure_built_in_registered();

    // --no-device：不初始化上下文（等价「宿主从不发布设备」的旧世界），
    // 只落一份 timeline 为空的 JSON，验证无设备路径不伪造、不崩溃。
    if (no_device) {
        say("[NODEV] 跳过 compute_context 初始化（模拟无设备）");
        say("[NODEV] active_device=" +
            std::string(rhi::get_active_device() == nullptr ? "null" : "non-null"));
#if MYLIB_V3_PROFILE
        say("[NODEV] timeline_available=" +
            std::to_string(v3prof::timeline_available() ? 1 : 0) +
            " backend=" + v3prof::timeline_backend_name());
        const int fr = g_profile ? g_profile->flush_now() : -1;
        say("[NODEV] flush_now=" + std::to_string(fr) + " dir=" + profile_dir);
#endif
        say("==== g_fail=" + std::to_string(g_fail) + " ====");
        return g_fail == 0 ? 0 : 2;
    }

    auto& ctx = nn::compute::compute_context::instance();
    if (!ctx.initialize(rhi::backend_type::directx12)) {
        say("[SKIP] 无可用 DX12 上下文: " + ctx.last_error());
        return 77;
    }
    say("[DEV] active_device_published=" +
        std::string(rhi::get_active_device() == ctx.device().get() ? "1" : "0"));

    const std::string onnx_file =
        std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/models/"
                                  "yolov8n-office/yolov8n-office.onnx";
    if (!std::filesystem::exists(onnx_file)) {
        say("[SKIP] 缺资产: " + onnx_file);
        return 77;
    }

    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);

    v3f::FrontendDiagnostics diag;
    auto lower = v3f::lower_onnx_file(onnx_file, &reg, &diag);
    if (!lower.ok()) {
        say("[FAIL] ONNX lowering 失败: " + lower.message());
        return 2;
    }
    auto loaded = std::move(lower).value();

    v3c::CompileOptions copts;
    copts.thread_budget = 2;   // 与 bench 缺省 budget=2 同口径
    copts.enable_fusion = false;
    auto plan_r = v3c::compile(loaded.ir, reg, copts);
    if (!plan_r.ok()) {
        say("[FAIL] 编译失败: " + plan_r.message());
        return 2;
    }
    v3ns::ExecPlan plan = std::move(plan_r).value();
    say("[PLAN] plan_hash=" + plan.plan_hash() +
        " bitmap_version=" + plan.bitmap_version +
        " nodes=" + std::to_string(plan.nodes.size()));
    // 与 bench 的 budget=4 档同口径（仅打印台账，不跑第二遍 GPU）
    {
        v3c::CompileOptions copts4;
        copts4.thread_budget = 4;
        copts4.enable_fusion = false;
        auto p4 = v3c::compile(loaded.ir, reg, copts4);
        if (p4.ok()) {
            say("[PLAN-B4] plan_hash=" + p4.value().plan_hash() +
                " bitmap_version=" + p4.value().bitmap_version +
                " nodes=" + std::to_string(p4.value().nodes.size()));
        } else {
            say("[PLAN-B4] compile 失败: " + p4.message());
        }
    }

    if (!loaded.weights.nodes.empty()) {
        auto bind = v3f::bind_frontend_weights(plan, loaded.weights, &reg);
        if (!bind.ok()) {
            say("[FAIL] 权重回填失败: " + bind.message());
            return 2;
        }
    }

    const auto gplan = v3c::build_gpu_device_plan(plan);
    say("[DEVPLAN] available=" + std::string(gplan.available ? "1" : "0") +
        " backend=" + gplan.backend +
        " gpu_nodes=" + std::to_string(gplan.gpu_nodes) +
        " cpu_nodes=" + std::to_string(gplan.cpu_nodes));

    const Tensor input = synthetic_input(3, 160, 160);
    v3run::GpuExecOptions gopts;
    gopts.compare_per_node = false;
    v3run::GpuExecSession session(plan, gopts);
    if (!session.error().empty()) say("[WARN] session: " + session.error());
    auto up = session.upload_weights();
    if (!up.ok()) say("[WARN] 权重驻留失败: " + up.message());

    // 三帧：第一帧是首帧（惰性挂接时间轴就在这一帧的帧起点完成）
    for (int i = 0; i < 3; ++i) {
        auto r = session.run_frame(std::vector<Tensor>{input});
        if (!r.ok()) {
            say("[FAIL] GPU 帧失败: " + r.message());
            return 2;
        }
        say("[FRAME] " + std::to_string(i) + " nodes=" +
            std::to_string(r.value().stats.node_count) +
            " gpu_nodes=" + std::to_string(r.value().stats.gpu_nodes));
    }

#if MYLIB_V3_PROFILE
    // 时间轴读数只在开启态有定义（关闭态 profile_layer.h 整段消失，符合其 C1 约定）
    say("[TL] timeline_available=" +
        std::to_string(v3prof::timeline_available() ? 1 : 0) +
        " backend=" + v3prof::timeline_backend_name());
    const int fr = g_profile ? g_profile->flush_now() : -1;
    say("[profile] flush_now=" + std::to_string(fr) + " dir=" + profile_dir);
    if (!v3prof::timeline_available()) {
        say("[FAIL] 时间轴未挂接 ⇒ timeline 必为空（这是本任务要消除的形态）");
        ++g_fail;
    }
#else
    say("[TL] 本构建 MYLIB_V3_PROFILE=0：无调试层，时间轴读数不适用");
#endif

    ctx.shutdown();
    say("==== g_fail=" + std::to_string(g_fail) + " ====");
    return g_fail == 0 ? 0 : 2;
}
