// test_op_parity_operators.cpp - T9 算子对拍框架：注册算子全覆盖 + 位级门 + 统一报告
//
// 方案 §6 T9 质量门 1/2/4（2026-11-15 用户裁定 C2 口径）：
//   ① 覆盖门（清单 100% 以**运行时注册表**为准）：`Registry::operator_keys()` 与
//      「本文件可构造并实际对拍的算子集合」做集合相等断言，多一个或少一个都失败。
//      当前 14 个（conv2d / batch_norm / silu / max_pool2d / upsample / concat / c2f /
//      sppf / detect_head / pose_head / conv_bn_silu / dense / activation / dfl_anchor）。
//   ② 位级门：参考 = v3 解释器（顺序、逐算子整节点 forward）；优化 = v3 并行执行器
//      （块内核开/关 × inline_policy auto/never/always × 在途 1/2）。除 C2 显式例外
//      （conv(+bn)(+silu) 折叠，见 test_op_parity_fusion.cpp）外全部 memcmp==0，
//      并打印 diff 元素数 / max_abs / max ULP 供取证。
//   ③ conv2d 块内核专项：不同线程预算（块数 1/2/3/4/8/13/16/32）下逐字节一致，验证
//      T4 遗留项「conv 块内核 16 列位级对齐」（归约顺序固定、块界 16 列）。
//   ④ 统一报告：测试结束打印「算子 / 位级 / max_abs / max_ulp / diff / 用例数 / 结论」
//      表；任一 FAIL 行 ⇒ 进程非 0。
//   ⑤ dfl_anchor 是编译期常量节点（P1 折叠后不进计划）：对拍 = 折叠结果与源 payload
//      逐位相等 + 折叠后计划在执行器/解释器下位级一致。
//
// 另含 §7 放行的 inline_intraop 通道诊断档（office 37 节点网）：内联节点走
// `core::intraop_subtask_scope(hardware_concurrency)` 的路径 vs 解释器。该档**不参与
// 位级 PASS/FAIL**：若实测非位级，如实登记「通道仍缺何条件」并保持 inline_intraop=false
// 缺省（不改缺省、不改 v1 算子数值内核）。

#include "debug/test.hpp"
#include "../asset_skip.h"
#include "test_op_parity_common.h"

#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/core/intraop_scheduler.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/compile/weight_layout.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/interpreter.h"

#include "message/print.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace nn_rt = AI::neural_network::runtime;

namespace {

std::vector<op_parity::Row> g_rows;

// ── 参数/IR 构造小工具 ──────────────────────────────────────────────────────
ParamValue I(std::int64_t v) { return v; }
ParamValue D(double v) { return v; }
ParamValue B(bool v) { return v; }
ParamValue S(const char* v) { return std::string(v); }
ParamValue IL(std::initializer_list<std::int64_t> v) {
    return std::vector<std::int64_t>(v);
}
ParamValue FL(std::initializer_list<double> v) { return std::vector<double>(v); }

Value make_value(const std::string& name, const std::string& producer,
                 ValueKind kind) {
    Value v;
    v.name = name;
    v.kind = kind;
    v.dtype = DType::f32;
    v.layout = Layout::nchw;
    v.producer = producer;
    return v;
}

void add_node(Ir& ir, const std::string& name, const std::string& op,
              std::map<std::string, std::string> inputs, const std::string& out,
              Params params) {
    Node n;
    n.name = name;
    n.op_key = op;
    n.version = 1;
    n.inputs = std::move(inputs);
    n.outputs = {{"output_00", out}};
    n.params = std::move(params);
    ir.nodes.push_back(std::move(n));
    ir.values.push_back(make_value(out, name, ValueKind::activation));
}

// 确定性输入（LCG，同 t9 口径）：给定形状，取值 ±1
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

// 复合算子递归树内的 BN（与 frontend/weight_bind.cpp / compile/weight_layout.cpp 同契约）
void collect_bns(OperatorBase* op, std::vector<operators::BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
        out.push_back(bn);
        return;
    }
    if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) collect_bns(sub.get(), out);
    }
}

// 权重确定性填充：同一 seed ⇒ 同一组字节；BN running 统计一并给出（非缺省 0/1，
// 以便覆盖推理式归一化路径）。两条执行路径消费**同一份**算子实例权重，故对拍
// 与权重具体值无关，但确定性保证 stdout 可复现。
void fill_weights(OperatorBase* op, std::uint32_t seed) {
    if (!op) return;
    auto& params = op->parameters();
    for (std::size_t pi = 0; pi < params.size(); ++pi) {
        Parameter* p = params[pi];
        if (!p) continue;
        Tensor& t = p->value();
        float* d = t.data();
        for (std::size_t i = 0; i < t.size(); ++i) {
            const std::int64_t k =
                static_cast<std::int64_t>(i) + 13 * static_cast<std::int64_t>(pi) +
                7 * static_cast<std::int64_t>(seed);
            d[i] = (static_cast<float>(k % 197) - 98.0f) / 400.0f;  // ±0.245
        }
        p->touch();
    }
    std::vector<operators::BatchNormOperator*> bns;
    collect_bns(op, bns);
    for (std::size_t bi = 0; bi < bns.size(); ++bi) {
        const std::size_t C = bns[bi]->running_mean().size();
        core::aligned_vector<float> mean(C), var(C);
        for (std::size_t c = 0; c < C; ++c) {
            mean[c] = 0.05f * static_cast<float>((c + 1) % 5) - 0.10f;
            var[c] = 0.45f + 0.10f * static_cast<float>((c + bi) % 7);
        }
        (void)bns[bi]->set_running(mean, var);
    }
}

void fill_plan_weights(ExecPlan& plan, std::uint32_t seed) {
    for (std::size_t i = 0; i < plan.operators.size(); ++i) {
        fill_weights(plan.operators[i].get(), seed + static_cast<std::uint32_t>(i));
    }
}

// ── 单算子 IR 构造（覆盖清单的「可构造」集合） ──────────────────────────────
struct OpCase {
    Ir ir;
    std::vector<Tensor> inputs;
};

