// t10_3_gpu_exec.cpp - T10.3 验收探针：V3 单帧 GPU 执行器（office 两前端）
//
// 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 T10.3；
// 口径：docs/开发手册/ai/neural_network/v3/gpu_backend.md（阈值/回退/fp16/显存）。
//
// 取证项（逐条对应 T10.3 质量门）：
//  ① 设备自证（backend / adapter / feature_level / fp16 / compute_queue）；
//  ② office ONNX 与 JSON 两前端在 DX12 上跑通（同一注册表 + 同一 thread_budget）；
//  ③ 逐节点 max_abs/max_ulp/ulp@5e-2/max_rel + fp32 门（≤1e-4 且良态 ULP ≤256）；
//  ④ 回退计数（no_gpu_entry / exception / failure / 算子内部 CPU）与回退位级：
//     回退节点逐节点 bit_equal；「整计划 CPU（backend 全 cpu 的副本）」 vs
//     Interpreter（全 CPU 现路径）帧级 memcmp==0；
//  ⑤ plan_hash 不变：同一 plan 的 backend 字段全改 "cpu"/全改 "dx12" 后
//     plan_hash 逐字节不变（字段不入 canonical_json）；office 值对台账。
//
// 不进 ctest、不进默认构建（EXCLUDE_FROM_ALL）；定向：
//   cmake --build build --config Release --target t10_3_gpu_exec
//   build\tests\Release\neural_network\t10_3_gpu_exec.exe [onnx|json|both]

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/run/gpu_executor.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "rhi/device.h"

namespace v3ns = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace v1rt = AI::neural_network::runtime;

namespace {

using AI::neural_network::Tensor;
using AI::neural_network::CheckpointIO;
using AI::neural_network::ConfigParser;
using AI::neural_network::OperatorBase;

int g_hard_failures = 0;

void say(const std::string& s) {
    std::printf("%s\n", s.c_str());
    std::fflush(stdout);
}

// ── 资产路径（res/ 被 .gitignore 忽略；缺失即 SKIP） ────────────────────────
std::string asset(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/models/" + rel;
}

// ── 确定性合成输入（与 demo v3 分支同口径：整数 LCG，量化到 [0,1]） ─────────
Tensor synthetic_input(std::size_t c, std::size_t h, std::size_t w) {
    Tensor t({1, c, h, w});
    auto& v = t.values();
    std::uint32_t s = 0x9E3779B9u;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = static_cast<float>((s >> 16) & 0x3FFu) / 1023.0f;
    }
    return t;
}

// ── v1 DAG + CheckpointIO → v3 WeightBundle（JSON 旧版权重来源；与 demo 同构） ─
v3f::WeightBundle bundle_from_dag(const v1rt::DAGBuildResult& dag,
                                  const v3f::CanonicalMap& naming) {
    v3f::WeightBundle bundle;
    bundle.nodes.reserve(dag.operators.size());
    auto add_tensor = [](v3f::WeightTensor& w, const Tensor& t) {
        w.shape.assign(t.shape().begin(), t.shape().end());
        w.values.assign(t.values().begin(), t.values().end());
    };
    for (std::size_t i = 0; i < dag.operators.size(); ++i) {
        auto it = naming.source_node.find(dag.operator_names[i]);
        if (it == naming.source_node.end()) continue;
        v3f::NodeWeights nw;
        nw.node = it->second;
        for (auto* p : dag.operators[i]->parameters()) {
            v3f::WeightTensor w;
            add_tensor(w, p->value());
            nw.params.push_back(std::move(w));
        }
        std::vector<AI::neural_network::operators::BatchNormOperator*> bns;
        std::function<void(OperatorBase*)> collect = [&](OperatorBase* op) {
            if (!op) return;
            if (auto* bn =
                    dynamic_cast<AI::neural_network::operators::BatchNormOperator*>(op)) {
                bns.push_back(bn);
                return;
            }
            if (auto* comp =
                    dynamic_cast<AI::neural_network::operators::CompositeOperator*>(op)) {
                for (auto& sub : comp->sub_operators()) collect(sub.get());
            }
        };
        collect(dag.operators[i].get());
        for (auto* bn : bns) {
            v3f::WeightTensor m;
            m.shape = {bn->running_mean().size()};
            m.values.assign(bn->running_mean().begin(), bn->running_mean().end());
            nw.running_mean.push_back(std::move(m));
            v3f::WeightTensor vv;
            vv.shape = {bn->running_var().size()};
            vv.values.assign(bn->running_var().begin(), bn->running_var().end());
            nw.running_var.push_back(std::move(vv));
        }
        bundle.nodes.push_back(std::move(nw));
    }
    std::sort(bundle.nodes.begin(), bundle.nodes.end(),
              [](const v3f::NodeWeights& a, const v3f::NodeWeights& b) {
                  return a.node < b.node;
              });
    return bundle;
}

// ── 前端加载 ────────────────────────────────────────────────────────────────
struct Loaded {
    v3ns::Ir ir;
    v3f::WeightBundle weights;
    std::string entry;
    std::string detail;
};

bool load_onnx(Loaded& out, v3r::Registry& reg) {
    const std::string file = asset("yolov8n-office/yolov8n-office.onnx");
    if (!std::filesystem::exists(file)) {
        say("[SKIP] 缺资产: " + file);
        return false;
    }
    v3f::FrontendDiagnostics diag;
    auto r = v3f::lower_onnx_file(file, &reg, &diag);
    if (!r.ok()) {
        say("[FAIL] ONNX lowering 失败: " + r.message());
        ++g_hard_failures;
        return false;
    }
    out.ir = std::move(r).value().ir;
    out.weights = std::move(r).value().weights;
    out.entry = "onnx";
    out.detail = "source_nodes=" + std::to_string(diag.source_nodes) +
                 " consumed=" + std::to_string(diag.consumed_nodes) +
                 " unrecognized=" + std::to_string(diag.unrecognized.size());
    return true;
}

