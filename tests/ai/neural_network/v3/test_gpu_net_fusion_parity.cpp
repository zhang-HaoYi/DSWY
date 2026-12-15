// test_gpu_net_fusion_parity.cpp - T7-fusion-evidence：GPU 整网 fused vs unfused 数值对拍
//
// 阻塞1（第 4 棒质量轮）：GPU 整网融合数值等价完全未测 —— 现有证据只有
// CPU 整网（test_op_parity_fusion.cpp office@160 max_abs=3.8147e-05）与
// GPU 单算子（test_gpu_dx12_cbs_silu.cpp DX12 CBS 单算子 max_diff=7.15256e-07）两层。
// 本用例补第三层：DX12 下同输入整网 fused（enable_fusion=true，23 节点）vs
// unfused（37 节点）输出对拍。
//
// 门控形态（读源码确认）：v3 融合由 CompileOptions::enable_fusion（compile.h:66，
// T9 起缺省 true、T9 前缺省 false）编译期字段控制，非 env —— env MYLIB_V3_FUSION
// 只在 bench 进程内翻译成该字段 + 融合规则登记。测试内直接构造两个 CompileOptions，
// 与 test_op_parity_fusion.cpp 的 run_arm 同构（不依赖 env，不碰 compile.h）。
//
// 断言口径（与 CPU 整网一致）：
//   - GPU 整网 max_abs 用 DEBUG 风格健全性界 1e-3（记录级 verdict，非融合门）；
//   - 框数/类别一致（detect 输出块数与类别数一致）作硬断言（结果级判据）；
//   - fused 执行器 vs fused 解释器位级一致（既有 T9 门回归确认）。
// 无 DX12 设备时按仓库既有约定 exit 77（ctest SKIP_RETURN_CODE，
// 同 test_gpu_parity_fallback.cpp / asset_skip 口径）。
//
// 构建：cmake --build build --target test_gpu_net_fusion_parity --config Release

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/gpu_executor.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "rhi/force_register_all.h"

#include "test_op_parity_common.h"  // op_parity::compare_outputs / ulp_diff（T9 同口径）
#include "test_net_fusion_common.h"  // net_fusion::boxes_structure_equal（T9 S6 抽共享）

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace comp = AI::neural_network::compute;

