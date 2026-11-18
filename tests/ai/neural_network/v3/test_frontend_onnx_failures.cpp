// test_frontend_onnx_failures.cpp - T3 质量门 4 + T5 修复轮 + T12 收口（M2 补测）：
// ONNX 前端失败路径确定性
//
// 覆盖：
//  1) 不支持算子（NonMaxSuppression 不在 graph_ir::allowed_std_ops）⇒ V3C1021 + 未识别
//     节点清单（节点名 / op_type / 原因），且源节点数 / 消费数进诊断；
//  2) 多图输出 + 顶层裸 Conv 叶子 ⇒ V3C1021 + 节点清单（按实际语义更名：拒绝原因不是
//     「单输出闸门」而是「顶层裸 Conv 不属于任何已登记形态」；v3 前端本身支持多输出）；
//  3) 不支持的图输入形态（P1：图输入与算子输出混合 / 一个节点吃两个图输入 / 图输入未被
//     消费 / 图输入不在节点首输入位）⇒ 确定性 V3C1021 + 节点/输入名清单（不静默丢边、
//     不把一张输入拆成多个 IR 输入）；第 4 类由 T12 补用例；
//  4) 无任何落盘中间 ONNX：
//     a. v3/frontend 源文件不含 to_file / save_recognized_onnx / ofstream（代码断言）；
//     b. 前端调用前后临时目录文件清单不变（只读）；
//     c. 官方模型目录在「成功 lowering」前后文件清单不变（资产存在时；见 parity 测试
//        同款断言）。
//  5) M2 复合算子内部 BN 的 epsilon（T9 修复轮只补了 c2f；T12 补 sppf / detect_head）：
//     - sppf：完整合成图（cv1 → MaxPool×3 → Concat → cv2）；cv1/cv2 任一 ε≠1e-5 ⇒
//       V3C1021（报文含 sppf + 节点名 + 实测 eps）；ε=1e-5 ⇒ 正常 lowering（不误拒）；
//     - detect_head：官方 office 模型**注入**一个带 ε 的 BatchNormalization 到检测头分支
//       CBS（真实 detect_head 结构）；ε≠1e-5 ⇒ V3C1021（报文含 detect_head + eps）；
//       ε=1e-5 ⇒ 正常 lowering、IR 节点数仍 37。资产缺失时该用例打印跳过、不判失败。
//
// 合成 ONNX 由自研 parser/onnx_writer 写出（仅测试侧落盘到临时目录，前端只读）。

#include "debug/test.hpp"
#include "../asset_skip.h"

#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"

#include "parser/onnx/onnx_parser.h"
#include "parser/onnx/onnx_writer.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace AI::neural_network;

namespace v3f = AI::neural_network::v3::frontend;
namespace v3c = AI::neural_network::v3::compile;
namespace v3r = AI::neural_network::v3::registry;
namespace pnn = parser::onnx;

