/// @file test_onnx.cpp
/// @brief 标准 ONNX 解析/序列化单元测试（自研 protobuf，无第三方依赖）
///
/// 验证 onnx_proto / onnx_parser / onnx_writer 的往返一致性：
/// 构造标准 ModelProto → 写为字节流 → 重新解析 → 比对关键字段。

#include <debug/test.hpp>
#include <cstdio>
#include <cstring>
#include <memory>
#include "parser/onnx/onnx_parser.h"
#include "parser/onnx/onnx_writer.h"

using namespace parser::onnx;

// ═══════════════════════════════════════════════════
// 辅助：构造一个含 Conv + Relu 的最小标准 ONNX 模型
// ═══════════════════════════════════════════════════

static model make_demo_model() {
    model m;
    m.ir_version = 7;
    m.ir_version_set = true;
    m.producer_name = "my-lib-test";

    operator_set_id opset;
    opset.domain = "";
    opset.version = 13;
    opset.version_set = true;
    m.opset_import.push_back(opset);

    // metadata
    m.metadata_props.emplace_back("model_type", "yolov8");
    m.metadata_props.emplace_back("num_classes", "80");

    auto g = std::make_shared<graph>();
    g->name = "test_graph_0";
    m.graph = g;

    // 输入
    value_info input;
    input.name = "images";
    input.type = std::make_shared<type_proto>();
    input.type->tensor = std::make_shared<type_tensor>();
    input.type->tensor->elem_type = static_cast<int32_t>(data_type::float_);
    shape_dimension d1; d1.dim_value = 1; d1.dim_value_set = true;
    shape_dimension d3; d3.dim_value = 3; d3.dim_value_set = true;
    shape_dimension dh; dh.dim_value = 640; dh.dim_value_set = true;
    shape_dimension dw; dw.dim_value = 640; dw.dim_value_set = true;
    input.type->tensor->shape.dim = {d1, d3, dh, dw};
    g->input.push_back(input);

    // 初始权重 tensor（raw_data 编码 float）
    tensor w;
    w.data_type = static_cast<int32_t>(data_type::float_);
    w.dims = {16, 3, 3, 3};
    std::vector<float> wdata(16 * 3 * 3 * 3, 0.0f);
    for (size_t i = 0; i < wdata.size(); ++i) wdata[i] = static_cast<float>(i % 17) * 0.5f;
    w.has_raw = true;
    w.raw_data.resize(wdata.size() * 4);
    std::memcpy(w.raw_data.data(), wdata.data(), wdata.size() * 4);
    w.name = "conv1.weight";
    g->initializer.push_back(w);

    // Conv 节点
    auto node1 = std::make_shared<node>();
    node1->op_type = "Conv";
    node1->name = "conv1";
    node1->domain = "";
    node1->input = {"images", "conv1.weight"};
    node1->output = {"conv1_out"};
    attribute pads; pads.name = "pads"; pads.type = static_cast<int32_t>(attribute_type::ints); pads.ints = {1,1,1,1};
    node1->attribute.push_back(pads);
    g->node.push_back(node1);

    // Relu 节点
    auto node2 = std::make_shared<node>();
    node2->op_type = "Relu";
    node2->name = "relu1";
    node2->input = {"conv1_out"};
    node2->output = {"output"};
    g->node.push_back(node2);

    // 输出
    value_info out;
    out.name = "output";
    out.type = std::make_shared<type_proto>();
    out.type->tensor = std::make_shared<type_tensor>();
    out.type->tensor->elem_type = static_cast<int32_t>(data_type::float_);
    shape_dimension do16; do16.dim_value = 16; do16.dim_value_set = true;
    out.type->tensor->shape.dim = {d1, do16, dh, dw};
    g->output.push_back(out);

    return m;
}

// ═══════════════════════════════════════════════════
// 往返测试（写 → 读 → 比对）
// ═══════════════════════════════════════════════════