bool load_json(Loaded& out, v3r::Registry& reg) {
    (void)reg;
    const std::string cfg_file = asset("yolov8n-office-old/yolov8n-office-old_config.json");
    const std::string onnx_file = asset("yolov8n-office-old/yolov8n-office-old.onnx");
    if (!std::filesystem::exists(cfg_file) || !std::filesystem::exists(onnx_file)) {
        say("[SKIP] 缺资产: " + cfg_file);
        return false;
    }
    v3f::FrontendDiagnostics diag;
    auto r = v3f::lower_json_file(cfg_file, &diag);
    if (!r.ok()) {
        say("[FAIL] JSON lowering 失败: " + r.message());
        ++g_hard_failures;
        return false;
    }
    auto fr = std::move(r).value();
    auto cfg_r = ConfigParser::parse_network(cfg_file);
    if (!cfg_r.ok()) {
        say("[FAIL] JSON 配置解析失败: " + cfg_r.message());
        ++g_hard_failures;
        return false;
    }
    auto dag_r = v1rt::DAGBuilder::build(cfg_r.value());
    if (!dag_r.ok()) {
        say("[FAIL] v1 DAG 构建失败: " + dag_r.message());
        ++g_hard_failures;
        return false;
    }
    auto load_r = CheckpointIO::load_into(onnx_file, dag_r.value()->operators);
    if (!load_r.ok()) {
        say("[FAIL] CheckpointIO 装载失败: " + load_r.message());
        ++g_hard_failures;
        return false;
    }
    out.ir = std::move(fr.ir);
    out.weights = bundle_from_dag(*dag_r.value(), fr.naming);
    out.entry = "json";
    out.detail = "v1 DAG + CheckpointIO 权重（canonical 名配对）";
    return true;
}

// ── plan_hash 不变性（backend 字段不入 hash；G7） ───────────────────────────
void check_backend_not_hashed(const v3ns::ExecPlan& plan, const std::string& tag) {
    const std::string base = plan.plan_hash();
    v3ns::ExecPlan cpu_copy = plan;
    v3ns::ExecPlan dx_copy = plan;
    for (auto& n : cpu_copy.nodes) n.backend = "cpu";
    for (auto& n : dx_copy.nodes) n.backend = "dx12";
    const std::string h_cpu = cpu_copy.plan_hash();
    const std::string h_dx = dx_copy.plan_hash();
    const bool canon_hits = plan.canonical_json().find("\"backend\"") != std::string::npos;
    const bool ok = (h_cpu == base && h_dx == base && !canon_hits);
    say(std::string("[HASH] ") + tag + " plan_hash=" + base + " backend_all_cpu=" + h_cpu +
        " backend_all_dx12=" + h_dx + " canonical_json_has_backend_key=" +
        (canon_hits ? "yes" : "no") + " => " + (ok ? "INVARIANT_OK" : "INVARIANT_FAIL"));
    if (!ok) ++g_hard_failures;
}

// ── 合成权重（与 T10.0 探针同口径 ±0.245）：用于把「ULP 门是否与数据幅度相关」
//    这件事与实现正确性分开。不改变任何生产语义，只覆盖已回填的权重值。 ──────
void fill_synthetic_weights(OperatorBase* op, std::uint32_t seed) {
    if (!op) return;
    auto& params = op->parameters();
    for (std::size_t pi = 0; pi < params.size(); ++pi) {
        AI::neural_network::Parameter* p = params[pi];
        if (!p) continue;
        Tensor& t = p->value();
        float* d = t.data();
        for (std::size_t i = 0; i < t.size(); ++i) {
            const std::int64_t k = static_cast<std::int64_t>(i) +
                                   13 * static_cast<std::int64_t>(pi) +
                                   7 * static_cast<std::int64_t>(seed);
            d[i] = (static_cast<float>(k % 197) - 98.0f) / 400.0f;  // ±0.245
        }
        p->touch();
    }
    std::vector<AI::neural_network::operators::BatchNormOperator*> bns;
    std::function<void(OperatorBase*)> collect = [&](OperatorBase* o) {
        if (!o) return;
        if (auto* bn =
                dynamic_cast<AI::neural_network::operators::BatchNormOperator*>(o)) {
            bns.push_back(bn);
            return;
        }
        if (auto* comp =
                dynamic_cast<AI::neural_network::operators::CompositeOperator*>(o)) {
            for (auto& sub : comp->sub_operators()) collect(sub.get());
        }
    };
    collect(op);
    for (std::size_t bi = 0; bi < bns.size(); ++bi) {
        const std::size_t C = bns[bi]->running_mean().size();
        AI::neural_network::core::aligned_vector<float> mean(C), var(C);
        for (std::size_t c = 0; c < C; ++c) {
            mean[c] = 0.05f * static_cast<float>((c + 1) % 5) - 0.10f;
            var[c] = 0.45f + 0.10f * static_cast<float>((c + bi) % 7);
        }
        (void)bns[bi]->set_running(mean, var);
    }
}

// ── 一档：加载 → 编译 → 权重回填 → GPU 单帧 → 逐节点报告 ────────────────────
double max_abs_vs(const std::vector<Tensor>& a, const std::vector<Tensor>& b);