bool build_case(const std::string& key, OpCase& c) {
    if (key == "conv2d") {
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "conv2d", {{"input_00", "x"}}, "y",
                 {{"in_channels", I(4)}, {"out_channels", I(6)},
                  {"kernel_size", I(3)}, {"stride", I(1)}, {"padding", I(1)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 4, 9, 9}, 1)};
    } else if (key == "batch_norm") {
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "batch_norm", {{"input_00", "x"}}, "y",
                 {{"num_features", I(6)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 6, 5, 5}, 2)};
    } else if (key == "silu") {
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "silu", {{"input_00", "x"}}, "y", {});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 6, 5, 5}, 3)};
    } else if (key == "max_pool2d") {
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "max_pool2d", {{"input_00", "x"}}, "y",
                 {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 4, 8, 8}, 4)};
    } else if (key == "upsample") {
        // v1 UpsampleOperator 无 setup ⇒ 缺省构造 = nearest ×2；IR 参数与之一致
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "upsample", {{"input_00", "x"}}, "y",
                 {{"mode", S("nearest")}, {"scale_factor", I(2)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 4, 4, 4}, 5)};
    } else if (key == "concat") {
        // v1 ConcatOperator 无 setup ⇒ 缺省 dim=1
        c.ir.values.push_back(make_value("in_a", "", ValueKind::input));
        c.ir.values.push_back(make_value("in_b", "", ValueKind::input));
        add_node(c.ir, "n", "concat",
                 {{"input_00", "in_a"}, {"input_01", "in_b"}}, "y", {{"dim", I(1)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 4, 4, 4}, 6), make_input({1, 3, 4, 4}, 7)};
    } else if (key == "c2f") {
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "c2f", {{"input_00", "x"}}, "y",
                 {{"in_channels", I(8)}, {"out_channels", I(8)}, {"n", I(1)},
                  {"shortcut", B(true)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 8, 8, 8}, 8)};
    } else if (key == "sppf") {
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "sppf", {{"input_00", "x"}}, "y",
                 {{"in_channels", I(8)}, {"out_channels", I(8)},
                  {"kernel_size", I(5)}, {"mid_channels", I(4)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 8, 8, 8}, 9)};
    } else if (key == "detect_head") {
        c.ir.values.push_back(make_value("in0", "", ValueKind::input));
        c.ir.values.push_back(make_value("in1", "", ValueKind::input));
        c.ir.values.push_back(make_value("in2", "", ValueKind::input));
        add_node(c.ir, "n", "detect_head",
                 {{"input_00", "in0"}, {"input_01", "in1"}, {"input_02", "in2"}}, "y",
                 {{"in_channels_list", IL({8, 16, 32})},
                  {"num_classes", I(4)},
                  {"reg_max", I(16)},
                  {"branch_depth", I(1)},
                  {"strides", IL({8, 16, 32})}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 8, 8, 8}, 10), make_input({1, 16, 4, 4}, 11),
                    make_input({1, 32, 2, 2}, 12)};
    } else if (key == "pose_head") {
        // pose_head 复合算子（与 detect_head 同构：三尺度输入 + 1 输出）。契约见
        // lower.cpp 的 pose_head OperatorDesc 与 pose_head_shape_fn 的参数语义校验，
        // 7 项参数全部必填，且必须同时满足：
        //   kpt_shape = [K, 3]；kpt_channels = 3K；strides / in_channels_list 各 3 项；
        //   decode_folded = true（图内已完成 dist2bbox 与 kpts_decode）；
        //   cbs_channels 长度 = branch_depth 乘 3（scale-major），每尺度末项 = kpt_channels。
        // 这里取 K=4（kpt_channels=12）、branch_depth=2（每尺度 1 层 CBS + 1 个 1x1 尾），
        // 让该档真正走复合子算子链，不退化成单层直通；三尺度输入通道 8/16/32 与
        // in_channels_list 一一对应（算子按通道数唯一匹配尺度，不假定入参顺序）。
        c.ir.values.push_back(make_value("in0", "", ValueKind::input));
        c.ir.values.push_back(make_value("in1", "", ValueKind::input));
        c.ir.values.push_back(make_value("in2", "", ValueKind::input));
        add_node(c.ir, "n", "pose_head",
                 {{"input_00", "in0"}, {"input_01", "in1"}, {"input_02", "in2"}}, "y",
                 {{"kpt_channels", I(12)},
                  {"kpt_shape", IL({4, 3})},
                  {"strides", IL({8, 16, 32})},
                  {"in_channels_list", IL({8, 16, 32})},
                  {"decode_folded", B(true)},
                  {"branch_depth", I(2)},
                  {"cbs_channels", IL({16, 12, 16, 12, 32, 12})}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 8, 8, 8}, 17), make_input({1, 16, 4, 4}, 18),
                    make_input({1, 32, 2, 2}, 19)};
    } else if (key == "conv_bn_silu") {
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "conv_bn_silu", {{"input_00", "x"}}, "y",
                 {{"in_channels", I(4)}, {"out_channels", I(6)},
                  {"kernel_size", I(3)}, {"stride", I(1)}, {"padding", I(1)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 4, 9, 9}, 13)};
    } else if (key == "dense") {
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "dense", {{"input_00", "x"}}, "y",
                 {{"in_features", I(4)}, {"out_features", I(8)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 4}, 14)};
    } else if (key == "activation") {
        // 哲学修复轮 M1：activation 种类由 `type`（relu/sigmoid/tanh/leaky_relu，
        // 缺省 relu）唯一决定；`negative_slope` 仅 leaky_relu 生效、其余 type 携带
        // 会被 V3C1025 确定性拒绝。覆盖门这里是「relu 无 slope」组；四种 type 的
        // 数值差异与「leaky_relu 带 slope」组见 activation_type_semantics。
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n", "activation", {{"input_00", "x"}}, "y",
                 {{"type", S("relu")}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 6, 5, 5}, 15)};
    } else if (key == "dfl_anchor") {
        // 常量节点：x → silu → v_s；dfl_anchor → v_a；concat(v_s, v_a)。
        // 编译期 P1 把 anchor payload 折进唯一消费者 params 并删除常量节点，
        // 计划里只剩 silu + concat（后者单输入，数值=直通）。
        c.ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(c.ir, "n_silu", "silu", {{"input_00", "x"}}, "v_s", {});
        {
            Node a;
            a.name = "n_anchor";
            a.op_key = "dfl_anchor";
            a.version = 1;
            a.outputs = {{"output_00", "v_a"}};
            a.params = {{"values", FL({0.125, 0.25, 0.375, 0.5})}};
            c.ir.nodes.push_back(std::move(a));
            c.ir.values.push_back(make_value("v_a", "n_anchor", ValueKind::constant));
        }
        add_node(c.ir, "n_cat", "concat",
                 {{"input_00", "v_s"}, {"input_01", "v_a"}}, "y", {{"dim", I(1)}});
        c.ir.outputs = {"y"};
        c.inputs = {make_input({1, 4, 4, 4}, 16)};
    } else {
        return false;
    }
    c.ir.rebuild_connectivity();
    return true;
}

