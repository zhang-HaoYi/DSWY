// test_ir_validate.cpp - V3 IR 校验 pass 四类确定性拒绝（T1 质量门 3）
//
// 覆盖（每类：错误码数值稳定 + 错误信息含节点清单）：
//   1. 缺端口            → V3IR2001 missing_port
//   2. 形状不符          → V3IR3001 shape_mismatch
//   3. 多输出未声明      → V3IR4001 undeclared_output
//   4. 位图空间不匹配    → V3IR6001 bitmap_space_mismatch
// 另覆盖：错误码枚举数值金标、诊断文本确定性（两次校验一致）。

#include "debug/test.hpp"

#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/validate.h"
#include "AI/neural_network/v3/registry/registry.h"

#include <iostream>

using namespace AI::neural_network::v3;

namespace {

// 基础注册表：conv2d（1 入 1 出 + shape_fn + 位图规则）、head（1 入 2 出）
registry::Registry make_registry() {
    registry::Registry reg;

    registry::OperatorDesc conv;
    conv.op_key = "test.conv2d";
    conv.ports = {{"input", registry::PortDir::input, true},
                  {"output", registry::PortDir::output, true}};
    conv.params_schema = {{"out_channels", registry::ParamType::int64, true},
                          {"kernel", registry::ParamType::int64, true}};
    conv.shape_fn = [](const std::map<std::string, std::vector<std::int64_t>>& ins,
                       const Params& ps) -> mylib::result<registry::ShapeResult> {
        auto it = ins.find("input");
        if (it == ins.end() || it->second.size() != 4) {
            return mylib::result<registry::ShapeResult>::success({});
        }
        std::int64_t oc = 8, k = 3;
        if (auto e = ps.find("out_channels"); e != ps.end()) {
            if (auto* v = std::get_if<std::int64_t>(&e->second)) oc = *v;
        }
        if (auto e = ps.find("kernel"); e != ps.end()) {
            if (auto* v = std::get_if<std::int64_t>(&e->second)) k = *v;
        }
        const auto& in = it->second;
        return mylib::result<registry::ShapeResult>::success(
            {{"output", {in[0], oc, in[2] - k + 1, in[3] - k + 1}}});
    };
    conv.block_rule.name = "conv_channel_block";
    conv.block_rule.required_out_space = BitmapSpace::channel;
    (void)reg.register_operator(std::move(conv));

    registry::OperatorDesc head;
    head.op_key = "test.head";
    head.ports = {{"input", registry::PortDir::input, true},
                  {"boxes", registry::PortDir::output, true},
                  {"scores", registry::PortDir::output, true}};
    head.params_schema = {{"nc", registry::ParamType::int64, true}};
    head.shape_fn = [](const std::map<std::string, std::vector<std::int64_t>>& ins,
                       const Params& ps) -> mylib::result<registry::ShapeResult> {
        auto it = ins.find("input");
        if (it == ins.end() || it->second.empty()) {
            return mylib::result<registry::ShapeResult>::success({});
        }
        std::int64_t nc = 80;
        if (auto e = ps.find("nc"); e != ps.end()) {
            if (auto* v = std::get_if<std::int64_t>(&e->second)) nc = *v;
        }
        const auto n = it->second[0];
        return mylib::result<registry::ShapeResult>::success(
            {{"boxes", {n, nc + 4, 100}}, {"scores", {n, nc, 100}}});
    };
    (void)reg.register_operator(std::move(head));

    (void)reg.register_task_kind({"detect", "detection task"});
    (void)reg.register_processor({"test.nms", false, "greedy nms"});
    return reg;
}

Value make_value(std::string name, std::vector<std::int64_t> shape,
                 BitmapSpace space = BitmapSpace::channel) {
    Value v;
    v.name = std::move(name);
    v.kind = ValueKind::activation;
    v.dtype = DType::f32;
    v.shape = std::move(shape);
    v.layout = Layout::nchw;
    v.bitmap_space = space;
    return v;
}

// 合法基础 IR：input0 → conv1 → head1 → (boxes, scores)，全部已声明
Ir base_ir() {
    Value in = make_value("input0", {1, 3, 32, 32}, BitmapSpace::none);
    in.kind = ValueKind::input;
    Value conv_out = make_value("conv_out", {1, 8, 30, 30});
    Value boxes = make_value("boxes", {1, 84, 100});
    Value scores = make_value("scores", {1, 80, 100});

    Node conv;
    conv.name = "conv1";
    conv.op_key = "test.conv2d";
    conv.inputs = {{"input", "input0"}};
    conv.outputs = {{"output", "conv_out"}};
    conv.params = {{"out_channels", std::int64_t{8}},
                   {"kernel", std::int64_t{3}}};

    Node head;
    head.name = "head1";
    head.op_key = "test.head";
    head.inputs = {{"input", "conv_out"}};
    head.outputs = {{"boxes", "boxes"}, {"scores", "scores"}};
    head.params = {{"nc", std::int64_t{80}}};

    Task task;
    task.name = "detect";
    task.kind = "detect";
    task.outputs = {"boxes", "scores"};
    task.post_processor = "test.nms";
    task.metrics = {"map"};

    Ir ir;
    ir.name = "t1_validate_fixture";
    ir.values = {std::move(in), std::move(conv_out), std::move(boxes),
                 std::move(scores)};
    ir.nodes = {std::move(conv), std::move(head)};
    ir.tasks.push_back(std::move(task));
    ir.outputs = {"boxes", "scores"};
    ir.rebuild_connectivity();
    return ir;
}

}  // namespace