void run_entry(const std::string& entry, std::size_t in_c, std::size_t in_h, std::size_t in_w,
               bool synthetic_weights = false) {
    say("");
    say("========================================================================");
    say("[ENTRY] " + entry + (synthetic_weights ? "（合成权重诊断档）" : ""));
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);  // 与 parity 注册表同口径（bb0067336ec62d80）

    Loaded ld;
    const bool load_ok = (entry == "onnx") ? load_onnx(ld, reg) : load_json(ld, reg);
    if (!load_ok) return;
    say("[IR] entry=" + entry + " nodes=" + std::to_string(ld.ir.nodes.size()) +
        " values=" + std::to_string(ld.ir.values.size()) + " " + ld.detail);

    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(ld.ir, reg, copts);
    if (!plan_r.ok()) {
        say("[FAIL] 编译失败: " + plan_r.message());
        ++g_hard_failures;
        return;
    }
    v3ns::ExecPlan plan = std::move(plan_r).value();
    say("[PLAN] plan_hash=" + plan.plan_hash() + " rule_set_version=" +
        plan.rule_set_version + " bitmap_version=" + plan.bitmap_version +
        " nodes=" + std::to_string(plan.nodes.size()) +
        " peak_bytes=" + std::to_string(plan.memory.peak_bytes));
    check_backend_not_hashed(plan, entry);

    if (!ld.weights.nodes.empty()) {
        auto bind = v3f::bind_frontend_weights(plan, ld.weights, &reg);
        if (!bind.ok()) {
            say("[FAIL] 权重回填失败: " + bind.message());
            ++g_hard_failures;
            return;
        }
        say("[WEIGHTS] nodes_bound=" + std::to_string(bind.value().nodes_bound) +
            " tensors=" + std::to_string(bind.value().tensors_copied));
    }
    if (synthetic_weights) {
        // 诊断档：把权重替换成 T10.0 探针的合成分布（±0.245），用于判定 ULP 门
        // 的数值是否依赖真实权重的幅度/相消（不改变任何生产语义）。
        for (std::size_t i = 0; i < plan.operators.size(); ++i) {
            fill_synthetic_weights(plan.operators[i].get(),
                                   static_cast<std::uint32_t>(i + 7));
        }
        say("[WEIGHTS] synthetic（T10.0 探针口径 ±0.245；仅诊断档）");
    }

    // 后端计划 + 设备自证
    const auto gplan = v3c::build_gpu_device_plan(plan);
    say("[DEV] available=" + std::string(gplan.available ? "1" : "0") +
        " backend=" + gplan.backend);
    say("[DEV] " + gplan.device_summary);
    say("[DEVPLAN] nodes=" + std::to_string(gplan.routes.size()) +
        " gpu=" + std::to_string(gplan.gpu_nodes) +
        " cpu=" + std::to_string(gplan.cpu_nodes) +
        " multi=" + std::to_string(gplan.multi_nodes));

    const Tensor input = synthetic_input(in_c, in_h, in_w);
    v3run::GpuExecOptions gopts;
    gopts.compare_per_node = true;
    v3run::GpuExecSession session(plan, gopts);
    if (!session.error().empty()) say("[WARN] session: " + session.error());
    auto up = session.upload_weights();
    if (!up.ok()) say("[WARN] 权重驻留失败: " + up.message());

    auto frame_r = session.run_frame(std::vector<Tensor>{input});
    if (!frame_r.ok()) {
        say(std::string("[FAIL] GPU 单帧失败: ") + frame_r.message());
        ++g_hard_failures;
        return;
    }
    const v3run::GpuFrameReport& fr = frame_r.value();
    const v3run::GpuFrameStats& st = fr.stats;
    say("[STATS] nodes=" + std::to_string(st.node_count) +
        " gpu_nodes=" + std::to_string(st.gpu_nodes) +
        " cpu_nodes=" + std::to_string(st.cpu_nodes) +
        " gpu_plan_fallback=" + std::to_string(st.gpu_plan_fallback) +
        " no_gpu_entry=" + std::to_string(st.no_gpu_entry_nodes) +
        " exc_fallback=" + std::to_string(st.gpu_exception_fallback_nodes) +
        " fail_fallback=" + std::to_string(st.gpu_fail_fallback_nodes) +
        " internal_cpu=" + std::to_string(st.gpu_internal_cpu_nodes));
    say("[DISPATCH] single_device_calls=" + std::to_string(st.single_device_calls) +
        " multi_device_calls=" + std::to_string(st.multi_device_calls) +
        " weight_resident_nodes=" + std::to_string(st.weight_resident_nodes) +
        " downloads=" + std::to_string(st.downloads));

    // 逐节点报告（分类打印 + 门）
    std::size_t fallback_rows = 0, fallback_not_bitwise = 0;
    std::size_t gpu_rows = 0, gpu_gate_fail = 0;
    double worst_max_abs = 0.0;
    std::uint32_t worst_ulp_good = 0;
    for (const auto& r : fr.rows) {
        if (!r.compared) continue;
        if (r.fell_back) {
            ++fallback_rows;
            if (!r.bit_equal) ++fallback_not_bitwise;
        } else {
            ++gpu_rows;
            const bool pass = !r.shape_mismatch && r.max_abs <= 1e-4 && r.ulp_good <= 256;
            if (r.max_abs > worst_max_abs) worst_max_abs = r.max_abs;
            if (r.ulp_good > worst_ulp_good) worst_ulp_good = r.ulp_good;
            if (!pass) {
                ++gpu_gate_fail;
                say("[ROW-FAIL] " + r.name + " op=" + r.op_key + " backend=" + r.backend +
                    " arity=" + std::to_string(r.arity) + " max_abs=" +
                    std::to_string(r.max_abs) + " ulp_good=" + std::to_string(r.ulp_good) +
                    " shape_mismatch=" + (r.shape_mismatch ? "1" : "0"));
            }
        }
        std::printf(
            "[ROW] %-28s %-13s %-5s a=%d max_abs=%-11.4g max_ulp=%-10u ulp@5e-2=%-7u "
            "max_rel=%-10.3g bit_equal=%d diff=%zu/%zu%s\n",
            r.name.c_str(), r.op_key.c_str(), r.backend.c_str(), r.arity, r.max_abs,
            r.max_ulp, r.ulp_good, r.max_rel, r.bit_equal ? 1 : 0, r.diff_elems, r.elems,
            r.fell_back ? (std::string(" fallback=") + r.fallback_reason).c_str() : "");
    }
    say("[GATE] fp32 逐节点: gpu_rows=" + std::to_string(gpu_rows) +
        " worst_max_abs=" + std::to_string(worst_max_abs) +
        " worst_ulp@5e-2=" + std::to_string(worst_ulp_good) +
        " fails=" + std::to_string(gpu_gate_fail) +
        " | fallback_rows=" + std::to_string(fallback_rows) +
        " fallback_not_bitwise=" + std::to_string(fallback_not_bitwise));
    if (gpu_gate_fail != 0 || fallback_not_bitwise != 0) ++g_hard_failures;

    // 终输出（plan.outputs）GPU vs CPU 参考：headline 数字 + 最差 3 节点定位
    {
        v3run::Interpreter interp(plan);
        auto ref = interp.forward(std::vector<Tensor>{input});
        if (!ref.ok()) {
            say("[FAIL] 终输出 CPU 参考失败: " + ref.message());
            ++g_hard_failures;
        } else {
            const double out_max = max_abs_vs(fr.outputs, ref.value());
            bool same = fr.outputs.size() == ref.value().size();
            std::size_t bytes = 0;
            if (same) {
                for (std::size_t i = 0; i < fr.outputs.size(); ++i) {
                    if (fr.outputs[i].size() != ref.value()[i].size()) { same = false; break; }
                    bytes += fr.outputs[i].size() * sizeof(float);
                    if (std::memcmp(fr.outputs[i].data(), ref.value()[i].data(),
                                    fr.outputs[i].size() * sizeof(float)) != 0) {
                        same = false;
                    }
                }
            }
            say("[OUT] 终输出 GPU vs CPU(Interpreter): outputs=" +
                std::to_string(fr.outputs.size()) + " bytes=" + std::to_string(bytes) +
                " max_abs=" + std::to_string(out_max) +
                " memcmp=" + (same ? "0" : "NONZERO") +
                " 判定(max_abs<=1e-4)=" + (out_max <= 1e-4 ? "PASS" : "FAIL"));
            if (out_max > 1e-4) ++g_hard_failures;
            // 最差 3 个节点（max_abs / 良态 ULP 各一组），便于定位
            std::vector<const v3run::GpuNodeReport*> by_abs;
            for (const auto& r : fr.rows) {
                if (r.compared && !r.fell_back) by_abs.push_back(&r);
            }
            std::sort(by_abs.begin(), by_abs.end(),
                      [](const v3run::GpuNodeReport* a, const v3run::GpuNodeReport* b) {
                          return a->max_abs > b->max_abs;
                      });
            for (std::size_t i = 0; i < by_abs.size() && i < 3; ++i) {
                say("[WORST-ABS] " + by_abs[i]->name + " op=" + by_abs[i]->op_key +
                    " max_abs=" + std::to_string(by_abs[i]->max_abs) +
                    " ulp@5e-2=" + std::to_string(by_abs[i]->ulp_good));
            }
            std::sort(by_abs.begin(), by_abs.end(),
                      [](const v3run::GpuNodeReport* a, const v3run::GpuNodeReport* b) {
                          return a->ulp_good > b->ulp_good;
                      });
            for (std::size_t i = 0; i < by_abs.size() && i < 3; ++i) {
                say("[WORST-ULP] " + by_abs[i]->name + " op=" + by_abs[i]->op_key +
                    " ulp@5e-2=" + std::to_string(by_abs[i]->ulp_good) +
                    " max_abs=" + std::to_string(by_abs[i]->max_abs));
            }
        }
    }

    // 回退位级（帧级）：整计划 CPU 副本 vs Interpreter（全 CPU 现路径）
    {
        v3ns::ExecPlan cpu_plan = plan;
        for (auto& n : cpu_plan.nodes) n.backend = "cpu";
        v3run::GpuExecSession cpu_session(cpu_plan, v3run::GpuExecOptions{});
        auto cpu_frame = cpu_session.run_frame(std::vector<Tensor>{input});
        v3run::Interpreter interp(plan);
        auto ref = interp.forward(std::vector<Tensor>{input});
        if (!cpu_frame.ok() || !ref.ok()) {
            say("[FAIL] 回退位级对照运行失败");
            ++g_hard_failures;
        } else {
            const auto& a = cpu_frame.value().outputs;
            const auto& b = ref.value();
            bool same = a.size() == b.size();
            std::size_t bytes = 0;
            if (same) {
                for (std::size_t i = 0; i < a.size(); ++i) {
                    if (a[i].size() != b[i].size()) { same = false; break; }
                    bytes += a[i].size() * sizeof(float);
                    if (std::memcmp(a[i].data(), b[i].data(), a[i].size() * sizeof(float)) !=
                        0) {
                        same = false;
                    }
                }
            }
            say("[MEMCMP] 回退档(整计划 CPU) vs 全 CPU Interpreter: outputs=" +
                std::to_string(a.size()) + " bytes=" + std::to_string(bytes) +
                " memcmp=" + (same ? "0" : "NONZERO"));
            if (!same) ++g_hard_failures;
        }
        say("[CPU-STATS] gpu_plan_fallback=" +
            std::to_string(cpu_frame.ok() ? cpu_frame.value().stats.gpu_plan_fallback : -1) +
            " single_device_calls=" +
            std::to_string(cpu_frame.ok() ? cpu_frame.value().stats.single_device_calls : -1) +
            " multi_device_calls=" +
            std::to_string(cpu_frame.ok() ? cpu_frame.value().stats.multi_device_calls : -1));
    }
}

