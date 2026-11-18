// test_ir_model.cpp - V3 IR 结构 / 连通性 / dump 回解析 / 校验基线（T1 质量门 1、5）
//
// 覆盖：
//   - IR 表达多输出、tasks、bridge、bitmap space、schema_version
//   - rebuild_connectivity 的 producer/consumers 推导
//   - 规范化 dump 可读、可回解析、write_dump 落盘回读 hash 一致
//   - 合法 IR 校验通过（基线）
//   - C11：序列化无 mode / operator_fusion 字段

#include "debug/test.hpp"

#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/ir/validate.h"
#include "AI/neural_network/v3/registry/registry.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace AI::neural_network::v3;

namespace {

// ── 测试注册表（算子契约 fixture） ──────────────────────────────────────────
registry::Registry make_registry() {
    registry::Registry reg;

    registry::OperatorDesc conv;
    conv.op_key = "test.conv2d";
    conv.ports = {{"input", registry::PortDir::input, true},
                  {"output", registry::PortDir::output, true}};
    conv.params_schema = {{"out_channels", registry::ParamType::int64, true},
                          {"kernel", registry::ParamType::int64, true},
                          {"stride", registry::ParamType::int64, false},
                          {"pad", registry::ParamType::int64, false}};
    conv.shape_fn = [](const std::map<std::string, std::vector<std::int64_t>>& ins,
                       const Params& ps) -> mylib::result<registry::ShapeResult> {
        auto it = ins.find("input");
        if (it == ins.end() || it->second.size() != 4) {
            return mylib::result<registry::ShapeResult>::success({});
        }
        std::int64_t oc = 8, k = 3, s = 1, p = 1;
        if (auto e = ps.find("out_channels"); e != ps.end()) {
            if (auto* v = std::get_if<std::int64_t>(&e->second)) oc = *v;
        }
        if (auto e = ps.find("kernel"); e != ps.end()) {
            if (auto* v = std::get_if<std::int64_t>(&e->second)) k = *v;
        }
        if (auto e = ps.find("stride"); e != ps.end()) {
            if (auto* v = std::get_if<std::int64_t>(&e->second)) s = *v;
        }
        if (auto e = ps.find("pad"); e != ps.end()) {
            if (auto* v = std::get_if<std::int64_t>(&e->second)) p = *v;
        }
        const auto& in = it->second;
        std::int64_t h = (in[2] + 2 * p - k) / s + 1;
        std::int64_t w = (in[3] + 2 * p - k) / s + 1;
        return mylib::result<registry::ShapeResult>::success(
            {{"output", {in[0], oc, h, w}}});
    };
    conv.backends = {"cpu"};
    conv.block_rule.name = "conv_channel_block";
    conv.block_rule.required_out_space = BitmapSpace::channel;
    (void)reg.register_operator(std::move(conv));

    registry::OperatorDesc head;
    head.op_key = "test.head";
    head.ports = {{"input", registry::PortDir::input, true},
                  {"boxes", registry::PortDir::output, true},
                  {"scores", registry::PortDir::output, true}};
    head.params_schema = {{"nc", registry::ParamType::int64, true},
                          {"anchors", registry::ParamType::int64, true}};
    head.shape_fn = [](const std::map<std::string, std::vector<std::int64_t>>& ins,
                       const Params& ps) -> mylib::result<registry::ShapeResult> {
        auto it = ins.find("input");
        if (it == ins.end() || it->second.empty()) {
            return mylib::result<registry::ShapeResult>::success({});
        }
        std::int64_t nc = 80, anchors = 100;
        if (auto e = ps.find("nc"); e != ps.end()) {
            if (auto* v = std::get_if<std::int64_t>(&e->second)) nc = *v;
        }
        if (auto e = ps.find("anchors"); e != ps.end()) {
            if (auto* v = std::get_if<std::int64_t>(&e->second)) anchors = *v;
        }
        const auto n = it->second[0];
        return mylib::result<registry::ShapeResult>::success(
            {{"boxes", {n, nc + 4, anchors}}, {"scores", {n, nc, anchors}}});
    };
    head.backends = {"cpu"};
    head.block_rule.name = "head_channel_block";
    head.block_rule.required_out_space = BitmapSpace::channel;
    (void)reg.register_operator(std::move(head));

    registry::BridgeDesc br;
    br.key = "test.layout_bridge";
    br.description = "nchw -> sequence layout bridge";
    br.from_layout = Layout::nchw;
    br.to_layout = Layout::sequence;
    (void)reg.register_bridge(std::move(br));

    (void)reg.register_task_kind({"detect", "detection task"});
    (void)reg.register_processor({"test.nms", false, "greedy nms"});

    return reg;
}

// ── 合法 IR fixture：多输出 head + bridge + task + bitmap space ────────────
Ir build_ir(bool reverse_order = false) {
    Value v_input;
    v_input.name = "input0";
    v_input.kind = ValueKind::input;
    v_input.dtype = DType::f32;
    v_input.shape = {1, 3, 32, 32};
    v_input.layout = Layout::nchw;
    v_input.bitmap_space = BitmapSpace::none;

    Value v_conv;
    v_conv.name = "conv_out";
    v_conv.kind = ValueKind::activation;
    v_conv.dtype = DType::f32;
    v_conv.shape = {1, 8, 32, 32};
    v_conv.layout = Layout::nchw;
    v_conv.bitmap_space = BitmapSpace::channel;

    Value v_boxes;
    v_boxes.name = "head_boxes";
    v_boxes.kind = ValueKind::activation;
    v_boxes.dtype = DType::f32;
    v_boxes.shape = {1, 84, 100};
    v_boxes.layout = Layout::nchw;
    v_boxes.bitmap_space = BitmapSpace::channel;

    Value v_scores;
    v_scores.name = "head_scores";
    v_scores.kind = ValueKind::activation;
    v_scores.dtype = DType::f32;
    v_scores.shape = {1, 80, 100};
    v_scores.layout = Layout::nchw;
    v_scores.bitmap_space = BitmapSpace::channel;

    Value v_seq;
    v_seq.name = "boxes_seq";
    v_seq.kind = ValueKind::activation;
    v_seq.dtype = DType::f32;
    v_seq.shape = {1, 84, 100};
    v_seq.layout = Layout::sequence;
    v_seq.bitmap_space = BitmapSpace::channel;

    Node n_conv;
    n_conv.name = "conv1";
    n_conv.op_key = "test.conv2d";
    n_conv.inputs = {{"input", "input0"}};
    n_conv.outputs = {{"output", "conv_out"}};
    n_conv.params = {{"out_channels", std::int64_t{8}},
                     {"kernel", std::int64_t{3}},
                     {"stride", std::int64_t{1}},
                     {"pad", std::int64_t{1}}};

    Node n_head;
    n_head.name = "head1";
    n_head.op_key = "test.head";
    n_head.inputs = {{"input", "conv_out"}};
    n_head.outputs = {{"boxes", "head_boxes"}, {"scores", "head_scores"}};
    n_head.params = {{"nc", std::int64_t{80}}, {"anchors", std::int64_t{100}}};

    Bridge br;
    br.name = "br1";
    br.bridge_key = "test.layout_bridge";
    br.input = "head_boxes";
    br.output = "boxes_seq";

    Task task;
    task.name = "detect";
    task.kind = "detect";
    task.outputs = {"boxes_seq", "head_scores"};
    task.head_spec = {{"nc", std::int64_t{80}}};
    task.post_processor = "test.nms";
    task.loss = "";
    task.metrics = {"map"};

    Ir ir;
    ir.name = "t1_ir_fixture";

    std::vector<Value> vs{std::move(v_input), std::move(v_conv),
                          std::move(v_boxes), std::move(v_scores),
                          std::move(v_seq)};
    std::vector<Node> ns{std::move(n_conv), std::move(n_head)};
    if (reverse_order) {
        for (auto it = vs.rbegin(); it != vs.rend(); ++it) {
            ir.values.push_back(std::move(*it));
        }
        for (auto it = ns.rbegin(); it != ns.rend(); ++it) {
            ir.nodes.push_back(std::move(*it));
        }
    } else {
        ir.values = std::move(vs);
        ir.nodes = std::move(ns);
    }
    ir.bridges.push_back(std::move(br));
    ir.tasks.push_back(std::move(task));
    ir.outputs = {"boxes_seq", "head_scores"};
    ir.rebuild_connectivity();
    return ir;
}

}  // namespace