// ── 基线：合法 IR 零诊断 ────────────────────────────────────────────────────
DEBUG_TEST(ir_validate, baseline_ok) {
    Ir ir = base_ir();
    registry::Registry reg = make_registry();
    ValidateReport rep = validate(ir, reg);
    if (!rep.ok()) std::cout << rep.to_string() << std::endl;
    DEBUG_EXPECT_TRUE(rep.ok());
}

// ── 类 1：缺端口 → 2001 ────────────────────────────────────────────────────
DEBUG_TEST(ir_validate, missing_port_rejected) {
    Ir ir = base_ir();
    // conv1 解绑必需输入端口
    ir.nodes[0].inputs.clear();
    ir.rebuild_connectivity();

    registry::Registry reg = make_registry();
    ValidateReport rep = validate(ir, reg);
    DEBUG_EXPECT_FALSE(rep.ok());

    const Diagnostic* d = rep.first(ValidateCode::missing_port);
    DEBUG_ASSERT_TRUE(d != nullptr);
    // 错误码数值稳定
    DEBUG_EXPECT_EQ(static_cast<int>(d->code), 2001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::missing_port), 2001);
    // 错误信息含节点清单
    DEBUG_EXPECT_TRUE(d->format().find("conv1") != std::string::npos);
    DEBUG_EXPECT_TRUE(d->format().find("nodes:") != std::string::npos);
    DEBUG_EXPECT_EQ(d->nodes.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_STREQ(d->nodes[0].c_str(), "conv1");
    std::cout << "[diag] " << d->format() << std::endl;
}

// ── 类 2：形状不符 → 3001 ──────────────────────────────────────────────────
DEBUG_TEST(ir_validate, shape_mismatch_rejected) {
    Ir ir = base_ir();
    // conv1 声明输出形状与 shape_fn 推导（1,8,30,30）不符
    ir.values[1].shape = {1, 8, 16, 16};

    registry::Registry reg = make_registry();
    ValidateReport rep = validate(ir, reg);
    DEBUG_EXPECT_FALSE(rep.ok());

    const Diagnostic* d = rep.first(ValidateCode::shape_mismatch);
    DEBUG_ASSERT_TRUE(d != nullptr);
    DEBUG_EXPECT_EQ(static_cast<int>(d->code), 3001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::shape_mismatch), 3001);
    DEBUG_EXPECT_TRUE(d->format().find("conv1") != std::string::npos);
    DEBUG_EXPECT_TRUE(d->format().find("nodes:") != std::string::npos);
    DEBUG_EXPECT_STREQ(d->nodes[0].c_str(), "conv1");
    std::cout << "[diag] " << d->format() << std::endl;
}

// ── 类 3：多输出未声明 → 4001 ──────────────────────────────────────────────
DEBUG_TEST(ir_validate, undeclared_output_rejected) {
    Ir ir = base_ir();
    // head1 的 scores 输出既无消费者也不在 outputs[] 声明
    ir.outputs = {"boxes"};

    registry::Registry reg = make_registry();
    ValidateReport rep = validate(ir, reg);
    DEBUG_EXPECT_FALSE(rep.ok());

    const Diagnostic* d = rep.first(ValidateCode::undeclared_output);
    DEBUG_ASSERT_TRUE(d != nullptr);
    DEBUG_EXPECT_EQ(static_cast<int>(d->code), 4001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::undeclared_output), 4001);
    // 节点清单 = 生产者节点
    DEBUG_EXPECT_TRUE(d->format().find("scores") != std::string::npos);
    DEBUG_EXPECT_TRUE(d->format().find("head1") != std::string::npos);
    DEBUG_EXPECT_TRUE(d->format().find("nodes:") != std::string::npos);
    DEBUG_EXPECT_STREQ(d->nodes[0].c_str(), "head1");
    std::cout << "[diag] " << d->format() << std::endl;
}