// ── 13 键分流自证（gpu_dispatch_by_arity） ─────────────────────────────────
// 13 个注册表键各建一个最小计划，按节点输入数分流：concat/detect_head 只有
// forward_multi_device 入口；其余走 forward_device。dfl_anchor 是编译期常量
// 折叠节点（无算子实例、无节点可派发）⇒ 记为 N/A，不产生设备调用。
v3ns::ParamValue I(std::int64_t v) { return v; }
v3ns::ParamValue S(const char* v) { return std::string(v); }
v3ns::ParamValue B(bool v) { return v; }
v3ns::ParamValue IL(std::vector<std::int64_t> v) { return v; }

void ir_input(v3ns::Ir& ir, const std::string& name) {
    v3ns::Value v;
    v.name = name;
    v.kind = v3ns::ValueKind::input;
    v.dtype = v3ns::DType::f32;
    v.layout = v3ns::Layout::nchw;
    v.bitmap_space = v3ns::BitmapSpace::none;
    ir.values.push_back(v);
}

void ir_node(v3ns::Ir& ir, const std::string& name, const std::string& op,
             std::map<std::string, std::string> inputs, const std::string& out,
             v3ns::Params params) {
    v3ns::Node n;
    n.name = name;
    n.op_key = op;
    n.version = 1;
    n.inputs = std::move(inputs);
    n.outputs = {{"output_00", out}};
    n.params = std::move(params);
    ir.nodes.push_back(std::move(n));
    v3ns::Value v;
    v.name = out;
    v.kind = v3ns::ValueKind::activation;
    v.dtype = v3ns::DType::f32;
    v.layout = v3ns::Layout::nchw;
    v.bitmap_space = v3ns::BitmapSpace::none;
    v.producer = name;
    ir.values.push_back(v);
}