// 覆盖清单（与运行时注册表做双向集合断言；缺/多都失败）
const char* kBuilderKeys[] = {"activation", "batch_norm", "c2f",  "concat",
                              "conv2d",     "conv_bn_silu", "dense", "detect_head",
                              "dfl_anchor", "max_pool2d", "pose_head", "silu", "sppf",
                              "upsample"};

// ── 执行器配置矩阵（块内核开/关 × inline_policy × 在途） ────────────────────
struct ExecCfg {
    const char* name;
    int inflight;
    bool kernels;
    v3run::InlinePolicy inline_policy;
};

const ExecCfg kExecCfgs[] = {
    {"i1_auto", 1, true, v3run::InlinePolicy::auto_single_frame},
    {"i2_auto", 2, true, v3run::InlinePolicy::auto_single_frame},
    {"i1_never", 1, true, v3run::InlinePolicy::never},
    {"i1_always", 1, true, v3run::InlinePolicy::always},
    {"i1_no_kernels", 1, false, v3run::InlinePolicy::auto_single_frame},
};

struct SessionOutcome {
    bool ok = false;
    std::vector<Tensor> outputs;
    v3run::SessionStats stats;
};

SessionOutcome run_session(const ExecPlan& plan, const std::vector<Tensor>& inputs,
                           const ExecCfg& cfg) {
    SessionOutcome out;
    v3run::SessionOptions so;
    so.max_inflight = cfg.inflight;
    so.policy = v3run::DeliveryPolicy::ordered;
    so.use_block_kernels = cfg.kernels;
    so.inline_policy = cfg.inline_policy;
    v3run::Session session(plan, so);
    if (!session.valid()) {
        std::cout << "[session] 无效: " << session.error() << std::endl;
        return out;
    }
    auto r = session.run_frame(inputs);
    if (!r.ok()) {
        std::cout << "[session] run_frame 失败: " << r.message() << std::endl;
        return out;
    }
    out.outputs = std::move(r).value();
    out.stats = session.stats();
    out.ok = true;
    return out;
}

// ── 单算子对拍（解释器参照 + 执行器各档） ───────────────────────────────────
void run_operator_case(const v3r::Registry& reg, const std::string& key,
                       const OpCase& c) {
    op_parity::Row row;
    row.op = key;
    row.case_name = "single_op";
    row.cases = 1;

    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(c.ir, reg, opts);
    if (!plan_r.ok()) {
        std::cout << "[" << key << "] compile 失败: " << plan_r.message()
                  << std::endl;
        row.verdict = "FAIL";
        g_rows.push_back(std::move(row));
        return;
    }
    ExecPlan& plan = plan_r.value();
    fill_plan_weights(plan, /*seed=*/static_cast<std::uint32_t>(key.size()));

    v3run::Interpreter interp(plan);
    auto ref_r = interp.forward(c.inputs);
    if (!ref_r.ok()) {
        std::cout << "[" << key << "] 解释器 forward 失败: " << ref_r.message()
                  << std::endl;
        row.verdict = "FAIL";
        g_rows.push_back(std::move(row));
        return;
    }
    const std::vector<Tensor>& ref = ref_r.value();

    bool ok = true;
    bool all_bit = true;
    std::size_t worst_diff = 0;
    double worst_abs = 0.0;
    std::uint32_t worst_ulp = 0;
    std::size_t elems = 0;
    for (const ExecCfg& cfg : kExecCfgs) {
        SessionOutcome o = run_session(plan, c.inputs, cfg);
        if (!o.ok) {
            ok = false;
            continue;
        }
        const op_parity::CompareResult cr = op_parity::compare_outputs(o.outputs, ref);
        ++row.cases;
        if (cr.elems > elems) elems = cr.elems;
        if (cr.diff_elems > worst_diff) worst_diff = cr.diff_elems;
        if (cr.max_abs > worst_abs) worst_abs = cr.max_abs;
        if (cr.max_ulp > worst_ulp) worst_ulp = cr.max_ulp;
        if (!cr.bit_equal || cr.shape_mismatch) {
            all_bit = false;
            ok = false;
            std::cout << "[" << key << "] " << cfg.name
                      << " 非位级: diff=" << cr.diff_elems
                      << " max_abs=" << cr.max_abs << " max_ulp=" << cr.max_ulp
                      << " shape_mismatch=" << (cr.shape_mismatch ? 1 : 0)
                      << std::endl;
        }
        // C18：生产调用方不在池任务内等待子任务；块派发计数闭合
        if (o.stats.inline_waits != 0 ||
            o.stats.blocks_dispatched != o.stats.blocks_completed) {
            ok = false;
            std::cout << "[" << key << "] " << cfg.name
                      << " 统计异常: inline_waits=" << o.stats.inline_waits
                      << " dispatched=" << o.stats.blocks_dispatched
                      << " completed=" << o.stats.blocks_completed << std::endl;
        }
        std::cout << "[" << key << "] " << cfg.name << " nodes=" << plan.nodes.size()
                  << " plan_hash=" << plan.plan_hash()
                  << " bitmap=" << plan.bitmap_version << " bit_equal="
                  << (cr.bit_equal ? "YES" : "NO") << " diff=" << cr.diff_elems
                  << " elems=" << cr.elems << " max_abs=" << cr.max_abs
                  << " max_ulp=" << cr.max_ulp
                  << " blocks=" << o.stats.blocks_dispatched << "/"
                  << o.stats.blocks_completed
                  << " inline_waits=" << o.stats.inline_waits << std::endl;
    }
    row.bit_level = all_bit;
    row.max_abs = worst_abs;
    row.max_ulp = worst_ulp;
    row.diff_elems = worst_diff;
    row.elems = elems;
    row.verdict = ok ? "PASS" : "FAIL";
    g_rows.push_back(std::move(row));
}

}  // namespace