namespace {

std::shared_ptr<pnn::type_proto> tensor_type(std::vector<int64_t> dims) {
    auto tp = std::make_shared<pnn::type_proto>();
    tp->tensor = std::make_shared<pnn::type_tensor>();
    tp->tensor->elem_type = static_cast<int32_t>(pnn::data_type::float_);
    for (std::int64_t d : dims) {
        pnn::shape_dimension sd;
        sd.dim_value = d;
        sd.dim_value_set = d >= 0;
        if (d < 0) sd.dim_param = "dyn";
        tp->tensor->shape.dim.push_back(std::move(sd));
    }
    return tp;
}

pnn::value_info io(const std::string& name, std::vector<int64_t> dims) {
    pnn::value_info v;
    v.name = name;
    v.type = tensor_type(std::move(dims));
    return v;
}

pnn::model blank_model() {
    pnn::model m;
    m.ir_version = 7;
    m.ir_version_set = true;
    pnn::operator_set_id op;
    op.domain = "";
    op.version = 13;
    op.version_set = true;
    m.opset_import.push_back(op);
    m.graph = std::make_shared<pnn::graph>();
    m.graph->name = "synth";
    return m;
}

pnn::model make_model() {
    pnn::model m = blank_model();
    m.graph->input.push_back(io("x", {1, 3, 4, 4}));
    return m;
}

std::shared_ptr<pnn::node> mk_node(const std::string& name, const std::string& op,
                                   std::vector<std::string> in,
                                   std::vector<std::string> out) {
    auto n = std::make_shared<pnn::node>();
    n->name = name;
    n->op_type = op;
    n->input = std::move(in);
    n->output = std::move(out);
    return n;
}

// 属性构造（哲学修复轮 M2 合成用例：epsilon=0.001 与非缺省 eps 的确定性拒绝）
pnn::attribute mk_attr_float(const std::string& name, float v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<int32_t>(pnn::attribute_type::float_);
    a.f = v;
    return a;
}

pnn::attribute mk_attr_ints(const std::string& name, std::vector<int64_t> v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<int32_t>(pnn::attribute_type::ints);
    a.ints = std::move(v);
    return a;
}

pnn::attribute mk_attr_int(const std::string& name, int64_t v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<int32_t>(pnn::attribute_type::int_);
    a.i = v;
    return a;
}

// 哲学修复轮 M2：c2f 形态的最小合成图
// x → Split → Concat → Conv → BatchNormalization(ε) → Sigmoid → Mul。
// 只用于把识别推进到 emit_c2f 的 epsilon 契约闸（不做完整 c2f 结构校验）。
void mk_init(pnn::graph& g, const std::string& name, std::vector<int64_t> dims,
             std::vector<float> values);  // 定义见下方（本用例先于定义使用）

pnn::model make_c2f_eps_model(float eps) {
    pnn::model m = blank_model();
    m.graph->input.push_back(io("x", {1, 3, 8, 8}));
    mk_init(*m.graph, "conv_w", {3, 3, 1, 1}, std::vector<float>(9, 0.1f));
    mk_init(*m.graph, "conv_b", {3}, std::vector<float>(3, 0.0f));
    mk_init(*m.graph, "gamma", {3}, std::vector<float>(3, 1.0f));
    mk_init(*m.graph, "beta", {3}, std::vector<float>(3, 0.0f));
    mk_init(*m.graph, "mean", {3}, std::vector<float>(3, 0.0f));
    mk_init(*m.graph, "var", {3}, std::vector<float>(3, 1.0f));

    auto split = mk_node("split", "Split", {"x"}, {"s0", "s1"});
    split->attribute.push_back(mk_attr_int("axis", 1));
    auto cat = mk_node("cat", "Concat", {"s0", "s1"}, {"cat_out"});
    cat->attribute.push_back(mk_attr_int("axis", 1));
    auto conv = mk_node("conv", "Conv", {"cat_out", "conv_w", "conv_b"}, {"c"});
    conv->attribute.push_back(mk_attr_ints("kernel_shape", {1, 1}));
    conv->attribute.push_back(mk_attr_ints("pads", {0, 0, 0, 0}));
    conv->attribute.push_back(mk_attr_ints("strides", {1, 1}));
    auto bn = mk_node("bn_eps", "BatchNormalization",
                      {"c", "gamma", "beta", "mean", "var"}, {"bo"});
    bn->attribute.push_back(mk_attr_float("epsilon", eps));
    auto sig = mk_node("sig", "Sigmoid", {"bo"}, {"sg"});
    auto mul = mk_node("mul", "Mul", {"bo", "sg"}, {"y"});

    m.graph->node = {split, cat, conv, bn, sig, mul};
    m.graph->output.push_back(io("y", {1, 3, 8, 8}));
    return m;
}

void mk_init(pnn::graph& g, const std::string& name, std::vector<int64_t> dims,
             std::vector<float> values) {
    pnn::tensor t;
    t.name = name;
    t.dims = std::move(dims);
    t.data_type = static_cast<int32_t>(pnn::data_type::float_);
    t.float_data = std::move(values);
    g.initializer.push_back(std::move(t));
}

// ── T12：完整的 sppf 合成图（cv1 → MaxPool×3 → Concat → cv2）────────────────
// 与官方 yolov8 SPPF 同构：cv1 1×1(8→4)，3 个 5×5/s1/p2 MaxPool 串行，
// Concat(4 路) → cv2 1×1(16→8)。两个 CBS 都可带非缺省 BN ε。
pnn::model make_sppf_eps_model(float cv1_eps, float cv2_eps) {
    pnn::model m = blank_model();
    m.graph->input.push_back(io("x", {1, 8, 8, 8}));
    mk_init(*m.graph, "c1w", {4, 8, 1, 1}, std::vector<float>(32, 0.05f));
    mk_init(*m.graph, "c1b", {4}, std::vector<float>(4, 0.0f));
    mk_init(*m.graph, "b1g", {4}, std::vector<float>(4, 1.0f));
    mk_init(*m.graph, "b1b", {4}, std::vector<float>(4, 0.0f));
    mk_init(*m.graph, "b1m", {4}, std::vector<float>(4, 0.0f));
    mk_init(*m.graph, "b1v", {4}, std::vector<float>(4, 1.0f));
    mk_init(*m.graph, "c2w", {8, 16, 1, 1}, std::vector<float>(128, 0.05f));
    mk_init(*m.graph, "c2b", {8}, std::vector<float>(8, 0.0f));
    mk_init(*m.graph, "b2g", {8}, std::vector<float>(8, 1.0f));
    mk_init(*m.graph, "b2b", {8}, std::vector<float>(8, 0.0f));
    mk_init(*m.graph, "b2m", {8}, std::vector<float>(8, 0.0f));
    mk_init(*m.graph, "b2v", {8}, std::vector<float>(8, 1.0f));

    auto conv1 = mk_node("cv1_conv", "Conv", {"x", "c1w", "c1b"}, {"cv1_out"});
    conv1->attribute.push_back(mk_attr_ints("kernel_shape", {1, 1}));
    conv1->attribute.push_back(mk_attr_ints("pads", {0, 0, 0, 0}));
    conv1->attribute.push_back(mk_attr_ints("strides", {1, 1}));
    auto bn1 = mk_node("cv1_bn", "BatchNormalization",
                       {"cv1_out", "b1g", "b1b", "b1m", "b1v"}, {"cv1_z"});
    bn1->attribute.push_back(mk_attr_float("epsilon", cv1_eps));
    auto sig1 = mk_node("cv1_sig", "Sigmoid", {"cv1_z"}, {"cv1_s"});
    auto mul1 = mk_node("cv1_mul", "Mul", {"cv1_z", "cv1_s"}, {"cv1_y"});

    auto mp1 = mk_node("mp1", "MaxPool", {"cv1_y"}, {"mp1_out"});
    auto mp2 = mk_node("mp2", "MaxPool", {"mp1_out"}, {"mp2_out"});
    auto mp3 = mk_node("mp3", "MaxPool", {"mp2_out"}, {"mp3_out"});
    for (auto* mp : {mp1.get(), mp2.get(), mp3.get()}) {
        mp->attribute.push_back(mk_attr_ints("kernel_shape", {5, 5}));
        mp->attribute.push_back(mk_attr_ints("strides", {1, 1}));
        mp->attribute.push_back(mk_attr_ints("pads", {2, 2, 2, 2}));
    }
    auto cat = mk_node("cat", "Concat", {"cv1_y", "mp1_out", "mp2_out", "mp3_out"},
                       {"cat_out"});
    cat->attribute.push_back(mk_attr_int("axis", 1));

    auto conv2 = mk_node("cv2_conv", "Conv", {"cat_out", "c2w", "c2b"}, {"cv2_out"});
    conv2->attribute.push_back(mk_attr_ints("kernel_shape", {1, 1}));
    conv2->attribute.push_back(mk_attr_ints("pads", {0, 0, 0, 0}));
    conv2->attribute.push_back(mk_attr_ints("strides", {1, 1}));
    auto bn2 = mk_node("cv2_bn", "BatchNormalization",
                       {"cv2_out", "b2g", "b2b", "b2m", "b2v"}, {"cv2_z"});
    bn2->attribute.push_back(mk_attr_float("epsilon", cv2_eps));
    auto sig2 = mk_node("cv2_sig", "Sigmoid", {"cv2_z"}, {"cv2_s"});
    auto mul2 = mk_node("cv2_mul", "Mul", {"cv2_z", "cv2_s"}, {"y"});

    m.graph->node = {conv1, bn1, sig1, mul1, mp1, mp2, mp3, cat,
                     conv2, bn2, sig2, mul2};
    m.graph->output.push_back(io("y", {1, 8, 8, 8}));
    return m;
}

// ── T12：在官方 office 模型的 detect_head 分支 CBS 里**注入**一个带 ε 的 BN ──
// 官方资产已被导出器把 BN 融进 Conv（BN 节点数 0），故注入是构造「真实 detect_head
// 结构 + 非缺省 ε」的唯一非猜测路径：只改一处 Conv→SiLU 之间的边，不动其它节点。
// 返回 true 表示注入成功，picked_conv 为被注入的 Conv 节点名。
bool inject_detect_head_bn(pnn::model& m, float eps, std::string& picked_conv) {
    const pnn::graph& g = *m.graph;
    auto producer_of = [&g](const std::string& t) -> const pnn::node* {
        for (const auto& n : g.node) {
            for (const auto& o : n->output) {
                if (o == t) return n.get();
            }
        }
        return nullptr;
    };
    for (const auto& n : g.node) {
        if (n->op_type != "Sigmoid" || n->input.size() != 1) continue;
        // 必须**按值**取：t 若为引用，后面改写 Sigmoid 输入会让 t 跟着变，
        // Mul 的重接循环就匹配不到原张量（曾实测导致边只改一头的坏图）。
        const std::string t = n->input[0];
        const pnn::node* conv = producer_of(t);
        if (!conv || conv->op_type != "Conv") continue;
        if (conv->name.find("/model.22/") == std::string::npos) continue;  // 检测头分支
        // 找配套的 Mul(t, sigmoid(t))（Silu 分解）
        pnn::node* mul = nullptr;
        for (const auto& c : g.node) {
            if (c->op_type != "Mul" || c->input.size() != 2) continue;
            const bool has_t = c->input[0] == t || c->input[1] == t;
            const bool has_sig = c->input[0] == n->output[0] || c->input[1] == n->output[0];
            if (has_t && has_sig) { mul = c.get(); break; }
        }
        if (!mul) continue;
        // Conv 输出通道数（Conv 权重 [O, I, K, K]）
        const pnn::tensor* w = g.get_initializer(conv->input.size() > 1 ? conv->input[1] : "");
        if (!w || w->dims.size() != 4 || w->dims[0] <= 0) continue;
        const int64_t oc = w->dims[0];
        const std::string pre = "t12_bn_inject";
        pnn::graph& mg = *m.graph;
        mk_init(mg, pre + "_g", {oc}, std::vector<float>(static_cast<size_t>(oc), 1.0f));
        mk_init(mg, pre + "_b", {oc}, std::vector<float>(static_cast<size_t>(oc), 0.0f));
        mk_init(mg, pre + "_m", {oc}, std::vector<float>(static_cast<size_t>(oc), 0.0f));
        mk_init(mg, pre + "_v", {oc}, std::vector<float>(static_cast<size_t>(oc), 1.0f));
        auto bn = mk_node(pre, "BatchNormalization",
                          {t, pre + "_g", pre + "_b", pre + "_m", pre + "_v"},
                          {pre + "_out"});
        bn->attribute.push_back(mk_attr_float("epsilon", eps));
        // 重接边：Sigmoid 与 Mul 的 x 侧都改吃 BN 输出
        n->input[0] = pre + "_out";
        for (auto& i : mul->input) {
            if (i == t) i = pre + "_out";
        }
        mg.node.push_back(bn);
        picked_conv = conv->name;
        return true;
    }
    return false;
}

std::string official_onnx_path() {
    return std::string(SOURCE_DIR) +
           "/examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx";
}

// pnn::model 的 graph 是 shared_ptr ⇒ 直接拷贝是浅拷贝；注入 BN 前必须深拷贝，
// 否则后一个分支会带着前一个分支的改动（serialize→parse 是最可靠的深拷贝方式）。
pnn::model deep_copy_model(const pnn::model& src) {
    auto bytes = pnn::to_buffer(src);
    DEBUG_ASSERT_TRUE(bytes.ok());
    if (!bytes.ok()) return src;
    auto parsed = pnn::parse_from_buffer(bytes.value());
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return src;
    return parsed.value();
}

// 图输入形态不支持时（P1）的确定性拒绝结果（成功时也带 IR，供缺省 ε 正例断言）
struct reject_outcome {
    bool ok = false;
    std::string message;
    std::size_t unrecognized = 0;
    std::string unrecognized_names;
    v3::Ir ir;
};

std::filesystem::path temp_onnx_path(const char* tag) {
    const auto stamp = static_cast<unsigned long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    return std::filesystem::temp_directory_path() /
           ("t3_frontend_fail_" + std::string(tag) + "_" + std::to_string(stamp) +
            ".onnx");
}

std::set<std::string> dir_files(const std::filesystem::path& dir) {
    std::set<std::string> out;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (e.is_regular_file(ec)) out.insert(e.path().filename().string());
    }
    return out;
}