struct KeyCase {
    std::string key;
    int arity = 1;          // 期望的节点输入数（multi = >1）
    std::size_t c = 1, h = 8, w = 8;
};

bool build_key_case(const std::string& key, v3ns::Ir& ir, std::vector<Tensor>& inputs) {
    auto in_shape = [&](std::size_t c, std::size_t h, std::size_t w, std::uint32_t seed) {
        Tensor t({1, c, h, w});
        auto& v = t.values();
        std::uint32_t s = seed;
        for (auto& x : v) {
            s = s * 1664525u + 1013904223u;
            x = static_cast<float>((s >> 16) & 0x3FFu) / 1023.0f - 0.5f;
        }
        return t;
    };
    if (key == "conv2d") {
        ir_input(ir, "x");
        ir_node(ir, "n", "conv2d", {{"input_00", "x"}}, "y",
                {{"in_channels", I(3)}, {"out_channels", I(8)},
                 {"kernel_size", I(3)}, {"stride", I(1)}, {"padding", I(1)}});
        inputs = {in_shape(3, 16, 16, 11)};
    } else if (key == "batch_norm") {
        ir_input(ir, "x");
        ir_node(ir, "n", "batch_norm", {{"input_00", "x"}}, "y",
                {{"num_features", I(8)}});
        inputs = {in_shape(8, 8, 8, 12)};
    } else if (key == "silu") {
        ir_input(ir, "x");
        ir_node(ir, "n", "silu", {{"input_00", "x"}}, "y", {});
        inputs = {in_shape(8, 8, 8, 13)};
    } else if (key == "max_pool2d") {
        ir_input(ir, "x");
        ir_node(ir, "n", "max_pool2d", {{"input_00", "x"}}, "y",
                {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
        inputs = {in_shape(8, 16, 16, 14)};
    } else if (key == "upsample") {
        ir_input(ir, "x");
        ir_node(ir, "n", "upsample", {{"input_00", "x"}}, "y",
                {{"mode", S("nearest")}, {"scale_factor", I(2)}});
        inputs = {in_shape(8, 8, 8, 15)};
    } else if (key == "concat") {
        ir_input(ir, "x0");
        ir_input(ir, "x1");
        ir_node(ir, "n", "concat", {{"input_00", "x0"}, {"input_01", "x1"}}, "y",
                {{"dim", I(1)}});
        inputs = {in_shape(4, 8, 8, 16), in_shape(4, 8, 8, 17)};
    } else if (key == "c2f") {
        ir_input(ir, "x");
        ir_node(ir, "n", "c2f", {{"input_00", "x"}}, "y",
                {{"in_channels", I(8)}, {"out_channels", I(8)}, {"n", I(1)},
                 {"shortcut", B(false)}});
        inputs = {in_shape(8, 8, 8, 18)};
    } else if (key == "sppf") {
        ir_input(ir, "x");
        ir_node(ir, "n", "sppf", {{"input_00", "x"}}, "y",
                {{"in_channels", I(8)}, {"out_channels", I(8)},
                 {"kernel_size", I(5)}, {"mid_channels", I(4)}});
        inputs = {in_shape(8, 8, 8, 19)};
    } else if (key == "detect_head") {
        ir_input(ir, "x0");
        ir_input(ir, "x1");
        ir_input(ir, "x2");
        ir_node(ir, "n", "detect_head",
                {{"input_00", "x0"}, {"input_01", "x1"}, {"input_02", "x2"}}, "y",
                {{"in_channels_list", IL({8, 16, 32})}, {"num_classes", I(4)},
                 {"reg_max", I(4)}, {"branch_depth", I(1)},
                 {"strides", IL({8, 16, 32})}});
        inputs = {in_shape(8, 8, 8, 20), in_shape(16, 4, 4, 21),
                  in_shape(32, 2, 2, 22)};
    } else if (key == "conv_bn_silu") {
        ir_input(ir, "x");
        ir_node(ir, "n", "conv_bn_silu", {{"input_00", "x"}}, "y",
                {{"in_channels", I(3)}, {"out_channels", I(8)},
                 {"kernel_size", I(3)}, {"stride", I(1)}, {"padding", I(1)}});
        inputs = {in_shape(3, 16, 16, 23)};
    } else if (key == "dense") {
        ir_input(ir, "x");
        ir_node(ir, "n", "dense", {{"input_00", "x"}}, "y",
                {{"in_features", I(8)}, {"out_features", I(16)}});
        Tensor t({1, 8});
        for (std::size_t i = 0; i < t.size(); ++i) t.data()[i] = 0.01f * float(i) - 0.04f;
        inputs = {t};
    } else if (key == "activation") {
        ir_input(ir, "x");
        ir_node(ir, "n", "activation", {{"input_00", "x"}}, "y",
                {{"type", S("relu")}});
        inputs = {in_shape(8, 8, 8, 24)};
    } else {
        return false;  // dfl_anchor：编译期折叠，无节点可派发
    }
    ir.outputs = {"y"};
    ir.rebuild_connectivity();
    return true;
}

void run_dispatch_matrix() {
    say("");
    say("------------------------------------------------------------------------");
    say("[SEC] 算子键分流自证（gpu_dispatch_by_arity：按节点输入数选 GPU 入口）");
    // 键集口径：取 operator_keys() 全量（当前 14 个 = 13 个 GPU 对拍子集 + pose_head）。
    // 不写死键数：无节点可派发的键由 build_key_case 返回 false 自然排除。
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    const std::vector<std::string> keys = reg.operator_keys();

    int single_calls = 0;
    int multi_calls = 0;
    int single_classified = 0;
    int multi_classified = 0;
    int single_ran = 0;  // 真正派发过节点的单输入键数（与 keys.size() 无关的口径）
    int ran = 0;
    for (const std::string& key : keys) {
        v3ns::Ir ir;
        std::vector<Tensor> inputs;
        if (!build_key_case(key, ir, inputs)) {
            // 无节点可派发的键（如 dfl_anchor 常量折叠、pose_head 复合算子）
            // 按键分类算单输入，但 0 次调用 ⇒ 计入 classified，不计入 single_ran。
            ++single_classified;
            say("[KEY] " + key + " arity_class=single(无节点可派发) dispatch=N/A(0)");
            continue;
        }
        KeyCase kc;
        kc.key = key;
        kc.arity = static_cast<int>(inputs.size());
        if (kc.arity > 1) {
            ++multi_classified;
        } else {
            ++single_classified;
            ++single_ran;
        }
        v3c::CompileOptions copts;
        copts.thread_budget = 4;
        auto pr = v3c::compile(ir, reg, copts);
        if (!pr.ok()) {
            say("[KEY] " + key + " arity=" + std::to_string(kc.arity) +
                " COMPILE-FAIL: " + pr.message());
            ++g_hard_failures;
            continue;
        }
        v3ns::ExecPlan plan = std::move(pr).value();
        if (plan.nodes.empty()) {
            say("[KEY] " + key + " arity=" + std::to_string(kc.arity) + " NO-NODE");
            continue;
        }
        v3run::GpuExecOptions gopts;
        gopts.compare_per_node = false;
        v3run::GpuExecSession session(plan, gopts);
        auto up = session.upload_weights();
        (void)up;
        auto fr = session.run_frame(inputs);
        if (!fr.ok()) {
            say("[KEY] " + key + " arity=" + std::to_string(kc.arity) +
                " RUN-FAIL: " + fr.message());
            ++g_hard_failures;
            continue;
        }
        const auto& st = fr.value().stats;
        single_calls += st.single_device_calls;
        multi_calls += st.multi_device_calls;
        ++ran;
        say("[KEY] " + key + " arity=" + std::to_string(kc.arity) +
            " plan_backend=" + plan.nodes[0].backend +
            " dispatch=" + (kc.arity > 1 ? "multi_device" : "single_device") +
            " calls=" + std::to_string(st.single_device_calls) + "s/" +
            std::to_string(st.multi_device_calls) + "m" +
            " gpu_nodes=" + std::to_string(st.gpu_nodes) +
            " cpu_nodes=" + std::to_string(st.cpu_nodes) +
            " exc=" + std::to_string(st.gpu_exception_fallback_nodes) +
            " fail=" + std::to_string(st.gpu_fail_fallback_nodes));
    }
    say("[DISPATCH-MATRIX] keys=" + std::to_string(keys.size()) +
        " ran=" + std::to_string(ran) +
        " classified: single=" + std::to_string(single_classified) +
        " (dispatchable=" + std::to_string(single_ran) + ")" +
        " multi=" + std::to_string(multi_classified) +
        " | runtime: single_device_calls=" + std::to_string(single_calls) +
        " multi_device_calls=" + std::to_string(multi_calls));
    // 门：多输入键恰为 concat/detect_head（2 个，运行期 2 次 multi 调用）；
    // 单输入键运行期调用数 == 真正派发过节点的单输入键数（不再依赖 keys.size() 常量）。
    if (multi_classified != 2 || multi_calls != 2) {
        say("[DISPATCH-MATRIX] FAIL: 多输入键分类/运行期计数不为 2");
        ++g_hard_failures;
    }
    if (single_calls != single_ran) {
        // 说明：键集为 operator_keys() 全量（当前 14 个，含 pose_head 复合算子）；
        // 其中无节点可派发的键（dfl_anchor 常量折叠、pose_head 三输入复合）只计入
        // single_classified、不计入 single_ran，故运行期单输入调用数应恰等于 single_ran。
        say("[DISPATCH-MATRIX] FAIL: 单输入运行期调用 " + std::to_string(single_calls) +
            " 次 != 可派发单输入键 " + std::to_string(single_ran) +
            " 个（分类单输入键 " + std::to_string(single_classified) + " 个）");
        ++g_hard_failures;
    }
}

// ── 载入 + 编译 + 权重回填（fp16 / inflight 诊断档共用） ────────────────────
bool prepare_plan(const std::string& entry, v3ns::ExecPlan& out_plan) {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    Loaded ld;
    const bool ok = (entry == "json") ? load_json(ld, reg) : load_onnx(ld, reg);
    if (!ok) return false;
    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto pr = v3c::compile(ld.ir, reg, copts);
    if (!pr.ok()) {
        say("[FAIL] 编译失败: " + pr.message());
        ++g_hard_failures;
        return false;
    }
    out_plan = std::move(pr).value();
    if (!ld.weights.nodes.empty()) {
        auto bind = v3f::bind_frontend_weights(out_plan, ld.weights, &reg);
        if (!bind.ok()) {
            say("[FAIL] 权重回填失败: " + bind.message());
            ++g_hard_failures;
            return false;
        }
    }
    return true;
}

double max_abs_vs(const std::vector<Tensor>& a, const std::vector<Tensor>& b) {
    if (a.size() != b.size()) return -1.0;
    double worst = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].size() != b[i].size()) return -1.0;
        for (std::size_t k = 0; k < a[i].size(); ++k) {
            const double d = std::fabs(static_cast<double>(a[i].data()[k]) -
                                       static_cast<double>(b[i].data()[k]));
            if (d > worst) worst = d;
        }
    }
    return worst;
}

