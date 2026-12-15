// test_frontend_json.cpp - T3 JSON 前端：NetworkConfig → IR（结构/端口序/outputs/
//                            CBS 三连存在性 + 注册表融合规则折叠 + 多输出形态）
//
// 口径：
// - 真实资产 examples/yolov8_demo/res/models/yolov8n-office-old/
//   yolov8n-office-old_config.json（手写 JSON，operator_fusion=false，37 算子）。
//   宽路径读取由前端 lower_json_file 内部完成（fs::path）。
// - 结构等价：IR canonical 名（n00…）通过 naming 映射回源算子名，与 cfg 的连接
//   表逐节点比对端口序（input_index 升序 / -1 按出现序），outputs 必须是
//   detect_head 的唯一输出（镜像 v1 forward_dag）。
// - CBS 三连在 JSON 图里是 3 个独立算子 × 7 组（conv_1..conv_7 → bn_1..7 →
//   silu_1..7）；注册表加 fold_cbs_conv_bn_silu 后编译期折成 conv_bn_silu：
//   37 − 7×2 = 23 个计划节点（v1 fused 路径实测同为 23，
//   tests/ai/neural_network/test_yolov8_e2e.cpp:155-157）。
// - 多输出形态：合成 NetworkConfig（两条独立卷积源 → 两个图输出），
//   输出通道按官方 yolov8-pose 的 4+nc+3K 口径声明（nc=1,K=17 ⇒ 56 / 51）。
//   这是「合成 IR」取证（方案 §6 T3 明示允许；仓内无 pose 资产）。
//
// 资产缺失（res/ 被 .gitignore 忽略）：用例内不执行断言，main 返回 77。

#include "debug/test.hpp"
#include "../asset_skip.h"

#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace AI::neural_network;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3ns = AI::neural_network::v3;
namespace v1rt = AI::neural_network::runtime;

namespace {

const char* kOfficeDir = "examples/yolov8_demo/res/models/yolov8n-office-old";

std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}
std::string office_cfg_path() {
    return source_path(std::string(kOfficeDir) + "/yolov8n-office-old_config.json");
}
std::vector<std::string> asset_paths() { return {office_cfg_path()}; }

mylib::result<NetworkConfig> parse_office_config() {
    // 宽路径读取（避开窄 ifstream 的中文路径问题），再走 v1 parse_json
    std::ifstream f(test_assets::fs_path_utf8(office_cfg_path()), std::ios::binary);
    if (!f) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::io_error, "无法打开配置文件(宽路径): " + office_cfg_path());
    }
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    return ConfigParser::parse_json(text);
}

std::map<std::string, std::size_t> op_histogram(const v3ns::Ir& ir) {
    std::map<std::string, std::size_t> h;
    for (const auto& n : ir.nodes) ++h[n.op_key];
    return h;
}

std::size_t count_op(const v3ns::Ir& ir, const std::string& op_key) {
    std::size_t c = 0;
    for (const auto& n : ir.nodes) {
        if (n.op_key == op_key) ++c;
    }
    return c;
}

// 唯一消费者（按 value.consumers；须恰 1 个）
const v3ns::Node* unique_consumer(const v3ns::Ir& ir, const std::string& value_name) {
    const v3ns::Value* v = ir.find_value(value_name);
    if (!v || v->consumers.size() != 1) return nullptr;
    return ir.find_node(v->consumers.front());
}

std::string single_output_value(const v3ns::Node& n) {
    return n.outputs.size() == 1 ? n.outputs.begin()->second : std::string();
}

// 期望依赖序（复刻 v1 比较器：input_index 升序、-1 稳定排后）
std::vector<std::string> expected_deps(const NetworkConfig& cfg, const std::string& to) {
    std::vector<std::pair<int, std::string>> deps;
    for (const auto& c : cfg.connections) {
        if (c.to == to) deps.emplace_back(c.input_index, c.from);
    }
    std::stable_sort(deps.begin(), deps.end(),
                     [](const auto& a, const auto& b) {
                         if (a.first == -1 && b.first == -1) return false;
                         if (a.first == -1) return false;
                         if (b.first == -1) return true;
                         return a.first < b.first;
                     });
    std::vector<std::string> out;
    for (const auto& d : deps) out.push_back(d.second);
    return out;
}

}  // namespace

class json_frontend_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