DEBUG_TEST(onnx, write_read_roundtrip) {
    model m = make_demo_model();

    auto bytes = to_buffer(m);
    DEBUG_EXPECT_TRUE(bytes.ok());
    DEBUG_EXPECT_TRUE(!bytes.value().empty());

    auto parsed = parse_from_buffer(bytes.value());
    DEBUG_EXPECT_TRUE(parsed.ok());

    const model& p = parsed.value();
    DEBUG_EXPECT_EQ(p.ir_version, 7);
    DEBUG_EXPECT_STREQ(p.producer_name.c_str(), "my-lib-test");
    DEBUG_EXPECT_EQ(p.opset_import.size(), 1u);
    DEBUG_EXPECT_EQ(p.opset_import[0].version, 13);

    // metadata_props
    DEBUG_EXPECT_EQ(p.metadata_props.size(), 2u);
    auto* mt = p.get_metadata("model_type");
    DEBUG_EXPECT_TRUE(mt != nullptr);
    if (mt) DEBUG_EXPECT_STREQ(mt->c_str(), "yolov8");

    // graph
    DEBUG_EXPECT_TRUE(p.graph != nullptr);
    DEBUG_EXPECT_EQ(p.graph->input.size(), 1u);
    DEBUG_EXPECT_STREQ(p.graph->input[0].name.c_str(), "images");
    if (p.graph->input[0].type && p.graph->input[0].type->tensor) {
        DEBUG_EXPECT_EQ(p.graph->input[0].type->tensor->shape.dim.size(), 4u);
    }

    // 节点（Conv + Relu）
    DEBUG_EXPECT_EQ(p.graph->node.size(), 2u);
    DEBUG_EXPECT_STREQ(p.graph->node[0]->op_type.c_str(), "Conv");
    DEBUG_EXPECT_STREQ(p.graph->node[0]->output[0].c_str(), "conv1_out");
    DEBUG_EXPECT_STREQ(p.graph->node[1]->op_type.c_str(), "Relu");

    // Conv 的属性 pads
    bool found_pads = false;
    if (auto* a = p.graph->node[0]->find_attribute("pads")) {
        found_pads = (a->ints.size() == 4 && a->ints[0] == 1 && a->ints[3] == 1);
    }
    DEBUG_EXPECT_TRUE(found_pads);

    // 初始权重
    DEBUG_EXPECT_EQ(p.graph->initializer.size(), 1u);
    const tensor* w0 = p.graph->get_initializer("conv1.weight");
    DEBUG_EXPECT_TRUE(w0 != nullptr);
    if (w0) {
        DEBUG_EXPECT_EQ(w0->dims.size(), 4u);
        std::vector<float> vals;
        DEBUG_EXPECT_TRUE(w0->to_floats(vals));
        DEBUG_EXPECT_EQ(vals.size(), 16u * 3 * 3 * 3);
        if (!vals.empty()) DEBUG_EXPECT_FLOAT_EQ(vals[0], 0.0f, 1e-6);
    }
}

// ═══════════════════════════════════════════════════
// 健壮性：空/非法输入
// ═══════════════════════════════════════════════════

DEBUG_TEST(onnx, reject_invalid_buffer) {
    std::vector<uint8_t> empty;
    auto r1 = parse_from_buffer(empty);
    DEBUG_EXPECT_TRUE(!r1.ok());

    // 非法的 wire-format（首字节 field52 wire5，触发解析失败）
    std::vector<uint8_t> bad = {0x94, 0x0b, 0xff, 0xff, 0xff, 0xff, 0xff};
    auto r2 = parse_from_buffer(bad);
    DEBUG_EXPECT_TRUE(!r2.ok());

    DEBUG_EXPECT_FALSE(is_onnx_buffer(empty));
    DEBUG_EXPECT_TRUE(is_onnx_buffer({0x08}));  // ir_version 首字段
}

// ═══════════════════════════════════════════════════
// 文件读写往返
// ═══════════════════════════════════════════════════

DEBUG_TEST(onnx, file_roundtrip) {
    model m = make_demo_model();
    std::string path = "test_onnx_tmp.onnx";
    auto wr = to_file(m, path);
    DEBUG_EXPECT_TRUE(wr.ok());

    auto rd = parse_from_file(path);
    DEBUG_EXPECT_TRUE(rd.ok());
    if (rd.ok()) {
        DEBUG_EXPECT_STREQ(rd.value().producer_name.c_str(), "my-lib-test");
        DEBUG_EXPECT_EQ(rd.value().graph->node.size(), 2u);
    }
    std::remove(path.c_str());
}

// ═══════════════════════════════════════════════════
// 入口
// ═══════════════════════════════════════════════════

int main(int argc, char** argv) {
    debug::test::runner_config config;
    return debug::test::run_all_tests(config);
}