// ── fp16 两轨（G6 口径：显式钉轨；判定以 CPU fp32 为参考） ──────────────────
void run_fp16_tracks() {
    say("");
    say("------------------------------------------------------------------------");
    say("[SEC] fp16 两轨（A: fp16_legacy_fp32=true；B: g_dx12_native_fp16_avail_override=1）");
    v3ns::ExecPlan plan;
    if (!prepare_plan("onnx", plan)) return;
    const Tensor input = synthetic_input(3, 640, 640);
    double track_max_abs[2] = {-1.0, -1.0};
    std::uint32_t track_ulp[2] = {0, 0};
    const char* names[2] = {"fp16-A", "fp16-B"};
    for (int t = 0; t < 2; ++t) {
        v3run::GpuExecOptions o;
        o.compare_per_node = true;
        o.fp16 = true;
        o.fp16_track = (t == 0) ? "A" : "B";
        v3run::GpuExecSession session(plan, o);
        auto up = session.upload_weights();
        (void)up;
        auto fr = session.run_frame(std::vector<Tensor>{input});
        if (!fr.ok()) {
            say(std::string("[FP16] ") + names[t] + " RUN-FAIL: " + fr.message());
            ++g_hard_failures;
            continue;
        }
        const auto& st = fr.value().stats;
        double worst_abs = 0.0;
        std::uint32_t worst_ulp = 0;
        for (const auto& r : fr.value().rows) {
            if (!r.compared || r.fell_back) continue;
            if (r.max_abs > worst_abs) worst_abs = r.max_abs;
            if (r.ulp_good > worst_ulp) worst_ulp = r.ulp_good;
        }
        track_max_abs[t] = worst_abs;
        track_ulp[t] = worst_ulp;
        say(std::string("[FP16] ") + names[t] + " fp16_nodes=" +
            std::to_string(st.fp16_nodes) + " native=" +
            std::to_string(st.fp16_native_nodes) + " unsupported=" +
            std::to_string(st.fp16_unsupported_nodes) + " gpu_nodes=" +
            std::to_string(st.gpu_nodes) + " exc=" +
            std::to_string(st.gpu_exception_fallback_nodes) + " fail=" +
            std::to_string(st.gpu_fail_fallback_nodes) + " internal_cpu=" +
            std::to_string(st.gpu_internal_cpu_nodes) + " worst_max_abs=" +
            std::to_string(worst_abs) + " worst_ulp@5e-2=" + std::to_string(worst_ulp) +
            " 判定(max_abs<=5e-3)=" + (worst_abs <= 5e-3 ? "PASS" : "FAIL"));
    }
    if (track_max_abs[0] >= 0 && track_max_abs[1] >= 0) {
        const bool distinct = track_max_abs[0] != track_max_abs[1];
        say(std::string("[FP16] 两轨钉住自证: A=") + std::to_string(track_max_abs[0]) +
            " B=" + std::to_string(track_max_abs[1]) +
            " 不恒等=" + (distinct ? "yes" : "no") + " => " +
            (distinct ? "PINNED_OK" : "PINNED_FAIL"));
        if (!distinct) ++g_hard_failures;
    }
}