// ── 1) 手写 JSON → 37 节点 IR；端口序 / outputs / 算子集合与 v1 语义一致 ─────
DEBUG_TEST_F(json_frontend_fixture, office_json_to_ir_structure) {
    if (!test_assets::missing_assets(asset_paths(), false).empty()) return;

    auto cfg_r = parse_office_config();
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;
    const NetworkConfig cfg = cfg_r.value();

    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_json_file(test_assets::fs_path_utf8(office_cfg_path()), &diag);
    DEBUG_ASSERT_TRUE(fr.ok());
    if (!fr.ok()) {
        std::cout << "[json] 失败: " << fr.message() << std::endl;
        return;
    }
    const v3f::FrontendResult& res = fr.value();
    const v3ns::Ir& ir = res.ir;
    std::cout << "[json] nodes=" << ir.nodes.size() << " values=" << ir.values.size()
              << " outputs=" << ir.outputs.size() << " ir_hash="
              << v3ns::ir_hash(ir) << std::endl;

    // 37 节点（operator_fusion=false 的扁平拓扑）
    DEBUG_EXPECT_EQ(ir.nodes.size(), static_cast<size_t>(37));
    DEBUG_EXPECT_EQ(res.naming.node.size(), static_cast<size_t>(37));
    DEBUG_EXPECT_EQ(res.naming.source_node.size(), static_cast<size_t>(37));
    DEBUG_EXPECT_TRUE(res.naming.source_ir_name == cfg.name);

    // 算子直方图（与手写 JSON 37 算子一一对应）
    const auto hist = op_histogram(ir);
    DEBUG_EXPECT_EQ(hist.at("conv2d"), static_cast<size_t>(7));
    DEBUG_EXPECT_EQ(hist.at("batch_norm"), static_cast<size_t>(7));
    DEBUG_EXPECT_EQ(hist.at("silu"), static_cast<size_t>(7));
    DEBUG_EXPECT_EQ(hist.at("c2f"), static_cast<size_t>(8));
    DEBUG_EXPECT_EQ(hist.at("sppf"), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(hist.at("upsample"), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(hist.at("concat"), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(hist.at("detect_head"), static_cast<size_t>(1));

    // 图输入：单源 ⇒ 恰 1 个 input value（canonical 名 "input"）
    std::size_t input_values = 0;
    for (const auto& v : ir.values) {
        if (v.kind == v3ns::ValueKind::input) {
            ++input_values;
            DEBUG_EXPECT_TRUE(v.name == "input");
        }
    }
    DEBUG_EXPECT_EQ(input_values, static_cast<size_t>(1));

    // outputs：唯一 detect_head 的输出（镜像 forward_dag）
    DEBUG_EXPECT_EQ(ir.outputs.size(), static_cast<size_t>(1));
    DEBUG_ASSERT_TRUE(!ir.outputs.empty());
    if (!ir.outputs.empty()) {
        const v3ns::Value* ov = ir.find_value(ir.outputs.front());
        DEBUG_ASSERT_TRUE(ov != nullptr);
        DEBUG_ASSERT_TRUE(ov && !ov->producer.empty());
        const v3ns::Node* prod = ov ? ir.find_node(ov->producer) : nullptr;
        DEBUG_ASSERT_TRUE(prod != nullptr);
        if (prod) {
            DEBUG_EXPECT_TRUE(prod->op_key == "detect_head");
            DEBUG_EXPECT_EQ(count_op(ir, "detect_head"), static_cast<size_t>(1));
        }
    }

    // 端口序：逐源算子比对依赖顺序（canonical → 源名 → cfg 期望序）
    std::size_t port_mismatch = 0;
    for (const auto& oc : cfg.operators) {
        auto cn = res.naming.source_node.find(oc.name);
        DEBUG_ASSERT_TRUE(cn != res.naming.source_node.end());
        if (cn == res.naming.source_node.end()) continue;
        const v3ns::Node* n = ir.find_node(cn->second);
        DEBUG_ASSERT_TRUE(n != nullptr);
        if (!n) continue;
        // IR 输入端口序（input_00..）逐项映射回源名（跳过图输入 value）
        std::vector<std::string> actual;
        for (const auto& [port, v] : n->inputs) {
            (void)port;
            const v3ns::Value* val = ir.find_value(v);
            if (!val || val->producer.empty()) continue;  // 图输入
            auto src = res.naming.node.find(val->producer);
            if (src == res.naming.node.end()) { ++port_mismatch; continue; }
            actual.push_back(src->second);
        }
        const std::vector<std::string> expected = expected_deps(cfg, oc.name);
        if (actual != expected) {
            ++port_mismatch;
            std::cout << "[json] 端口序不符: " << oc.name << " actual=[";
            for (const auto& a : actual) std::cout << a << ",";
            std::cout << "] expected=[";
            for (const auto& e : expected) std::cout << e << ",";
            std::cout << "]" << std::endl;
        }
    }
    DEBUG_EXPECT_EQ(port_mismatch, static_cast<size_t>(0));

    // v1 图构建同图：DAG 算子数 = 37（operator_fusion=false）
    auto dag_r = v1rt::DAGBuilder::build(cfg);
    DEBUG_ASSERT_TRUE(dag_r.ok());
    if (dag_r.ok()) {
        DEBUG_EXPECT_EQ(dag_r.value()->operators.size(), static_cast<size_t>(37));
        DEBUG_EXPECT_EQ(dag_r.value()->operator_names.size(), static_cast<size_t>(37));
    }

    // CBS 三连在 JSON 图里存在：7 组 conv→bn→silu 的「唯一消费者」链
    std::size_t cbs_groups = 0;
    for (const auto& n : ir.nodes) {
        if (n.op_key != "conv2d") continue;
        const v3ns::Node* bn = unique_consumer(ir, single_output_value(n));
        if (!bn || bn->op_key != "batch_norm") continue;
        const v3ns::Node* silu = unique_consumer(ir, single_output_value(*bn));
        if (!silu || silu->op_key != "silu") continue;
        ++cbs_groups;
    }
    DEBUG_EXPECT_EQ(cbs_groups, static_cast<size_t>(7));
    std::cout << "[json] cbs_groups=" << cbs_groups << std::endl;

    // 编译（无融合规则）→ 37 节点计划
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, opts);
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (plan_r.ok()) {
        DEBUG_EXPECT_EQ(plan_r.value().nodes.size(), static_cast<size_t>(37));
        std::cout << "[json] plan_hash(nofuse)=" << plan_r.value().plan_hash()
                  << std::endl;
    }
}

// ── 2) 注册表 CBS 融合规则 ⇒ 7 组折成 conv_bn_silu，37 → 23 ─────────────────
DEBUG_TEST_F(json_frontend_fixture, cbs_fold_via_registry) {
    if (!test_assets::missing_assets(asset_paths(), false).empty()) return;

    auto fr = v3f::lower_json_file(test_assets::fs_path_utf8(office_cfg_path()));
    DEBUG_ASSERT_TRUE(fr.ok());
    if (!fr.ok()) return;
    const v3ns::Ir& ir = fr.value().ir;

    v3c::CompileOptions opts;
    opts.thread_budget = 4;

    v3r::Registry plain;
    v3c::ensure_builtin_registered(plain);
    auto p0 = v3c::compile(ir, plain, opts);
    DEBUG_ASSERT_TRUE(p0.ok());
    if (!p0.ok()) return;

    v3r::Registry fused;
    v3c::ensure_builtin_registered(fused);
    v3r::ensure_builtin_fusion_rules(fused);
    // T9 起 CompileOptions::enable_fusion 缺省为 true；此处仍显式写出，
    // 使本用例的「融合臂」语义与缺省值解耦（T9 前缺省 false）
    v3c::CompileOptions fused_opts = opts;
    fused_opts.enable_fusion = true;
    auto p1 = v3c::compile(ir, fused, fused_opts);
    DEBUG_ASSERT_TRUE(p1.ok());
    if (!p1.ok()) {
        std::cout << "[json] 融合编译失败: " << p1.message() << std::endl;
        return;
    }
    std::size_t fused_count = 0;
    std::size_t leftover_cbs = 0;
    for (const auto& n : p1.value().nodes) {
        if (n.op_key == "conv_bn_silu") ++fused_count;
        if (n.op_key == "conv2d" || n.op_key == "batch_norm" || n.op_key == "silu") {
            ++leftover_cbs;
        }
    }
    std::cout << "[json] nodes nofuse=" << p0.value().nodes.size()
              << " fused=" << p1.value().nodes.size()
              << " conv_bn_silu=" << fused_count
              << " leftover_cbs=" << leftover_cbs << std::endl;
    DEBUG_EXPECT_EQ(p0.value().nodes.size(), static_cast<size_t>(37));
    DEBUG_EXPECT_EQ(p1.value().nodes.size(), static_cast<size_t>(23));  // 37 − 7×2
    DEBUG_EXPECT_EQ(fused_count, static_cast<size_t>(7));
    DEBUG_EXPECT_EQ(leftover_cbs, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(p0.value().plan_hash() != p1.value().plan_hash());

    // v1 fused 路径只读取证实（不改 v1）：同配置 operator_fusion=true ⇒ 23
    auto cfg_r = parse_office_config();
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (cfg_r.ok()) {
        NetworkConfig cfg = cfg_r.value();
        cfg.operator_fusion = true;
        auto dag = v1rt::DAGBuilder::build(cfg);
        DEBUG_ASSERT_TRUE(dag.ok());
        if (dag.ok()) {
            std::cout << "[json] v1_fused_operators=" << dag.value()->operators.size()
                      << std::endl;
            DEBUG_EXPECT_EQ(dag.value()->operators.size(), static_cast<size_t>(23));
        }
    }
}

// ── 3) 多输出形态（合成 IR；官方 yolov8-pose 的 4+nc+3K 通道口径） ──────────
DEBUG_TEST_F(json_frontend_fixture, multi_output_pose_channel_form) {
    if (!test_assets::missing_assets(asset_paths(), false).empty()) return;

    const std::int64_t nc = 1;
    const std::int64_t K = 17;
    const std::int64_t det_ch = 4 + nc + 3 * K;   // 56
    const std::int64_t kpt_ch = 3 * K;            // 51

    NetworkConfig cfg;
    cfg.name = "pose_multi_output_synth";
    cfg.operator_fusion = false;
    OperatorConfig det;
    det.name = "det_conv";
    det.type = "conv2d";
    det.params["in_channels"] = 3;
    det.params["out_channels"] = static_cast<int>(det_ch);
    det.params["kernel_size"] = 1;
    det.params["stride"] = 1;
    det.params["padding"] = 0;
    OperatorConfig kpt;
    kpt.name = "kpt_conv";
    kpt.type = "conv2d";
    kpt.params["in_channels"] = 3;
    kpt.params["out_channels"] = static_cast<int>(kpt_ch);
    kpt.params["kernel_size"] = 1;
    kpt.params["stride"] = 1;
    kpt.params["padding"] = 0;
    cfg.operators = {det, kpt};
    cfg.connections.clear();  // 两个源节点 ⇒ 两个图输入 + 两个图输出

    auto fr = v3f::lower_json_config(cfg);
    DEBUG_ASSERT_TRUE(fr.ok());
    if (!fr.ok()) return;
    v3ns::Ir ir = fr.value().ir;
    DEBUG_EXPECT_EQ(ir.nodes.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(ir.outputs.size(), static_cast<size_t>(2));
    std::size_t inputs = 0;
    for (const auto& v : ir.values) {
        if (v.kind == v3ns::ValueKind::input) ++inputs;
    }
    DEBUG_EXPECT_EQ(inputs, static_cast<size_t>(2));

    // 输出形状按 pose 口径声明（T3 前端不做形状推导 ⇒ 由模型元数据/测试声明）
    auto set_shape = [&](const std::string& vname, std::vector<std::int64_t> shape) {
        for (auto& v : ir.values) {
            if (v.name == vname) { v.shape = std::move(shape); return; }
        }
    };
    DEBUG_ASSERT_TRUE(ir.outputs.size() == 2);
    if (ir.outputs.size() == 2) {
        set_shape(ir.outputs[0], {1, det_ch, 8400});
        set_shape(ir.outputs[1], {1, K, 3, 8400});
    }

    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan = v3c::compile(ir, reg, opts);
    DEBUG_ASSERT_TRUE(plan.ok());
    if (!plan.ok()) {
        std::cout << "[json] 多输出编译失败: " << plan.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(plan.value().outputs.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(plan.value().input_values.size(), static_cast<size_t>(2));

    const v3ns::Value* o0 = plan.value().values.empty()
                                ? nullptr
                                : ir.find_value(plan.value().outputs[0]);
    const v3ns::Value* o1 = plan.value().values.empty()
                                ? nullptr
                                : ir.find_value(plan.value().outputs[1]);
    DEBUG_ASSERT_TRUE(o0 != nullptr && o1 != nullptr);
    if (o0 && o1) {
        DEBUG_EXPECT_EQ(o0->shape.size(), static_cast<size_t>(3));
        DEBUG_EXPECT_EQ(o1->shape.size(), static_cast<size_t>(4));
        if (o0->shape.size() == 3 && o1->shape.size() == 4) {
            std::cout << "[json] multi_output det_ch=" << o0->shape[1]
                      << " kpt_shape=" << o1->shape[1] << "x" << o1->shape[2]
                      << " x" << o1->shape[3] << std::endl;
            DEBUG_EXPECT_EQ(o0->shape[1], det_ch);
            DEBUG_EXPECT_EQ(o1->shape[1], K);
            DEBUG_EXPECT_EQ(o1->shape[2], static_cast<std::int64_t>(3));
        }
        DEBUG_EXPECT_EQ(det_ch, 4 + nc + 3 * K);
        DEBUG_EXPECT_EQ(kpt_ch, 3 * K);
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    if (rc != 0) return rc;
    return test_assets::missing_assets_exit_code(
        test_assets::missing_assets(asset_paths(), /*verbose=*/false));
}