// ── 结构：多输出 / tasks / bridge / bitmap space / schema_version ───────────
DEBUG_TEST(ir_model, structure_fields) {
    Ir ir = build_ir();

    DEBUG_EXPECT_EQ(ir.schema_version, kIrSchemaVersion);
    DEBUG_EXPECT_EQ(ir.values.size(), static_cast<std::size_t>(5));
    DEBUG_EXPECT_EQ(ir.nodes.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(ir.tasks.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(ir.outputs.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(ir.bridges.size(), static_cast<std::size_t>(1));

    // 多输出：head1 绑定两个输出端口
    const Node* head = ir.find_node("head1");
    DEBUG_ASSERT_TRUE(head != nullptr);
    DEBUG_EXPECT_EQ(head->outputs.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_TRUE(head->outputs.count("boxes") == 1);
    DEBUG_EXPECT_TRUE(head->outputs.count("scores") == 1);

    // task 字段
    DEBUG_ASSERT_EQ(ir.tasks.size(), static_cast<std::size_t>(1));
    const Task& t = ir.tasks[0];
    DEBUG_EXPECT_STREQ(t.kind.c_str(), "detect");
    DEBUG_EXPECT_EQ(t.outputs.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_TRUE(!t.head_spec.empty());
    DEBUG_EXPECT_STREQ(t.post_processor.c_str(), "test.nms");
    DEBUG_EXPECT_EQ(t.metrics.size(), static_cast<std::size_t>(1));

    // bridge 一等节点（C8）
    const Bridge* b = ir.find_bridge("br1");
    DEBUG_ASSERT_TRUE(b != nullptr);
    DEBUG_EXPECT_STREQ(b->bridge_key.c_str(), "test.layout_bridge");

    // bitmap space 声明
    const Value* conv_out = ir.find_value("conv_out");
    DEBUG_ASSERT_TRUE(conv_out != nullptr);
    DEBUG_EXPECT_TRUE(conv_out->bitmap_space == BitmapSpace::channel);

    // dump 覆盖全部一等字段
    auto dumped = dump_json(ir, /*pretty=*/true);
    DEBUG_ASSERT_TRUE(dumped.ok());
    DEBUG_EXPECT_TRUE(dumped.value().find("schema_version") != std::string::npos);
    DEBUG_EXPECT_TRUE(dumped.value().find("bitmap_space") != std::string::npos);
    DEBUG_EXPECT_TRUE(dumped.value().find("bridge_key") != std::string::npos);
    DEBUG_EXPECT_TRUE(dumped.value().find("head_spec") != std::string::npos);
    std::cout << "[dump-sample]\n" << dumped.value() << std::endl;
}

// ── 连通性推导 ──────────────────────────────────────────────────────────────
DEBUG_TEST(ir_model, connectivity_rebuild) {
    Ir ir = build_ir();

    const Value* input0 = ir.find_value("input0");
    DEBUG_ASSERT_TRUE(input0 != nullptr);
    DEBUG_EXPECT_STREQ(input0->producer.c_str(), "");
    DEBUG_ASSERT_EQ(input0->consumers.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_STREQ(input0->consumers[0].c_str(), "conv1");

    const Value* conv_out = ir.find_value("conv_out");
    DEBUG_ASSERT_TRUE(conv_out != nullptr);
    DEBUG_EXPECT_STREQ(conv_out->producer.c_str(), "conv1");
    DEBUG_ASSERT_EQ(conv_out->consumers.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_STREQ(conv_out->consumers[0].c_str(), "head1");

    const Value* boxes = ir.find_value("head_boxes");
    DEBUG_ASSERT_TRUE(boxes != nullptr);
    DEBUG_EXPECT_STREQ(boxes->producer.c_str(), "head1");
    DEBUG_ASSERT_EQ(boxes->consumers.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_STREQ(boxes->consumers[0].c_str(), "br1");

    const Value* seq = ir.find_value("boxes_seq");
    DEBUG_ASSERT_TRUE(seq != nullptr);
    DEBUG_EXPECT_STREQ(seq->producer.c_str(), "br1");
    DEBUG_EXPECT_EQ(seq->consumers.size(), static_cast<std::size_t>(0));

    const Value* scores = ir.find_value("head_scores");
    DEBUG_ASSERT_TRUE(scores != nullptr);
    DEBUG_EXPECT_STREQ(scores->producer.c_str(), "head1");
    DEBUG_EXPECT_EQ(scores->consumers.size(), static_cast<std::size_t>(0));
}

// ── dump 可读、可回解析、write_dump 落盘回读一致（质量门 5） ────────────────
DEBUG_TEST(ir_model, dump_roundtrip) {
    Ir ir = build_ir();

    auto pretty = dump_json(ir, /*pretty=*/true);
    DEBUG_ASSERT_TRUE(pretty.ok());
    // 可读：多行 + 缩进
    DEBUG_EXPECT_TRUE(pretty.value().find('\n') != std::string::npos);

    auto parsed = parse_json(pretty.value());
    DEBUG_ASSERT_TRUE(parsed.ok());
    DEBUG_EXPECT_EQ(ir_hash(parsed.value()), ir_hash(ir));
    DEBUG_EXPECT_EQ(parsed.value().values.size(), ir.values.size());
    DEBUG_EXPECT_EQ(parsed.value().nodes.size(), ir.nodes.size());
    DEBUG_EXPECT_EQ(parsed.value().tasks.size(), ir.tasks.size());
    DEBUG_EXPECT_EQ(parsed.value().bridges.size(), ir.bridges.size());
    DEBUG_EXPECT_EQ(parsed.value().outputs.size(), ir.outputs.size());

    // write_dump 落盘（平台临时目录，不写 build\）→ 回读解析 hash 一致
    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    DEBUG_ASSERT_TRUE(!ec);
    auto path = dir / "t1_v3_ir_dump_sample.json";
    auto wr = write_dump(ir, path.string(), /*pretty=*/true);
    DEBUG_ASSERT_TRUE(wr.ok());

    std::ifstream ifs(path, std::ios::binary);
    DEBUG_ASSERT_TRUE(ifs.good());
    std::stringstream ss;
    ss << ifs.rdbuf();
    auto from_file = parse_json(ss.str());
    DEBUG_ASSERT_TRUE(from_file.ok());
    DEBUG_EXPECT_EQ(ir_hash(from_file.value()), ir_hash(ir));
    std::cout << "[dump-path] " << path.string() << std::endl;
}

// ── C11：序列化无 mode / operator_fusion 字段 ──────────────────────────────
DEBUG_TEST(ir_model, no_mode_fields) {
    Ir ir = build_ir();
    auto dumped = dump_json(ir, /*pretty=*/false);
    DEBUG_ASSERT_TRUE(dumped.ok());
    DEBUG_EXPECT_TRUE(dumped.value().find("operator_fusion") == std::string::npos);
    DEBUG_EXPECT_TRUE(dumped.value().find("\"mode\"") == std::string::npos);
}

// ── 合法 IR 校验通过（基线） ────────────────────────────────────────────────
DEBUG_TEST(ir_model, validate_baseline_ok) {
    Ir ir = build_ir();
    registry::Registry reg = make_registry();
    ValidateReport rep = validate(ir, reg);
    if (!rep.ok()) {
        std::cout << "[validate-fail]\n" << rep.to_string() << std::endl;
    }
    DEBUG_EXPECT_TRUE(rep.ok());
    // 确定性：两次校验输出一致
    ValidateReport rep2 = validate(ir, reg);
    DEBUG_EXPECT_TRUE(rep.to_string() == rep2.to_string());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