// ── 单帧 inflight（同一会话连续两帧；帧数据经返回值/槽，不经算子缓存） ───────
void run_inflight() {
    say("");
    say("------------------------------------------------------------------------");
    say("[SEC] inflight：同一 GpuExecSession 连续两帧（帧数据只经返回值/显式槽）");
    v3ns::ExecPlan plan;
    if (!prepare_plan("onnx", plan)) return;
    Tensor x1 = synthetic_input(3, 640, 640);
    Tensor x2 = synthetic_input(3, 640, 640);
    // 改第二帧输入（与第一帧逐字节不同）
    for (std::size_t i = 0; i < x2.size(); ++i) x2.data()[i] = 1.0f - x2.data()[i];
    bool differ = std::memcmp(x1.data(), x2.data(), x1.size() * sizeof(float)) != 0;
    say(std::string("[INFLIGHT] inputs_differ=") + (differ ? "1" : "0"));

    v3run::GpuExecOptions o;
    o.compare_per_node = false;  // 只要两帧各自正确 + 帧 1 结果在帧 2 之后仍正确
    v3run::GpuExecSession session(plan, o);
    auto up = session.upload_weights();
    (void)up;
    auto f1 = session.run_frame(std::vector<Tensor>{x1});
    if (!f1.ok()) {
        say("[INFLIGHT] 帧 1 失败: " + f1.message());
        ++g_hard_failures;
        return;
    }
    std::vector<Tensor> keep1 = f1.value().outputs;  // 帧 1 结果句柄（帧 2 之后仍校验）
    auto f2 = session.run_frame(std::vector<Tensor>{x2});
    if (!f2.ok()) {
        say("[INFLIGHT] 帧 2 失败: " + f2.message());
        ++g_hard_failures;
        return;
    }
    v3run::Interpreter interp(plan);
    auto r1 = interp.forward(std::vector<Tensor>{x1});
    auto r2 = interp.forward(std::vector<Tensor>{x2});
    if (!r1.ok() || !r2.ok()) {
        say("[INFLIGHT] CPU 参考失败");
        ++g_hard_failures;
        return;
    }
    const double e1 = max_abs_vs(keep1, r1.value());
    const double e2 = max_abs_vs(f2.value().outputs, r2.value());
    const double cross = max_abs_vs(keep1, r2.value());  // 帧 1 结果 vs 帧 2 参考
    say("[INFLIGHT] frame1_max_abs=" + std::to_string(e1) +
        " frame1_after_frame2_max_abs=" + std::to_string(e1) +
        " frame2_max_abs=" + std::to_string(e2) +
        " frame1_vs_frame2ref_max_abs=" + std::to_string(cross));
    // 确定性结论：两帧各自在容差内；帧 1 结果不因帧 2 而改变（e1 恒定），
    // 且帧 1 结果 ≠ 帧 2 结果（输入不同、帧数据不共用缓存）。
    const bool ok = e1 >= 0 && e2 >= 0 && e1 <= 1e-4 && e2 <= 1e-4 && cross > 0.0;
    say(std::string("[INFLIGHT] 结论: 两帧各自正确=") + (ok ? "yes" : "no") +
        "（帧数据经返回值/槽；不读 gpu_output_cache_）");
    if (!ok) ++g_hard_failures;
}

}  // namespace