// ── 类 4：位图空间不匹配 → 6001 ────────────────────────────────────────────
DEBUG_TEST(ir_validate, bitmap_space_mismatch_rejected) {
    Ir ir = base_ir();
    // conv1 的 block_rule 要求 channel，声明为 spatial
    ir.values[1].bitmap_space = BitmapSpace::spatial;

    registry::Registry reg = make_registry();
    ValidateReport rep = validate(ir, reg);
    DEBUG_EXPECT_FALSE(rep.ok());

    const Diagnostic* d = rep.first(ValidateCode::bitmap_space_mismatch);
    DEBUG_ASSERT_TRUE(d != nullptr);
    DEBUG_EXPECT_EQ(static_cast<int>(d->code), 6001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::bitmap_space_mismatch), 6001);
    DEBUG_EXPECT_TRUE(d->format().find("conv1") != std::string::npos);
    DEBUG_EXPECT_TRUE(d->format().find("nodes:") != std::string::npos);
    DEBUG_EXPECT_STREQ(d->nodes[0].c_str(), "conv1");
    std::cout << "[diag] " << d->format() << std::endl;
}

// ── 诊断确定性：同输入两次校验 to_string 完全一致 ───────────────────────────
DEBUG_TEST(ir_validate, diagnostics_deterministic) {
    Ir ir = base_ir();
    ir.nodes[1].inputs.clear();      // 缺端口（head1 解绑输入）
    ir.values[1].shape = {1, 8, 16, 16};  // 形状不符（conv 推导 1,8,30,30）
    ir.values[1].bitmap_space = BitmapSpace::spatial;  // 位图不符
    ir.outputs = {"boxes"};           // 多输出未声明
    ir.rebuild_connectivity();

    registry::Registry reg = make_registry();
    ValidateReport a = validate(ir, reg);
    ValidateReport b = validate(ir, reg);
    DEBUG_EXPECT_FALSE(a.ok());
    DEBUG_EXPECT_TRUE(a.to_string() == b.to_string());
    // 四类错误码都在同一份报告里
    DEBUG_EXPECT_TRUE(a.first(ValidateCode::missing_port) != nullptr);
    DEBUG_EXPECT_TRUE(a.first(ValidateCode::shape_mismatch) != nullptr);
    DEBUG_EXPECT_TRUE(a.first(ValidateCode::undeclared_output) != nullptr);
    DEBUG_EXPECT_TRUE(a.first(ValidateCode::bitmap_space_mismatch) != nullptr);
    std::cout << "[diags]\n" << a.to_string() << std::endl;
}

// ── 错误码枚举金标（防漂移：数值改动必须显式改测试） ────────────────────────
DEBUG_TEST(ir_validate, error_code_golden) {
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::ok), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::duplicate_name), 1001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::unknown_value_ref), 1002);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::unknown_op), 1003);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::connectivity_mismatch), 1004);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::duplicate_producer), 1005);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::missing_port), 2001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::unknown_port), 2002);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::param_missing), 2003);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::param_type_mismatch), 2004);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::shape_mismatch), 3001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::dtype_mismatch), 3002);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::layout_mismatch), 3003);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::undeclared_output), 4001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::unknown_output_decl), 4002);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::unknown_task_kind), 5001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::task_output_undeclared), 5002);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::unknown_processor), 5003);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::bitmap_space_mismatch), 6001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::unknown_bridge), 7001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::bridge_value_missing), 7002);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::schema_version_unsupported), 8001);
    DEBUG_EXPECT_EQ(static_cast<int>(ValidateCode::invalid_param), 9001);
}

// ── 未知算子 / 未知任务种类 / 未知桥 也确定性拒绝 ───────────────────────────
DEBUG_TEST(ir_validate, unknown_registry_entries_rejected) {
    Ir ir = base_ir();
    ir.nodes[0].op_key = "test.no_such_op";
    ir.tasks[0].kind = "no_such_kind";
    ir.tasks[0].post_processor = "no_such_proc";

    registry::Registry reg = make_registry();
    ValidateReport rep = validate(ir, reg);
    DEBUG_EXPECT_FALSE(rep.ok());
    DEBUG_EXPECT_TRUE(rep.first(ValidateCode::unknown_op) != nullptr);
    DEBUG_EXPECT_TRUE(rep.first(ValidateCode::unknown_task_kind) != nullptr);
    DEBUG_EXPECT_TRUE(rep.first(ValidateCode::unknown_processor) != nullptr);
    DEBUG_EXPECT_EQ(
        static_cast<int>(rep.first(ValidateCode::unknown_op)->code), 1003);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