reject_outcome lower_synth(const pnn::model& m, const char* tag, v3r::Registry& reg) {
    reject_outcome out;
    const auto path = temp_onnx_path(tag);
    auto written = pnn::to_file(m, path.string());
    DEBUG_ASSERT_TRUE(written.ok());
    if (!written.ok()) return out;
    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_onnx_file(path, &reg, &diag);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    out.ok = fr.ok();
    if (fr.ok()) {
        out.ir = fr.value().ir;
    } else {
        out.message = fr.message();
    }
    out.unrecognized = diag.unrecognized.size();
    for (const auto& u : diag.unrecognized) {
        out.unrecognized_names += (out.unrecognized_names.empty() ? "" : ",") + u.name;
    }
    return out;
}

}  // namespace

class frontend_failure_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

// ── 1) 不支持算子 ⇒ V3C1021 + 节点清单 ──────────────────────────────────────
DEBUG_TEST_F(frontend_failure_fixture, unsupported_op_reports_node_list) {
    pnn::model m = make_model();
    auto n = std::make_shared<pnn::node>();
    n->name = "bad_nms";
    n->op_type = "NonMaxSuppression";  // 不在 graph_ir::allowed_std_ops 集合内
    n->input = {"x"};
    n->output = {"y"};
    m.graph->node.push_back(n);
    m.graph->output.push_back(io("y", {1, 3, 4, 4}));

    const auto path = temp_onnx_path("relu");
    auto written = pnn::to_file(m, path.string());
    DEBUG_ASSERT_TRUE(written.ok());
    if (!written.ok()) return;

    v3r::Registry reg;
    v3r::ensure_builtin_onnx_rules(reg);
    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_onnx_file(path, &reg, &diag);
    DEBUG_EXPECT_FALSE(fr.ok());
    if (!fr.ok()) {
        std::cout << "[fail-op] msg=" << fr.message() << std::endl;
        DEBUG_EXPECT_TRUE(fr.message().find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(fr.message().find("unsupported_op") != std::string::npos);
    }
    std::cout << "[fail-op] source_nodes=" << diag.source_nodes
              << " unrecognized=" << diag.unrecognized.size() << std::endl;
    DEBUG_EXPECT_GT(diag.source_nodes, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(diag.unrecognized.size(), static_cast<size_t>(0));
    bool found = false;
    for (const auto& u : diag.unrecognized) {
        if (u.name == "bad_nms" && u.op_type == "NonMaxSuppression") found = true;
        std::cout << "[fail-op]   node=" << u.name << " op=" << u.op_type
                  << " reason=" << u.reason << std::endl;
    }
    DEBUG_EXPECT_TRUE(found);

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// ── 2) 多图输出 + 顶层裸 Conv ⇒ V3C1021 + 节点清单（确定性拒绝） ─────────────
//
// T5 修复轮口径更正：v3 前端**支持**多输出（见 test_frontend_onnx_matcher 的
// multi-output / detect_head 多输出用例与 test_onnx_roundtrip 的多输出形态）。本 fixture
// 被拒的真实原因不是「识别器的单输出闸门」，而是 **顶层裸 Conv 不属于任何已登记形态**
// （CBS 末端必须是 Mul、顶部 Concat/Resize 走数据流发射），且「图输入直接作为 graph.output」
// 也不是可发射的数据流叶子。原用例名 multi_output_graph_rejected 与其注释陈旧，按实际
// 语义更名。
DEBUG_TEST_F(frontend_failure_fixture, multi_output_bare_conv_leaf_rejected) {
    pnn::model m = make_model();
    auto conv = std::make_shared<pnn::node>();
    conv->name = "solo_conv";
    conv->op_type = "Conv";
    conv->input = {"x", "w"};
    conv->output = {"y"};
    m.graph->node.push_back(conv);
    // 两个图输出：y（裸 Conv 输出）与 x（图输入）
    m.graph->output.push_back(io("y", {1, 3, 4, 4}));
    m.graph->output.push_back(io("x", {1, 3, 4, 4}));

    const auto path = temp_onnx_path("multiout");
    auto written = pnn::to_file(m, path.string());
    DEBUG_ASSERT_TRUE(written.ok());
    if (!written.ok()) return;

    v3r::Registry reg;
    v3r::ensure_builtin_onnx_rules(reg);
    v3f::FrontendDiagnostics diag;
    auto fr = v3f::lower_onnx_file(path, &reg, &diag);
    DEBUG_EXPECT_FALSE(fr.ok());
    if (!fr.ok()) {
        std::cout << "[fail-multi] msg=" << fr.message() << std::endl;
        DEBUG_EXPECT_TRUE(fr.message().find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(fr.message().find("不属于任何已登记形态") != std::string::npos);
    }
    std::cout << "[fail-multi] unrecognized=" << diag.unrecognized.size() << std::endl;
    DEBUG_EXPECT_GT(diag.unrecognized.size(), static_cast<size_t>(0));
    bool found_conv = false;
    for (const auto& u : diag.unrecognized) {
        if (u.name == "solo_conv" && u.op_type == "Conv") found_conv = true;
    }
    DEBUG_EXPECT_TRUE(found_conv);

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// ── 4) 不支持的图输入形态 ⇒ 确定性 V3C1021 + 节点/输入名清单（P1）─────────────
//
// 支持面：图输入只能作为**源节点的首输入**，且该节点不得再吃算子输出；一个节点只能
// 绑定一个图输入；每个图输入都必须被消费。以下四种形态都必须被确定性拒绝（不静默
// 丢边、不把一张输入拆成多个 IR 输入）。
DEBUG_TEST_F(frontend_failure_fixture, unsupported_multi_input_forms_rejected) {
    v3r::Registry reg;
    v3r::ensure_builtin_onnx_rules(reg);

    // (a) 图输入与算子输出混合作为同一节点输入：Add(in_mix, conv_leaf_out)
    {
        pnn::model m = blank_model();
        m.graph->input.push_back(io("in_mix", {1, 3, 4, 4}));
        mk_init(*m.graph, "w", {4, 3, 1, 1}, std::vector<float>(12, 0.1f));
        mk_init(*m.graph, "b", {4}, std::vector<float>(4, 0.0f));
        m.graph->node.push_back(
            mk_node("conv_leaf", "Conv", {"in_mix", "w", "b"}, {"v_leaf"}));
        m.graph->node.push_back(
            mk_node("add_mix", "Add", {"in_mix", "v_leaf"}, {"y"}));
        m.graph->output.push_back(io("y", {1, 4, 4, 4}));

        const auto out = lower_synth(m, "mix", reg);
        std::cout << "[fail-mix] msg=" << out.message << std::endl;
        DEBUG_EXPECT_FALSE(out.ok);
        DEBUG_EXPECT_TRUE(out.message.find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("in_mix") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("add_mix") != std::string::npos);
        DEBUG_EXPECT_GT(out.unrecognized, static_cast<std::size_t>(0));
    }

    // (b) 一个节点吃两个图输入：Add(in_a, in_b)
    {
        pnn::model m = blank_model();
        m.graph->input.push_back(io("in_a", {1, 3, 4, 4}));
        m.graph->input.push_back(io("in_b", {1, 3, 4, 4}));
        m.graph->node.push_back(mk_node("add_two", "Add", {"in_a", "in_b"}, {"y"}));
        m.graph->output.push_back(io("y", {1, 3, 4, 4}));

        const auto out = lower_synth(m, "two_gi", reg);
        std::cout << "[fail-two-gi] msg=" << out.message << std::endl;
        DEBUG_EXPECT_FALSE(out.ok);
        DEBUG_EXPECT_TRUE(out.message.find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("in_a") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("in_b") != std::string::npos);
        DEBUG_EXPECT_GT(out.unrecognized, static_cast<std::size_t>(0));
    }

    // (c) 未消费的图输入（声明了 in_b 却没有任何节点吃它）
    {
        pnn::model m = blank_model();
        m.graph->input.push_back(io("in_a", {1, 3, 4, 4}));
        m.graph->input.push_back(io("in_b", {1, 3, 4, 4}));
        mk_init(*m.graph, "w", {4, 3, 1, 1}, std::vector<float>(12, 0.1f));
        mk_init(*m.graph, "b", {4}, std::vector<float>(4, 0.0f));
        m.graph->node.push_back(mk_node("conv_a", "Conv", {"in_a", "w", "b"}, {"y"}));
        m.graph->output.push_back(io("y", {1, 4, 4, 4}));

        const auto out = lower_synth(m, "unused_gi", reg);
        std::cout << "[fail-unused-gi] msg=" << out.message << std::endl;
        DEBUG_EXPECT_FALSE(out.ok);
        DEBUG_EXPECT_TRUE(out.message.find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("in_b") != std::string::npos);
    }

    // (d) 图输入不在节点的首输入位（lowering 只绑 input_00）——T12 补第 4 类
    {
        pnn::model m = blank_model();
        m.graph->input.push_back(io("in_a", {1, 3, 4, 4}));
        mk_init(*m.graph, "w", {4, 3, 1, 1}, std::vector<float>(12, 0.1f));
        mk_init(*m.graph, "b", {4}, std::vector<float>(4, 0.0f));
        // 首输入是权重 initializer，图输入落在第 2 位
        m.graph->node.push_back(
            mk_node("conv_shift", "Conv", {"w", "in_a", "b"}, {"y"}));
        m.graph->output.push_back(io("y", {1, 4, 4, 4}));

        const auto out = lower_synth(m, "shift_gi", reg);
        std::cout << "[fail-shift-gi] msg=" << out.message << std::endl;
        DEBUG_EXPECT_FALSE(out.ok);
        DEBUG_EXPECT_TRUE(out.message.find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("只支持首输入位") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("in_a") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("conv_shift") != std::string::npos);
        DEBUG_EXPECT_GT(out.unrecognized, static_cast<std::size_t>(0));
    }
}

// ── 2.5) M2（哲学修复轮）：复合算子内部 BN 非缺省 epsilon ⇒ 确定性拒绝 ──────
// 口径：v1 c2f/sppf/detect_head 内部 BN 的 epsilon 固定 1e-5 且不可注入（C1），
// 源模型 ε≠1e-5 若照常发射会静默按 1e-5 计算 ⇒ IR 不是该模型语义的完整真源。
// 这里用合成 c2f 形态图断言：ε=0.001 被 V3C1021 拒绝且报文含节点名与实测 eps；
// ε=1e-5（缺省）不被该闸拦截（继续走后续结构校验），证明闸只针对非缺省值。
DEBUG_TEST_F(frontend_failure_fixture, composite_bn_epsilon_rejected) {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);

    {
        const auto out = lower_synth(make_c2f_eps_model(0.001f), "c2f_bn_eps", reg);
        std::cout << "[fail-c2f-eps] msg=" << out.message << std::endl;
        DEBUG_EXPECT_FALSE(out.ok);
        DEBUG_EXPECT_TRUE(out.message.find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("epsilon=") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("0.001") != std::string::npos);
        // 报文节点名 = 该 CBS 的 Conv 节点（BN 的前驱；eps 值来自其后的 BatchNormalization）
        DEBUG_EXPECT_TRUE(out.message.find("节点 conv") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("c2f") != std::string::npos);
    }
    {
        const auto out = lower_synth(make_c2f_eps_model(1e-5f), "c2f_bn_eps_ok", reg);
        std::cout << "[fail-c2f-eps-default] msg=" << out.message << std::endl;
        DEBUG_EXPECT_FALSE(out.ok);  // 该最小图不是完整 c2f：后续结构校验失败
        DEBUG_EXPECT_TRUE(out.message.find("epsilon=") == std::string::npos);
    }
}

// ── 2.6) T12：sppf 复合算子内部 BN 非缺省 ε ⇒ 确定性拒绝；缺省 ε 不误拒 ──────
// 完整合成 sppf（cv1 → MaxPool×3 → Concat → cv2），与官方 SPPF 同构。
// c2f 已有同类用例（哲学修复轮），T12 补齐 sppf 的独立合成用例（T9 残余②）。
DEBUG_TEST_F(frontend_failure_fixture, sppf_bn_epsilon_rejected) {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);

    // (a) cv1 的 ε 非缺省
    {
        const auto out = lower_synth(make_sppf_eps_model(0.001f, 1e-5f), "sppf_eps1", reg);
        std::cout << "[fail-sppf-eps-cv1] msg=" << out.message << std::endl;
        DEBUG_EXPECT_FALSE(out.ok);
        DEBUG_EXPECT_TRUE(out.message.find("V3C1021") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("复合算子 sppf") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("epsilon=0.001") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("节点 cv1_conv") != std::string::npos);
    }
    // (b) cv2 的 ε 非缺省（闸覆盖两个内部 CBS，漏检 cv2 就是静默错算）
    {
        const auto out = lower_synth(make_sppf_eps_model(1e-5f, 0.002f), "sppf_eps2", reg);
        std::cout << "[fail-sppf-eps-cv2] msg=" << out.message << std::endl;
        DEBUG_EXPECT_FALSE(out.ok);
        DEBUG_EXPECT_TRUE(out.message.find("复合算子 sppf") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("epsilon=0.002") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message.find("节点 cv2_conv") != std::string::npos);
    }
    // (c) 缺省 ε（1e-5）不误拒：完整 sppf 正常 lowering 成单个 sppf 算子
    {
        const auto out = lower_synth(make_sppf_eps_model(1e-5f, 1e-5f), "sppf_eps_ok", reg);
        std::cout << "[fail-sppf-eps-default] ok=" << (out.ok ? 1 : 0)
                  << " msg=" << out.message << std::endl;
        DEBUG_EXPECT_TRUE(out.ok);
        if (out.ok) {
            std::size_t sppf = 0;
            for (const auto& n : out.ir.nodes) {
                if (n.op_key == "sppf") ++sppf;
            }
            DEBUG_EXPECT_EQ(sppf, static_cast<std::size_t>(1));
            DEBUG_EXPECT_EQ(out.ir.nodes.size(), static_cast<std::size_t>(1));
        }
    }
}

// ── 2.7) T12：detect_head 复合算子内部 BN 非缺省 ε ⇒ 确定性拒绝；缺省 ε 不误拒 ─
// 官方资产已被导出器把 BN 融进 Conv（BN 节点数 0），故用**注入**构造真实 detect_head
// 分支 CBS 的非缺省 ε：只改一处 Conv→SiLU 的边，结构仍是真实 262 节点图。
DEBUG_TEST_F(frontend_failure_fixture, detect_head_bn_epsilon_rejected) {
    if (!test_assets::exists(official_onnx_path())) {
        std::cout << "[SKIP] detect_head eps 注入用例：官方资产缺失（" << official_onnx_path()
                  << "）" << std::endl;
        return;
    }
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);

    auto parsed = parser::onnx::parse_from_file(official_onnx_path());
    if (!parsed.ok()) std::cout << "[fail-det-eps] parse-fail: " << parsed.error_string()
                                << std::endl;
    DEBUG_ASSERT_TRUE(parsed.ok());
    if (!parsed.ok()) return;

    // (a) 非缺省 ε（0.001）⇒ V3C1021，报文含 detect_head + 实测 eps + 注入的 Conv 节点名
    {
        pnn::model m = deep_copy_model(parsed.value());
        std::string picked;
        const bool injected = inject_detect_head_bn(m, 0.001f, picked);
        DEBUG_EXPECT_TRUE(injected);
        if (!injected) return;
        std::cout << "[fail-det-eps] injected_conv=" << picked << std::endl;
        v3f::FrontendDiagnostics diag;
        auto r = v3f::lower_onnx_model(m, &reg, &diag);
        std::cout << "[fail-det-eps] msg=" << r.message() << std::endl;
        for (const auto& u : diag.unrecognized) {
            std::cout << "[fail-det-eps]   unrec node=" << u.name << " op=" << u.op_type
                      << " reason=" << u.reason << std::endl;
        }
        DEBUG_EXPECT_FALSE(r.ok());
        if (!r.ok()) {
            DEBUG_EXPECT_TRUE(r.message().find("V3C1021") != std::string::npos);
            DEBUG_EXPECT_TRUE(r.message().find("复合算子 detect_head") != std::string::npos);
            DEBUG_EXPECT_TRUE(r.message().find("epsilon=0.001") != std::string::npos);
            DEBUG_EXPECT_TRUE(r.message().find(picked) != std::string::npos);
        }
    }
    // (b) 缺省 ε（1e-5）不误拒：注入后仍成功 lowering，且 IR 节点数仍 37
    {
        pnn::model m = deep_copy_model(parsed.value());
        std::string picked;
        const bool injected = inject_detect_head_bn(m, 1e-5f, picked);
        DEBUG_EXPECT_TRUE(injected);
        if (!injected) return;
        v3f::FrontendDiagnostics diag;
        auto r = v3f::lower_onnx_model(m, &reg, &diag);
        if (!r.ok()) std::cout << "[fail-det-eps-default] msg=" << r.message() << std::endl;
        DEBUG_EXPECT_TRUE(r.ok());
        if (r.ok()) {
            DEBUG_EXPECT_EQ(r.value().ir.nodes.size(), static_cast<std::size_t>(37));
            std::size_t det = 0;
            for (const auto& n : r.value().ir.nodes) {
                if (n.op_key == "detect_head") ++det;
            }
            DEBUG_EXPECT_EQ(det, static_cast<std::size_t>(1));
            std::cout << "[fail-det-eps-default] ir_nodes=" << r.value().ir.nodes.size()
                      << " detect_head=" << det << std::endl;
        }
    }
}

// ── 3) 无落盘中间 ONNX：前端源码零写盘调用 + 调用前后目录清单不变 ───────────
DEBUG_TEST_F(frontend_failure_fixture, no_intermediate_onnx_written) {
    // a. 代码断言：v3/frontend 源文件不得出现写 ONNX / 通用写文件调用
    const std::vector<std::string> sources = {
        "src/AI/neural_network/v3/frontend/frontend.cpp",
        "src/AI/neural_network/v3/frontend/json/frontend_json.cpp",
        "src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp",
        "src/AI/neural_network/v3/frontend/weight_bind.cpp",
        "src/AI/neural_network/v3/registry/builtin_rules.cpp",
    };
    // 只匹配**调用形态**（带左括号），避免把「禁止调用 save_recognized_onnx」这类
    // 说明文字误判成写盘调用。
    const std::vector<std::string> forbidden = {
        "save_recognized_onnx(", "to_file(", "ofstream", "write_standard_graph(",
        "fopen("};
    std::size_t forbidden_hits = 0;
    for (const auto& rel : sources) {
        std::ifstream f(test_assets::fs_path_utf8(std::string(SOURCE_DIR) + "/" + rel),
                        std::ios::binary);
        DEBUG_ASSERT_TRUE(static_cast<bool>(f));
        if (!f) continue;
        const std::string text((std::istreambuf_iterator<char>(f)),
                               std::istreambuf_iterator<char>());
        for (const auto& tok : forbidden) {
            if (text.find(tok) != std::string::npos) {
                ++forbidden_hits;
                std::cout << "[no-write] " << rel << " 命中禁用写盘标记: " << tok
                          << std::endl;
            }
        }
    }
    DEBUG_EXPECT_EQ(forbidden_hits, static_cast<size_t>(0));

    // b. 调用前后临时目录清单不变（前端只读；合成模型文件在调用前后都在）
    pnn::model m = make_model();
    auto conv = std::make_shared<pnn::node>();
    conv->name = "solo_conv2";
    conv->op_type = "Conv";
    conv->input = {"x", "w"};
    conv->output = {"y"};
    m.graph->node.push_back(conv);
    m.graph->output.push_back(io("y", {1, 3, 4, 4}));
    const auto stamp = static_cast<unsigned long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("t3_frontend_no_write_" + std::to_string(stamp));
    std::error_code dir_ec;
    std::filesystem::create_directories(dir, dir_ec);
    const std::filesystem::path path = dir / "synthetic.onnx";
    DEBUG_ASSERT_TRUE(pnn::to_file(m, path.string()).ok());
    if (!std::filesystem::exists(path)) return;

    const std::set<std::string> before = dir_files(dir);
    v3r::Registry reg;
    v3r::ensure_builtin_onnx_rules(reg);
    v3f::FrontendDiagnostics diag;
    (void)v3f::lower_onnx_file(path, &reg, &diag);  // 本图单输出但非检测头：失败即可
    const std::set<std::string> after = dir_files(dir);
    DEBUG_EXPECT_TRUE(before == after);
    std::size_t added = 0;
    for (const auto& f : after) {
        if (!before.count(f)) ++added;
    }
    std::cout << "[no-write] temp_dir files before=" << before.size()
              << " after=" << after.size() << " added=" << added << std::endl;
    DEBUG_EXPECT_EQ(added, static_cast<size_t>(0));

    std::error_code ec;
    std::filesystem::remove(path, ec);
    std::filesystem::remove_all(dir, ec);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