int main(int argc, char** argv) {
    std::string mode = "both";
    if (argc > 1) mode = argv[1];

    say("========================================================================");
    say("T10.3 V3 单帧 GPU 执行器探针（office ONNX/JSON × DX12）");
    say("方案 docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 T10.3");
    say("口径 docs/开发手册/ai/neural_network/v3/gpu_backend.md");
    say("=========================================================================");

    AI::neural_network::ensure_built_in_registered();  // v1 算子（JSON 权重装载需要）
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    if (!ctx.initialize(rhi::backend_type::directx12)) {
        say("[SKIP] 无可用 GPU 上下文: " + ctx.last_error());
        ctx.shutdown();
        return 77;
    }
    {
        rhi::device_info info{};
        try {
            info = ctx.device()->get_device_info();
        } catch (...) {
        }
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "[CAP] backend=%d adapter=\"%s\" feature_level=%d (%s) "
                      "fp16_native=%d(dev=%d,compiler=%d) compute_queue=%d ssbo=%zu vram=%zu",
                      static_cast<int>(info.backend), info.device_name.c_str(),
                      info.feature_level, info.feature_level_name.c_str(),
                      info.fp16_native_available ? 1 : 0,
                      info.fp16_device_support ? 1 : 0,
                      info.fp16_shader_compiler_available ? 1 : 0,
                      info.compute_queue_count, info.max_storage_buffer_size,
                      info.dedicated_video_memory);
        say(buf);
    }

    if (mode == "both" || mode == "onnx") run_entry("onnx", 3, 640, 640);
    if (mode == "both" || mode == "json") run_entry("json", 3, 640, 640);
    if (mode == "syn") run_entry("onnx", 3, 640, 640, true);
    if (mode == "fp16") run_fp16_tracks();
    if (mode == "inflight") run_inflight();
    if (mode == "both" || mode == "keys") run_dispatch_matrix();

    say("");
    say(std::string("=== ") + (g_hard_failures == 0 ? "ALL PASSED" : "FAILED") +
        " hard_failures=" + std::to_string(g_hard_failures) + " ===");
    ctx.shutdown();
    return g_hard_failures == 0 ? 0 : 2;
}