class op_parity_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        op_parity::ensure_pool();
    }
};

// ── 门 1：覆盖清单以运行时注册表为准；逐算子执行对拍并登记报告 ──────────────
DEBUG_TEST_F(op_parity_fixture, registry_operator_coverage) {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    const std::vector<std::string> keys = reg.operator_keys();
    std::cout << "[coverage] registry_operator_keys=" << keys.size() << " [";
    for (std::size_t i = 0; i < keys.size(); ++i) {
        std::cout << (i ? ", " : "") << keys[i];
    }
    std::cout << "]" << std::endl;

    // 双向集合断言：注册表 ⊆ 可构造集合 且 可构造集合 ⊆ 注册表
    std::vector<std::string> missing;
    std::vector<std::string> extra;
    for (const std::string& k : keys) {
        OpCase probe;
        if (!build_case(k, probe)) missing.push_back(k);
    }
    const std::vector<std::string> builders(
        std::begin(kBuilderKeys), std::end(kBuilderKeys));
    for (const std::string& k : builders) {
        if (std::find(keys.begin(), keys.end(), k) == keys.end()) extra.push_back(k);
    }
    std::cout << "[coverage] missing_builders=" << missing.size()
              << " extra_builders=" << extra.size() << std::endl;
    for (const auto& k : missing) std::cout << "[coverage] MISSING " << k << std::endl;
    for (const auto& k : extra) std::cout << "[coverage] EXTRA " << k << std::endl;
    DEBUG_EXPECT_EQ(missing.size(), static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(extra.size(), static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(builders.size(), keys.size());

    // 逐算子（顺序 = 注册表键升序，stdout 可复现）执行对拍
    for (const std::string& k : keys) {
        OpCase c;
        if (!build_case(k, c)) continue;
        run_operator_case(reg, k, c);
    }
}

// ── 门 2：conv2d 块内核块数/线程预算扫描（16 列对齐，T4 遗留项验收） ─────────
DEBUG_TEST_F(op_parity_fixture, conv2d_block_count_budget_sweep) {
    // cost = in*out*k*k = 64*64*6*6 = 147456；kGrain=4096 ⇒ ceil=36 ⇒
    // blocks = min(36, budget) ⇒ 预算 1/2/3/4/8/13/16/32 全部命中目标块数。
    // 输入 26×26、k=6、s=1、p=0 ⇒ 输出 21×21 = 441 列 = 27 个 16 列 tile + 9 列尾，
    // 单元数 36 ≥ 32 ⇒ 最大块数下每块都有实际列区间被覆盖。
    OpCase c;
    c.ir.values.push_back(make_value("x", "", ValueKind::input));
    add_node(c.ir, "conv", "conv2d", {{"input_00", "x"}}, "y",
             {{"in_channels", I(64)}, {"out_channels", I(64)},
              {"kernel_size", I(6)}, {"stride", I(1)}, {"padding", I(0)}});
    c.ir.outputs = {"y"};
    c.ir.rebuild_connectivity();
    c.inputs = {make_input({1, 64, 26, 26}, 21)};

    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);

    const int budgets[] = {1, 2, 3, 4, 8, 13, 16, 32};
    op_parity::Row row;
    row.op = "conv2d";
    row.case_name = "block_count_budget_sweep";
    bool ok = true;
    bool all_bit = true;
    std::size_t worst_diff = 0;
    double worst_abs = 0.0;
    std::uint32_t worst_ulp = 0;
    std::size_t elems = 0;
    std::string last_bitmap;
    bool bitmap_distinct = true;

    for (int budget : budgets) {
        v3c::CompileOptions opts;
        opts.thread_budget = budget;
        auto plan_r = v3c::compile(c.ir, reg, opts);
        if (!plan_r.ok()) {
            std::cout << "[conv-sweep] budget=" << budget
                      << " compile 失败: " << plan_r.message() << std::endl;
            ok = false;
            continue;
        }
        ExecPlan& plan = plan_r.value();
        fill_plan_weights(plan, static_cast<std::uint32_t>(100 + budget));
        const int blocks = plan.schedule.empty() ? -1 : plan.schedule[0].blocks;
        if (blocks != budget) {
            std::cout << "[conv-sweep] budget=" << budget << " 期望块数=" << budget
                      << " 实际=" << blocks << " cost="
                      << (plan.schedule.empty() ? -1 : plan.schedule[0].cost)
                      << std::endl;
            ok = false;
        }
        if (!last_bitmap.empty() && last_bitmap == plan.bitmap_version) {
            bitmap_distinct = false;
        }
        last_bitmap = plan.bitmap_version;

        v3run::Interpreter interp(plan);
        auto ref_r = interp.forward(c.inputs);
        if (!ref_r.ok()) {
            std::cout << "[conv-sweep] budget=" << budget
                      << " 解释器失败: " << ref_r.message() << std::endl;
            ok = false;
            continue;
        }
        ExecCfg cfg{"sweep", 1, true, v3run::InlinePolicy::auto_single_frame};
        SessionOutcome o = run_session(plan, c.inputs, cfg);
        if (!o.ok) {
            ok = false;
            continue;
        }
        const op_parity::CompareResult cr =
            op_parity::compare_outputs(o.outputs, ref_r.value());
        ++row.cases;
        if (cr.elems > elems) elems = cr.elems;
        if (cr.diff_elems > worst_diff) worst_diff = cr.diff_elems;
        if (cr.max_abs > worst_abs) worst_abs = cr.max_abs;
        if (cr.max_ulp > worst_ulp) worst_ulp = cr.max_ulp;
        if (!cr.bit_equal) {
            all_bit = false;
            ok = false;
        }
        if (o.stats.inline_waits != 0 ||
            o.stats.blocks_dispatched != o.stats.blocks_completed) {
            ok = false;
        }
        std::cout << "[conv-sweep] budget=" << budget << " blocks=" << blocks
                  << " plan_hash=" << plan.plan_hash()
                  << " bitmap=" << plan.bitmap_version
                  << " bit_equal=" << (cr.bit_equal ? "YES" : "NO")
                  << " diff=" << cr.diff_elems << " elems=" << cr.elems
                  << " max_abs=" << cr.max_abs << " max_ulp=" << cr.max_ulp
                  << " dispatched=" << o.stats.blocks_dispatched
                  << " completed=" << o.stats.blocks_completed << std::endl;
    }
    // 对照档：块内核关（整节点前向）仍与解释器位级一致
    {
        v3c::CompileOptions opts;
        opts.thread_budget = 8;
        auto plan_r = v3c::compile(c.ir, reg, opts);
        if (plan_r.ok()) {
            ExecPlan& plan = plan_r.value();
            fill_plan_weights(plan, 777);
            v3run::Interpreter interp(plan);
            auto ref_r = interp.forward(c.inputs);
            ExecCfg cfg{"no_kernels", 1, false,
                        v3run::InlinePolicy::auto_single_frame};
            SessionOutcome o = run_session(plan, c.inputs, cfg);
            bool bit = false;
            if (ref_r.ok() && o.ok) {
                const op_parity::CompareResult cr =
                    op_parity::compare_outputs(o.outputs, ref_r.value());
                bit = cr.bit_equal;
                ++row.cases;
                if (cr.diff_elems > worst_diff) worst_diff = cr.diff_elems;
                if (cr.max_abs > worst_abs) worst_abs = cr.max_abs;
                if (cr.max_ulp > worst_ulp) worst_ulp = cr.max_ulp;
                if (cr.elems > elems) elems = cr.elems;
                std::cout << "[conv-sweep] no_kernels bit_equal="
                          << (cr.bit_equal ? "YES" : "NO") << " diff="
                          << cr.diff_elems << " elems=" << cr.elems << std::endl;
            } else {
                ok = false;
            }
            if (!bit) {
                all_bit = false;
                ok = false;
            }
        } else {
            ok = false;
        }
    }
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_TRUE(all_bit);
    DEBUG_EXPECT_TRUE(bitmap_distinct);
    row.bit_level = all_bit;
    row.max_abs = worst_abs;
    row.max_ulp = worst_ulp;
    row.diff_elems = worst_diff;
    row.elems = elems;
    row.verdict = ok ? "PASS" : "FAIL";
    g_rows.push_back(std::move(row));
}

// ── 哲学修复轮 M1：activation.type 数值语义（同一输入不同 type 输出不同）────
// 契约（lower.cpp schema）：type ∈ relu/sigmoid/tanh/leaky_relu，缺省 relu；
// negative_slope 仅 leaky_relu 生效（v3 局部轻量算子承载该斜率，v1 leaky 斜率写死
// 0.01 且 C1 不可改）；非 leaky 携带 negative_slope 或未知 type ⇒ V3C1025 拒绝。
namespace {
OpCase make_activation_case(const char* type, bool with_slope, double slope) {
    OpCase c;
    c.ir.values.push_back(make_value("x", "", ValueKind::input));
    Params p;
    if (type != nullptr) p["type"] = std::string(type);
    if (with_slope) p["negative_slope"] = D(slope);
    add_node(c.ir, "n", "activation", {{"input_00", "x"}}, "y", p);
    c.ir.outputs = {"y"};
    c.inputs = {make_input({1, 6, 5, 5}, 15)};
    c.ir.rebuild_connectivity();
    return c;
}
}  // namespace

DEBUG_TEST_F(op_parity_fixture, activation_type_semantics) {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3c::CompileOptions opts;
    opts.thread_budget = 1;

    struct ActCase {
        const char* type;
        bool with_slope;
        double slope;
    };
    const ActCase cases[] = {
        {"relu", false, 0.0},
        {"sigmoid", false, 0.0},
        {"tanh", false, 0.0},
        {"leaky_relu", true, 0.1},
    };
    const Tensor x = make_input({1, 6, 5, 5}, 15);
    std::vector<std::vector<float>> outs;

    for (const ActCase& cs : cases) {
        OpCase c = make_activation_case(cs.type, cs.with_slope, cs.slope);
        auto plan_r = v3c::compile(c.ir, reg, opts);
        DEBUG_ASSERT_TRUE(plan_r.ok());
        if (!plan_r.ok()) return;
        v3run::Interpreter interp(plan_r.value());
        auto r = interp.forward(c.inputs);
        DEBUG_ASSERT_TRUE(r.ok());
        if (!r.ok() || r.value().empty()) return;
        const Tensor& y = r.value().front();
        DEBUG_EXPECT_EQ(y.size(), x.size());
        const std::string t = cs.type;
        bool sem = (y.size() == x.size());
        for (std::size_t i = 0; i < y.size() && i < x.size(); ++i) {
            const double xi = x.data()[i];
            const double yi = y.data()[i];
            double want = 0.0;
            if (t == "relu") {
                want = xi > 0.0 ? xi : 0.0;
            } else if (t == "sigmoid") {
                want = 1.0 / (1.0 + std::exp(-xi));
            } else if (t == "tanh") {
                want = std::tanh(xi);
            } else {  // leaky_relu：IR 的 negative_slope=0.1 真进数值
                want = xi > 0.0 ? xi : 0.1 * xi;
            }
            if (std::fabs(yi - want) > 1e-6) sem = false;
        }
        DEBUG_EXPECT_TRUE(sem);
        std::cout << "[activation] type=" << cs.type
                  << " slope=" << (cs.with_slope ? cs.slope : 0.0)
                  << " sem=" << (sem ? "PASS" : "FAIL") << std::endl;
        outs.emplace_back(y.data(), y.data() + y.size());
    }

    // 同一输入：四组输出两两（逐字节）不同
    bool distinct = (outs.size() == 4);
    for (std::size_t a = 0; a < outs.size(); ++a) {
        for (std::size_t b = a + 1; b < outs.size(); ++b) {
            if (outs[a].size() != outs[b].size() ||
                std::memcmp(outs[a].data(), outs[b].data(),
                            outs[a].size() * sizeof(float)) == 0) {
                distinct = false;
            }
        }
    }
    DEBUG_EXPECT_TRUE(distinct);

    // 缺省 type（IR 不带 type 参数）= relu（旧 IR 兼容）
    {
        OpCase c = make_activation_case(nullptr, false, 0.0);
        auto plan_r = v3c::compile(c.ir, reg, opts);
        DEBUG_ASSERT_TRUE(plan_r.ok());
        if (plan_r.ok()) {
            v3run::Interpreter interp(plan_r.value());
            auto r = interp.forward(c.inputs);
            DEBUG_ASSERT_TRUE(r.ok());
            if (r.ok() && !r.value().empty() && !outs.empty()) {
                const Tensor& y = r.value().front();
                const bool same = y.size() == outs[0].size() &&
                                  std::memcmp(y.data(), outs[0].data(),
                                              y.size() * sizeof(float)) == 0;
                DEBUG_EXPECT_TRUE(same);
                std::cout << "[activation] default_type=relu same_as_relu="
                          << (same ? "YES" : "NO") << std::endl;
            }
        }
    }

    // 空洞参数闸：非 leaky 带 negative_slope ⇒ V3C1025；未知 type ⇒ V3C1025
    {
        OpCase c = make_activation_case("relu", true, 0.1);
        auto plan_r = v3c::compile(c.ir, reg, opts);
        DEBUG_EXPECT_FALSE(plan_r.ok());
        if (!plan_r.ok()) {
            std::cout << "[activation] relu+slope rejected: " << plan_r.message()
                      << std::endl;
            DEBUG_EXPECT_TRUE(plan_r.message().find("V3C1025") != std::string::npos);
        }
    }
    {
        OpCase c = make_activation_case("softmax", false, 0.0);
        auto plan_r = v3c::compile(c.ir, reg, opts);
        DEBUG_EXPECT_FALSE(plan_r.ok());
        if (!plan_r.ok()) {
            std::cout << "[activation] unknown_type rejected: " << plan_r.message()
                      << std::endl;
            DEBUG_EXPECT_TRUE(plan_r.message().find("V3C1025") != std::string::npos);
        }
    }
}

// ── 门 1 补：dfl_anchor 常量折叠的位级口径 ─────────────────────────────────
DEBUG_TEST_F(op_parity_fixture, dfl_anchor_fold_is_bit_exact) {
    OpCase c;
    DEBUG_ASSERT_TRUE(build_case("dfl_anchor", c));
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(c.ir, reg, opts);
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (!plan_r.ok()) return;
    const ExecPlan& plan = plan_r.value();
    // 折叠后：常量节点消失，payload 原样进唯一消费者 params（逐位 == 源值）
    std::size_t anchors = 0;
    const std::vector<double>* folded = nullptr;
    for (const auto& n : plan.nodes) {
        if (n.op_key == "dfl_anchor") ++anchors;
        auto it = n.params.find("dfl_anchor");
        if (it != n.params.end()) folded = std::get_if<std::vector<double>>(&it->second);
    }
    const std::vector<double> expect = {0.125, 0.25, 0.375, 0.5};
    DEBUG_EXPECT_EQ(anchors, static_cast<std::size_t>(0));
    DEBUG_ASSERT_TRUE(folded != nullptr);
    if (folded) {
        DEBUG_EXPECT_EQ(folded->size(), expect.size());
        bool bit = folded->size() == expect.size();
        if (bit) {
            for (std::size_t i = 0; i < expect.size(); ++i) {
                if (std::memcmp(&(*folded)[i], &expect[i], sizeof(double)) != 0) {
                    bit = false;
                }
            }
        }
        DEBUG_EXPECT_TRUE(bit);
        std::cout << "[dfl_anchor] nodes=" << plan.nodes.size()
                  << " folded_values=" << folded->size()
                  << " bit_equal_to_payload=" << (bit ? "YES" : "NO") << std::endl;
    }
}

// ── 门 6 补：输入高度参数化 + 决策器账（office@640 位级门用；纯增量） ────────
//
// 为什么需要：@160 的决策器被 grain 主导（bench 同图 160 实测 `parallel_calls=0`，
// 本档实测 3~11 次/进程、随实测成本窗抖动），两臂位级相等**不足以**证明「并行路径
// 被验过」——没有一行代码走 `intraop_subtask_scope` 时 bit_equal 只是「两臂都没并行」。
// bench 在 @640 测得 `parallel_calls 680~735/帧组`，只有 640 档才真正验到算子内并行 ⇒
// 高度必须能换到 640，并且必须能从**决策器自己的账**证明「这一臂真的并行了」。
//
// 输出契约（C1 兼容）：`T9_INLINE_INTRAOP_HW` 未设 ⇒ 高度 160、不打印 stats，
// stdout 与本档引入时逐字一致（默认门的 SHA256 不受影响）。设了才多打一行
// `[inline-intraop][stats] …`。stats 为**每臂 delta**（构造 Session 前 → 跑完一帧后
// 快照 `core::get_intraop_sched_stats()` 相减），不受进程内其它用例的累计值干扰。
int inline_intraop_hw() {
    const char* s = std::getenv("T9_INLINE_INTRAOP_HW");
    if (s == nullptr || s[0] == '\0') return 160;  // 缺省：与引入时逐字一致
    const std::string t(s);
    bool digits = !t.empty() && t.size() <= 5;
    for (char c : t) {
        if (c < '0' || c > '9') digits = false;
    }
    const int v = digits ? std::atoi(t.c_str()) : 0;
    if (v <= 0) {
        std::cout << "[inline_intraop] T9_INLINE_INTRAOP_HW=\"" << t
                  << "\" 非法（需正整数）⇒ 回退 160" << std::endl;
        return 160;
    }
    return v;
}

struct InlineIntraopStatsDelta {
    std::uint64_t decisions = 0;
    std::uint64_t parallel_calls = 0;
    std::uint64_t rejected_calls = 0;
    std::uint64_t rejected_degraded = 0;
    std::uint64_t by_kind[static_cast<std::size_t>(core::intraop_op_kind::kinds)] = {};
    std::uint64_t reject[static_cast<std::size_t>(core::intraop_reject::kinds)] = {};
    // [原因][种类] 矩阵：与 `reject` 同源同点累加（scheduler 的 note_locked 保证
    // Σ_r reject_by_kind[r][k] == 该种类的被拒次数，退化那笔另记 rejected_degraded）。
    std::uint64_t reject_by_kind[static_cast<std::size_t>(core::intraop_reject::kinds)]
                                [static_cast<std::size_t>(core::intraop_op_kind::kinds)] = {};
};

InlineIntraopStatsDelta inline_intraop_stats_delta(
    const core::intraop_sched_stats& a, const core::intraop_sched_stats& b) {
    InlineIntraopStatsDelta d;
    d.decisions = b.decisions - a.decisions;
    d.parallel_calls = b.parallel_calls - a.parallel_calls;
    d.rejected_calls = b.rejected_calls - a.rejected_calls;
    d.rejected_degraded = b.rejected_degraded - a.rejected_degraded;
    for (std::size_t k = 0; k < static_cast<std::size_t>(core::intraop_op_kind::kinds); ++k) {
        d.by_kind[k] = b.decisions_by_kind[k] - a.decisions_by_kind[k];
    }
    for (std::size_t r = 0; r < static_cast<std::size_t>(core::intraop_reject::kinds); ++r) {
        d.reject[r] = b.reject_reason[r] - a.reject_reason[r];
        for (std::size_t k = 0; k < static_cast<std::size_t>(core::intraop_op_kind::kinds); ++k) {
            d.reject_by_kind[r][k] = b.reject_reason_by_kind[r][k] -
                                     a.reject_reason_by_kind[r][k];
        }
    }
    return d;
}

void print_inline_intraop_stats(const char* arm, const InlineIntraopStatsDelta& d) {
    constexpr std::size_t kReasons =
        static_cast<std::size_t>(core::intraop_reject::kinds);
    std::uint64_t top_n = 0;
    const char* top_name = "none";
    for (std::size_t r = 0; r < kReasons; ++r) {
        if (d.reject[r] > top_n) {
            top_n = d.reject[r];
            top_name = core::intraop_reject_name(static_cast<core::intraop_reject>(r));
        }
    }
    std::cout << "[inline-intraop][stats] arm=" << arm
              << " decisions=" << d.decisions
              << " parallel_calls=" << d.parallel_calls
              << " rejected_calls=" << d.rejected_calls
              << " rejected_degraded=" << d.rejected_degraded
              << " decisions_by_kind=conv2d:" << d.by_kind[0]
              << "/pooling:" << d.by_kind[1] << "/concat:" << d.by_kind[2]
              << " top_reject=" << top_name << ":" << top_n << std::endl;
}

// 按算子种类再拆一刀：回答「这几百次并行里有没有 conv2d」——位级门的强度取决于它
// （concat/pooling 只是搬运/比较，conv2d 才有浮点归约顺序问题）。
// `par_from_rej = decisions_by_kind[k] − Σ_r reject_reason_by_kind[r][k]`；
// 该式在本进程 `rejected_degraded == 0` 时与真实并行次数**精确相等**（退化那笔不进
// 矩阵，行 1 的 rejected_degraded 字段就是它的自证）。
void print_inline_intraop_stats_by_kind(const char* arm, const InlineIntraopStatsDelta& d) {
    static const char* const kKindNames[] = {"conv2d", "pooling", "concat"};
    constexpr std::size_t kReasons =
        static_cast<std::size_t>(core::intraop_reject::kinds);
    constexpr std::size_t kKinds =
        static_cast<std::size_t>(core::intraop_op_kind::kinds);
    std::cout << "[inline-intraop][stats-kind] arm=" << arm;
    for (std::size_t k = 0; k < kKinds; ++k) {
        std::uint64_t rej = 0;
        std::uint64_t top_n = 0;
        const char* top_name = "none";
        for (std::size_t r = 0; r < kReasons; ++r) {
            rej += d.reject_by_kind[r][k];
            if (d.reject_by_kind[r][k] > top_n) {
                top_n = d.reject_by_kind[r][k];
                top_name = core::intraop_reject_name(static_cast<core::intraop_reject>(r));
            }
        }
        const std::uint64_t par = d.by_kind[k] >= rej ? d.by_kind[k] - rej : 0;
        std::cout << " | " << kKindNames[k] << ": dec=" << d.by_kind[k]
                  << " par_from_rej=" << par << " rej=" << rej
                  << " top=" << top_name << ":" << top_n;
    }
    std::cout << std::endl;
}

// ── 门 6：inline_intraop 通道诊断档（office 37 节点；不参与位级 PASS/FAIL） ──
//
// 为什么用环境变量开关：该档按定义**非确定**（算子内 intraop 的块切分随运行变化，
// 输出与解释器有 1~3 ULP 差异，见 executor.md §3.1 实测）。若默认运行并打印实测
// 差异数字，两次独立运行的 stdout 就不可能逐字节一致（T9 取证要求 stdout SHA256
// 可复现）。因此默认只打印一行稳定说明；置 T9_MEASURE_INLINE_INTRAOP=1 才真正测量
// （测量结果落独立日志，数字写进 parity.md，不参与默认门的 SHA256 对比）。
DEBUG_TEST_F(op_parity_fixture, inline_intraop_channel_measurement) {
    const char* measure = std::getenv("T9_MEASURE_INLINE_INTRAOP");
    if (measure == nullptr || measure[0] == '\0') {
        std::cout << "[inline_intraop] 诊断档默认关闭（设 T9_MEASURE_INLINE_INTRAOP=1 "
                     "执行；该档非确定，不参与 stdout SHA256 门）"
                  << std::endl;
        return;
    }
    const std::string kDir =
        std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/models/yolov8n-office-old";
    const std::string cfg_path = kDir + "/yolov8n-office-old_config.json";
    const std::string onnx_path = kDir + "/yolov8n-office-old.onnx";
    if (!test_assets::missing_assets({cfg_path, onnx_path}, false).empty()) {
        std::cout << "[inline_intraop] 资产缺失 ⇒ 诊断档跳过（不改变其余用例结论）"
                  << std::endl;
        return;
    }

    std::ifstream f(test_assets::fs_path_utf8(cfg_path), std::ios::binary);
    if (!f) {
        std::cout << "[inline_intraop] 无法打开配置: " << cfg_path << std::endl;
        return;
    }
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    auto cfg_r = ConfigParser::parse_json(text);
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;

    auto dag_r = nn_rt::DAGBuilder::build(cfg_r.value());
    DEBUG_ASSERT_TRUE(dag_r.ok());
    if (!dag_r.ok()) return;
    auto ref = std::move(dag_r).value();
    auto load_r = CheckpointIO::load_into(
        std::filesystem::path(test_assets::fs_path_utf8(onnx_path)).string(),
        ref->operators);
    DEBUG_ASSERT_TRUE(load_r.ok());
    if (!load_r.ok()) return;

    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    auto ir_r = v3c::lower_network_config(cfg_r.value());
    DEBUG_ASSERT_TRUE(ir_r.ok());
    if (!ir_r.ok()) return;
    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(ir_r.value(), reg, opts);
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (!plan_r.ok()) return;
    auto bind_r = v3c::bind_weights(plan_r.value(), ref->operator_names, ref->operators);
    DEBUG_ASSERT_TRUE(bind_r.ok());
    if (!bind_r.ok()) return;
    ExecPlan& plan = plan_r.value();

    const char* hw_env = std::getenv("T9_INLINE_INTRAOP_HW");
    const bool stats_on = hw_env != nullptr && hw_env[0] != '\0';
    const int hw = inline_intraop_hw();
    const Tensor input = make_input(
        {1, 3, static_cast<std::size_t>(hw), static_cast<std::size_t>(hw)},
        static_cast<std::uint32_t>(hw));
    v3run::Interpreter interp(plan);
    auto ref_r = interp.forward({input});
    DEBUG_ASSERT_TRUE(ref_r.ok());
    if (!ref_r.ok()) return;

    struct Arm {
        const char* name;
        bool intraop;
    };
    const Arm arms[] = {{"inline_intraop=false", false}, {"inline_intraop=true", true}};
    op_parity::Row row;
    row.op = "inline_intraop";
    row.case_name = "office37@" + std::to_string(hw);
    bool all_bit = true;  // 两档都位级才算「本轮位级」
    for (const Arm& arm : arms) {
        v3run::SessionOptions so;
        so.max_inflight = 1;
        so.policy = v3run::DeliveryPolicy::ordered;
        so.use_block_kernels = true;
        so.inline_policy = v3run::InlinePolicy::auto_single_frame;
        so.inline_intraop = arm.intraop;
        // 决策器账（每臂 delta）：只观测，不参与任何断言/执行路径。
        const core::intraop_sched_stats stats_before = core::get_intraop_sched_stats();
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        auto run = session.run_frame({input});
        DEBUG_ASSERT_TRUE(run.ok());
        if (!run.ok()) return;
        const op_parity::CompareResult cr =
            op_parity::compare_outputs(run.value(), ref_r.value());
        const v3run::SessionStats st = session.stats();
        const core::intraop_sched_stats stats_after = core::get_intraop_sched_stats();
        ++row.cases;
        if (cr.diff_elems > row.diff_elems) row.diff_elems = cr.diff_elems;
        if (cr.max_abs > row.max_abs) row.max_abs = cr.max_abs;
        if (cr.max_ulp > row.max_ulp) row.max_ulp = cr.max_ulp;
        if (cr.elems > row.elems) row.elems = cr.elems;
        all_bit = all_bit && cr.bit_equal;
        std::cout << "[inline_intraop] " << arm.name << " bit_equal="
                  << (cr.bit_equal ? "YES" : "NO") << " diff=" << cr.diff_elems
                  << " elems=" << cr.elems << " max_abs=" << cr.max_abs
                  << " max_ulp=" << cr.max_ulp
                  << " nodes_inlined=" << st.nodes_inlined
                  << " inline_waits=" << st.inline_waits << std::endl;
        if (stats_on) {
            const InlineIntraopStatsDelta d =
                inline_intraop_stats_delta(stats_before, stats_after);
            print_inline_intraop_stats(arm.name, d);
            print_inline_intraop_stats_by_kind(arm.name, d);
        }
        DEBUG_EXPECT_EQ(st.inline_waits, static_cast<std::uint64_t>(0));
    }
    // 结论：该档是「显式登记的非位级诊断」——不参与位级 PASS/FAIL（缺省保持 false；
    // 残差与下一步写进 parity.md）。这里只把事实行写进报告。
    row.bit_level = all_bit;
    row.verdict = all_bit ? "记录（本轮位级）"
                          : "记录（非位级，缺省保持 false）";
    g_rows.push_back(std::move(row));
}

int main(int argc, char** argv) {
    // stdout 可复现（T9 取证要求两次运行逐字节一致）：线程池 init 的 INFO 行带
    // `[std::this_thread::get_id()]` 前缀，跨进程必然变化；关掉该前缀（纯日志呈现
    // 设置，不影响任何断言与执行路径）。
    MES::get_thread_id_enable() = false;
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    const int report_fail = op_parity::print_report(
        g_rows, "T9 算子对拍（解释器参考 vs 并行执行器；C2 位级）");
    if (rc != 0) return rc;  // 真实断言失败优先
    return report_fail == 0 ? 0 : 1;
}