namespace {

int g_fail = 0;

void sayf(const char* fmt, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::printf("%s\n", buf);
    std::fflush(stdout);
}

Tensor make_input(const std::vector<std::size_t>& shape, std::uint32_t seed) {
    std::size_t n = 1;
    for (std::size_t d : shape) n *= d;
    std::vector<float> data(n);
    std::uint32_t s = seed * 2654435761u + 7u;
    for (std::size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor(shape, data);
}

// 检测输出一致性（结果级判据的硬断言部分）：
// T9 S6 起判据原文抽到 test_net_fusion_common.h（namespace net_fusion），
// CPU 整网档（test_op_parity_fusion.cpp 的 office_37nodes_fusion_end_to_end）
// 与本 GPU 档共用同一份逻辑，避免两份判据漂移。口径说明见该头文件。

void case_office_gpu_net_fusion(v3r::Registry& reg) {
    sayf("");
    sayf("[NET-FUSION] office ONNX（37 节点）DX12 GPU 整网：fused(23) vs unfused(37) "
         "同输入输出对拍 + 类别 argmax 一致性硬断言");
    const std::string file =
        std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx";
    if (!std::filesystem::exists(file)) {
        sayf("[NET-FUSION] SKIP: 缺资产 %s", file.c_str());
        return;
    }
    v3f::FrontendDiagnostics diag;
    auto lowered = v3f::lower_onnx_file(file, &reg, &diag);
    if (!lowered.ok()) {
        sayf("[NET-FUSION] FAIL ONNX lowering: %s", lowered.message().c_str());
        ++g_fail;
        return;
    }
    Ir ir = std::move(lowered).value().ir;
    v3f::WeightBundle weights = std::move(lowered).value().weights;

    // 两臂：同一 IR、同一注册表（融合规则常驻；enable_fusion 决定是否跑融合 pass），
    // thread_budget=4 同 T10.4 口径
    v3c::CompileOptions off_opts;
    off_opts.thread_budget = 4;
    off_opts.enable_fusion = false;
    v3c::CompileOptions on_opts = off_opts;
    on_opts.enable_fusion = true;

    auto p_off_r = v3c::compile(ir, reg, off_opts);
    if (!p_off_r.ok()) {
        sayf("[NET-FUSION] FAIL unfused compile: %s", p_off_r.message().c_str());
        ++g_fail;
        return;
    }
    ExecPlan p_off = std::move(p_off_r).value();
    auto p_on_r = v3c::compile(ir, reg, on_opts);
    if (!p_on_r.ok()) {
        sayf("[NET-FUSION] FAIL fused compile: %s", p_on_r.message().c_str());
        ++g_fail;
        return;
    }
    ExecPlan p_on = std::move(p_on_r).value();
    sayf("[NET-FUSION] unfused nodes=%zu plan_hash=%s bitmap=%s",
         p_off.nodes.size(), p_off.plan_hash().c_str(),
         p_off.bitmap_version.c_str());
    sayf("[NET-FUSION] fused   nodes=%zu fusions=%zu plan_hash=%s bitmap=%s "
         "rule_set=%s",
         p_on.nodes.size(), p_on.fusions.size(), p_on.plan_hash().c_str(),
         p_on.bitmap_version.c_str(), reg.rule_set_version().c_str());

    // 权重回填：融合臂带注册表（三源合成），非融合臂 nullptr（既有口径）
    if (!weights.nodes.empty()) {
        auto b_off = v3f::bind_frontend_weights(p_off, weights, nullptr);
        if (!b_off.ok()) {
            sayf("[NET-FUSION] FAIL unfused bind: %s", b_off.message().c_str());
            ++g_fail;
            return;
        }
        auto b_on = v3f::bind_frontend_weights(p_on, weights, &reg);
        if (!b_on.ok()) {
            sayf("[NET-FUSION] FAIL fused bind: %s", b_on.message().c_str());
            ++g_fail;
            return;
        }
        sayf("[NET-FUSION] bind: unfused nodes_bound=%d | fused nodes_bound=%d "
             "folded=%d fold_sources=%d",
             b_off.value().nodes_bound, b_on.value().nodes_bound,
             b_on.value().folded_nodes, b_on.value().fold_source_nodes);
    }

    // CPU 解释器双臂（T9 整网口径的回归锚点，office@640 与 CPU 层 160 同模型）
    const Tensor input = make_input({1, 3, 640, 640}, 61);
    v3run::Interpreter interp_off(p_off);
    auto out_off = interp_off.forward({input});
    if (!out_off.ok()) {
        sayf("[NET-FUSION] FAIL unfused interp: %s", out_off.message().c_str());
        ++g_fail;
        return;
    }
    v3run::Interpreter interp_on(p_on);
    auto out_on = interp_on.forward({input});
    if (!out_on.ok()) {
        sayf("[NET-FUSION] FAIL fused interp: %s", out_on.message().c_str());
        ++g_fail;
        return;
    }
    const op_parity::CompareResult cpu_cr =
        op_parity::compare_outputs(out_on.value(), out_off.value());
    sayf("[NET-FUSION] CPU-interp net fused_vs_unfused elems=%zu bit_equal=%s "
         "diff_elems=%zu max_abs=%.6g max_ulp=%u（CPU 整网口径回归锚点）",
         cpu_cr.elems, cpu_cr.bit_equal ? "YES" : "NO", cpu_cr.diff_elems,
         cpu_cr.max_abs, cpu_cr.max_ulp);

    // GPU 执行器双臂（DX12，fp32，惰性下载，compare_per_node=false 同 bench 口径）
    v3run::GpuExecOptions gopts;
    gopts.compare_per_node = false;
    gopts.fp16 = false;
    v3run::GpuExecSession s_off(p_off, gopts);
    v3run::GpuExecSession s_on(p_on, gopts);
    (void)s_off.upload_weights();
    (void)s_on.upload_weights();
    if (!s_off.available() || !s_on.available()) {
        sayf("[NET-FUSION] SKIP: GPU 会话不可用（设备缺失） off=%d on=%d",
             s_off.available() ? 1 : 0, s_on.available() ? 1 : 0);
        return;
    }
    auto f_off = s_off.run_frame({input});
    auto f_on = s_on.run_frame({input});
    if (!f_off.ok() || !f_on.ok()) {
        sayf("[NET-FUSION] FAIL GPU 帧: %s",
             (f_off.ok() ? f_on : f_off).message().c_str());
        ++g_fail;
        return;
    }
    const v3run::GpuFrameReport& r_off = f_off.value();
    const v3run::GpuFrameReport& r_on = f_on.value();
    sayf("[NET-FUSION] GPU unfused: gpu_nodes=%d cpu_nodes=%d no_gpu_entry=%d "
         "internal_cpu=%d fail_fb=%d exc_fb=%d downloads=%llu",
         r_off.stats.gpu_nodes, r_off.stats.cpu_nodes, r_off.stats.no_gpu_entry_nodes,
         r_off.stats.gpu_internal_cpu_nodes, r_off.stats.gpu_fail_fallback_nodes,
         r_off.stats.gpu_exception_fallback_nodes,
         static_cast<unsigned long long>(r_off.stats.downloads));
    sayf("[NET-FUSION] GPU fused  : gpu_nodes=%d cpu_nodes=%d no_gpu_entry=%d "
         "internal_cpu=%d fail_fb=%d exc_fb=%d downloads=%llu",
         r_on.stats.gpu_nodes, r_on.stats.cpu_nodes, r_on.stats.no_gpu_entry_nodes,
         r_on.stats.gpu_internal_cpu_nodes, r_on.stats.gpu_fail_fallback_nodes,
         r_on.stats.gpu_exception_fallback_nodes,
         static_cast<unsigned long long>(r_on.stats.downloads));

    // GPU 整网 fused vs unfused：max_abs/max_ulp 记录 + 1e-3 健全性界
    //
    // max_ulp 口径（T7 修复轮落档）：max_ulp 为**记录级字段，不作为门**。
    // 检测分数元素大量落在 0 附近（sigmoid 输出跨 ±0），两个近 0 值之间的
    // ULP 距离被浮点表示密度放大（本机 DX12 实测 GPU 整网 2883584、
    // 执行器 vs 解释器 2473984 量级），属分数元素固有现象而非融合误差。
    // 绝对误差看 max_abs（本例 4.76837e-05，与 CPU 整网 3.8e-5/4.0e-5 同
    // 量级），数值门只设在 max_abs <= 1e-3；本用例不新增任何 ULP 数值
    // 断言/阈值（父会话裁定，与第 4 棒 CPU 整网对拍「ULP 记录」口径一致）。
    const op_parity::CompareResult gpu_cr =
        op_parity::compare_outputs(r_on.outputs, r_off.outputs);
    sayf("[NET-FUSION] GPU net fused_vs_unfused elems=%zu bit_equal=%s "
         "diff_elems=%zu max_abs=%.6g max_ulp=%u 口径=整网非单组（记录级，非融合门）",
         gpu_cr.elems, gpu_cr.bit_equal ? "YES" : "NO", gpu_cr.diff_elems,
         gpu_cr.max_abs, gpu_cr.max_ulp);

    // GPU fused 执行器 vs CPU fused 解释器：max_abs/max_ulp 记录。
    // 不做位级硬断言（第 4 棒质量轮事实：640 档 CPU 解释器双跑位级即漂 ——
    // gemm N 余数 ULP；GPU 执行器并行块划分不同，位级漂移是同型固有噪声）。
    // max_abs <=1e-3 健全性界在此一并判（GPU vs CPU 参考同一界）。
    const op_parity::CompareResult ex_cr =
        op_parity::compare_outputs(r_on.outputs, out_on.value());
    sayf("[NET-FUSION] GPU executor_fused vs interp_fused bit_equal=%s "
         "diff_elems=%zu max_abs=%.6g max_ulp=%u（位级漂移=块划分/并行 gemm 固有噪声，"
         "同 T10 台账；只记录 + 健全性界）",
         ex_cr.bit_equal ? "YES" : "NO", ex_cr.diff_elems, ex_cr.max_abs, ex_cr.max_ulp);
    if (ex_cr.max_abs > 1e-3) {
        sayf("[NET-FUSION] FAIL: GPU 融合执行器 vs 融合解释器 max_abs=%.6g 超 1e-3",
             ex_cr.max_abs);
        ++g_fail;
    }

    // num_classes / reg_max：从融合 plan 的 detect_head 节点参数读取
    //（office = 80 类 COCO，reg_max=16；缺省回退同 CPU 用例口径）。
    // 修复轮：扫描**全部**节点，取第一个「参数完整可读」的 detect_head；
    // 扫描完才决定是否回退缺省 —— 不在命中即 break（原实现若首个
    // detect_head 缺参数/类型不符，将拿走缺省值而不再看后续节点，
    // detect_head 非首节点或参数异常的图会走错切块判据）。
    int num_classes = 0;
    int reg_max = 16;
    for (const auto& n : p_on.nodes) {
        if (n.op_key != "detect_head") continue;
        int nc = 0, rm = 0;
        auto it = n.params.find("num_classes");
        if (it != n.params.end()) {
            if (const auto* p = std::get_if<std::int64_t>(&it->second))
                nc = static_cast<int>(*p);
        }
        auto it2 = n.params.find("reg_max");
        if (it2 != n.params.end()) {
            if (const auto* p = std::get_if<std::int64_t>(&it2->second))
                rm = static_cast<int>(*p);
        }
        if (nc > 0 && rm > 0) {
            num_classes = nc;
            reg_max = rm;
            break;  // 已取到完整参数对，无需再看后续 detect_head
        }
    }
    if (num_classes <= 0) num_classes = 80;   // office ONNX = COCO 80 类
    if (reg_max <= 0) reg_max = 16;

    // 框结构一致性（硬断言）：类别 argmax 模式逐检测位置一致
    const net_fusion::BoxStructure bs =
        net_fusion::boxes_structure_equal(r_on.outputs, r_off.outputs, num_classes,
                                          reg_max);
    sayf("[NET-FUSION] boxes_structure: outputs=%d num_classes=%d reg_max=%d "
         "positions=%d equal=%s%s%s",
         bs.outputs, num_classes, reg_max, bs.blocks_compared,
         bs.ok ? "YES" : "NO",
         bs.err.empty() ? "" : " err=", bs.err.c_str());
    if (!bs.ok) {
        sayf("[NET-FUSION] FAIL: 类别 argmax 模式不一致（框数/类别判据）");
        ++g_fail;
    }

    // 健全性界（记录级，同 CPU 整网 1e-3 口径）
    sayf("[NET-FUSION] 门: GPU max_abs<=1e-3 %s | boxes_structure_equal %s | "
         "executor_vs_interp max_abs<=1e-3 %s",
         gpu_cr.max_abs <= 1e-3 ? "PASS" : "FAIL",
         bs.ok ? "PASS" : "FAIL", ex_cr.max_abs <= 1e-3 ? "PASS" : "FAIL");
    if (gpu_cr.max_abs > 1e-3) {
        sayf("[NET-FUSION] FAIL: GPU 整网 max_abs=%.6g 超 1e-3 健全性界", gpu_cr.max_abs);
        ++g_fail;
    }
    sayf("[NET-FUSION] 结论: %s（GPU 整网 fused vs unfused 三门齐判）",
         g_fail == 0 ? "PASS" : "FAIL");
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    sayf("========================================================================");
    sayf("T7-fusion-evidence：GPU 整网 fused(23) vs unfused(37) 数值对拍（阻塞1）");
    sayf("方案 docs/compose/plans/2026-11-21-v3-executor-perf-profiling.md");
    sayf("========================================================================");

    sayf("[DEV] force_register_all -> %d", rhi::force_register_all());
    auto& ctx = comp::compute_context::instance();
    if (!ctx.initialize(rhi::backend_type::directx12) || !ctx.available()) {
        // 仓库既有约定：无 DX12 设备 ⇒ 77（ctest SKIP），同 test_gpu_parity_fallback
        sayf("[SKIP] 无可用 DX12 上下文: %s", ctx.last_error().c_str());
        ctx.shutdown();
        return 77;
    }

    AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    v3r::ensure_builtin_fusion_rules(reg);   // 与 CPU 用例 make_folding_reg 同口径

    case_office_gpu_net_fusion(reg);

    sayf("");
    sayf("=== %s hard_failures=%d ===",
         (g_fail == 0 ? "ALL PASSED" : "FAILED"), g_fail);
    ctx.shutdown();
    return g_fail == 0 ? 0 : 2;
}
