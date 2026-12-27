/// @file test_onnx.cpp
/// @brief 标准 ONNX 解析/序列化单元测试（自研 protobuf，无第三方依赖）
///
/// 验证 onnx_proto / onnx_parser / onnx_writer 的往返一致性：
/// 构造标准 ModelProto → 写为字节流 → 重新解析 → 比对关键字段。

#include <debug/test.hpp>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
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
    std::string path = "dswy_test_onnx_tmp.onnx";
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
// AttributeProto 数值类型往返（T1 回归网）
//
// T1 修了属性序列化层的两处缺陷，此前 parser 侧没有任何用例覆盖：
//   1) parser 把 FLOAT 标量（field 2）的 wire type 判成 1（fixed64），于是任何标准
//      FLOAT 属性都被静默跳过（epsilon/momentum/scale 读成 0）；现按 5（fixed32）读；
//   2) writer 曾用 attribute::has_f()（FLOAT 与 FLOATS 皆真）判定标量 f 是否写出，
//      导致 FLOATS 序列属性额外带一个协议外的 f=0 字段；现仅 type==FLOAT 时写。
// 两处都用最小模型（单节点、单属性、极短字符串、无权重张量）覆盖，并附协议级
// 字节断言，避免「读回值恰好等于 0」这类假绿。
// ═══════════════════════════════════════════════════

namespace {

// 最小单节点模型：只有一个节点、一个属性、无 initializer。
model make_single_attr_model(const char* op_type, const attribute& attr0) {
    model m;
    m.ir_version = 7;
    m.ir_version_set = true;
    m.producer_name = "t";
    auto g = std::make_shared<graph>();
    g->name = "g";
    m.graph = g;
    auto n = std::make_shared<node>();
    n->op_type = op_type;
    n->name = "n";
    n->input = {"x"};
    n->output = {"y"};
    n->attribute.push_back(attr0);
    g->node.push_back(n);
    return m;
}

uint32_t float_bits(float v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, 4);
    return u;
}

// 标量 f：AttributeProto field 2 + wire type 5（fixed32）⇒ tag (2<<3)|5 = 0x15。
// 旧 parser 误按 wire type 1（fixed64，tag 0x11）解析，旧 writer 也只在 has_f() 时写。
constexpr uint8_t kScalarFloatTag = 0x15;

bool contains_bytes(const std::vector<uint8_t>& buf, const std::vector<uint8_t>& needle) {
    if (needle.empty() || buf.size() < needle.size()) return false;
    return std::search(buf.begin(), buf.end(), needle.begin(), needle.end()) != buf.end();
}

} // namespace

DEBUG_TEST(onnx, float_scalar_attribute_roundtrip) {
    // 映射表里 conv_bn_silu / batch_norm 会写 epsilon、momentum 这类实值标量
    attribute eps;
    eps.name = "epsilon";
    eps.type = static_cast<int32_t>(attribute_type::float_);
    eps.f = 1e-5f;
    attribute mom;
    mom.name = "momentum";
    mom.type = static_cast<int32_t>(attribute_type::float_);
    mom.f = 0.9f;

    model m = make_single_attr_model("BatchNorm", eps);
    m.graph->node[0]->attribute.push_back(mom);

    auto bytes = to_buffer(m);
    DEBUG_EXPECT_TRUE(bytes.ok());
    if (!bytes.ok()) return;

    // 协议级：标量必须落在 field 2 上、以 fixed32 紧密写出的 4 字节（tag 0x15 + payload）
    const float expect_vals[2] = {1e-5f, 0.9f};
    for (int k = 0; k < 2; ++k) {
        const uint32_t bits = float_bits(expect_vals[k]);
        const std::vector<uint8_t> needle = {
            kScalarFloatTag,
            static_cast<uint8_t>(bits & 0xFFu),
            static_cast<uint8_t>((bits >> 8) & 0xFFu),
            static_cast<uint8_t>((bits >> 16) & 0xFFu),
            static_cast<uint8_t>((bits >> 24) & 0xFFu)};
        DEBUG_EXPECT_TRUE(contains_bytes(bytes.value(), needle));
    }

    auto parsed = parse_from_buffer(bytes.value());
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok() || !parsed.value().graph || parsed.value().graph->node.empty()) return;
    const node& n = *parsed.value().graph->node[0];

    const attribute* a_eps = n.find_attribute("epsilon");
    DEBUG_EXPECT_TRUE(a_eps != nullptr);
    if (a_eps) {
        DEBUG_EXPECT_EQ(a_eps->type, static_cast<int32_t>(attribute_type::float_));
        DEBUG_EXPECT_EQ(float_bits(a_eps->f), float_bits(1e-5f));  // 逐位相等：旧实现读成 0
        DEBUG_EXPECT_FLOAT_EQ(a_eps->f, 1e-5f, 1e-12);
    }
    const attribute* a_mom = n.find_attribute("momentum");
    DEBUG_EXPECT_TRUE(a_mom != nullptr);
    if (a_mom) {
        DEBUG_EXPECT_EQ(a_mom->type, static_cast<int32_t>(attribute_type::float_));
        DEBUG_EXPECT_EQ(float_bits(a_mom->f), float_bits(0.9f));
        DEBUG_EXPECT_FLOAT_EQ(a_mom->f, 0.9f, 1e-12);
    }
}

DEBUG_TEST(onnx, floats_sequence_attribute_no_trailing_scalar) {
    // FLOATS 序列属性（如 Resize 的 scales）：既要完整读回，也不得夹带协议外的标量 f
    const float expect_vals[4] = {1e-5f, 0.9f, 0.1f, -1.0f};
    attribute sc;
    sc.name = "scales";
    sc.type = static_cast<int32_t>(attribute_type::floats);
    sc.floats.assign(expect_vals, expect_vals + 4);

    model m = make_single_attr_model("Resize", sc);
    auto bytes = to_buffer(m);
    DEBUG_EXPECT_TRUE(bytes.ok());
    if (!bytes.ok()) return;

    // 协议级：writer 先写 type（field 20，varint 6 = 官方 FLOATS ⇒ 0xA0 0x01 0x06）
    // 再写 floats（field 7 打包，tag 0x3A + 长度 16 + 16 字节）；旧实现会在两者之间
    // 插入标量 f（0x15 + 00000000），因此「type 字段紧跟 packed floats」这一邻接断言
    // 即可证明没有额外标量。payload 逐字节固定，避免浮点打印/舍入造成的假绿。
    std::vector<uint8_t> tail = {0xA0, 0x01, 0x06, 0x3A, 0x10};
    for (float v : expect_vals) {
        const uint32_t bits = float_bits(v);
        tail.push_back(static_cast<uint8_t>(bits & 0xFFu));
        tail.push_back(static_cast<uint8_t>((bits >> 8) & 0xFFu));
        tail.push_back(static_cast<uint8_t>((bits >> 16) & 0xFFu));
        tail.push_back(static_cast<uint8_t>((bits >> 24) & 0xFFu));
    }
    DEBUG_EXPECT_TRUE(contains_bytes(bytes.value(), tail));
    // 更宽的一层：该最小流的字符串都短于 21 字节、负载字节里也没有 0x15，
    // 因此整条流里出现 0x15 就只可能是「FLOATS 属性夹带的标量 f」——旧实现正是如此。
    DEBUG_EXPECT_FALSE(contains_bytes(bytes.value(), {kScalarFloatTag}));

    auto parsed = parse_from_buffer(bytes.value());
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok() || !parsed.value().graph || parsed.value().graph->node.empty()) return;
    const attribute* a = parsed.value().graph->node[0]->find_attribute("scales");
    DEBUG_EXPECT_TRUE(a != nullptr);
    if (!a) return;
    DEBUG_EXPECT_EQ(a->type, static_cast<int32_t>(attribute_type::floats));
    DEBUG_EXPECT_EQ(a->floats.size(), 4u);
    for (size_t i = 0; i < a->floats.size() && i < 4u; ++i)
        DEBUG_EXPECT_EQ(float_bits(a->floats[i]), float_bits(expect_vals[i]));
    // 没有协议外标量 f ⇒ parser 不该从 field 2 读到任何值
    DEBUG_EXPECT_EQ(float_bits(a->f), float_bits(0.0f));
}

// ═══════════════════════════════════════════════════
// attribute_type 数值与官方 onnx.proto 对齐（T2-Pre 回归网）
//
// 官方 AttributeProto.AttributeType：
//   UNDEFINED=0  FLOAT=1  INT=2  STRING=3  TENSOR=4  GRAPH=5
//   FLOATS=6  INTS=7  STRINGS=8  TENSORS=9  GRAPHS=10
//   SPARSE_TENSOR=11  SPARSE_TENSORS=12  TYPE_PROTO=13  TYPE_PROTOS=14
// 仓内曾把 sparse_tensor/type_proto 写成 6/7、把复数型写成 11..17：解析侧按 protobuf
// 字段号分派故读回无感，但写出侧会把错值写进 AttributeProto.type（field 20），外部
// ONNX 工具据此解释属性。本组用例逐值断言 枚举值 == 官方值，并断言 writer 字节流与
// parser 读回三方自洽（往返自洽，不是只比枚举常量）。
// ═══════════════════════════════════════════════════

DEBUG_TEST(onnx, attribute_type_enum_official_values) {
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::undefined), 0);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::float_), 1);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::int_), 2);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::string_), 3);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::tensor), 4);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::graph_), 5);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::floats), 6);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::ints), 7);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::strings), 8);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::tensors), 9);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::graphs), 10);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::sparse_tensor), 11);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::sparse_tensors), 12);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::type_proto), 13);
    DEBUG_EXPECT_EQ(static_cast<int32_t>(attribute_type::type_protos), 14);
}

DEBUG_TEST(onnx, attribute_type_writer_uses_official_values) {
    // 覆盖四种对外最常见的类型：FLOAT→1、INTS→7（kernel_shape 类复数型）、
    // FLOATS→6（scales）、STRINGS→8。
    attribute af;
    af.name = "epsilon";
    af.type = static_cast<int32_t>(attribute_type::float_);
    af.f = 1e-5f;
    attribute ai;
    ai.name = "kernel_shape";
    ai.type = static_cast<int32_t>(attribute_type::ints);
    ai.ints = {3, 3};
    attribute as;
    as.name = "scales";
    as.type = static_cast<int32_t>(attribute_type::floats);
    as.floats = {1.0f, 2.0f};
    attribute ass;
    ass.name = "names";
    ass.type = static_cast<int32_t>(attribute_type::strings);
    ass.strings = {"a", "b"};

    model m = make_single_attr_model("Conv", af);
    m.graph->node[0]->attribute.push_back(ai);
    m.graph->node[0]->attribute.push_back(as);
    m.graph->node[0]->attribute.push_back(ass);

    auto bytes = to_buffer(m);
    DEBUG_EXPECT_TRUE(bytes.ok());
    if (!bytes.ok()) return;

    // 协议级：属性字节流是「name(field 1，tag 0x0A) 紧跟 type(field 20，tag 0xA0 0x01)
    // 紧跟官方数值」，四类值的官方数值均 < 128 ⇒ 单字节 varint。邻接 needle 同时证明
    // 类型字段没写错位置、也没写错数值。
    struct probe {
        const char* name;
        int32_t official;
    };
    const probe probes[4] = {{"epsilon", 1}, {"kernel_shape", 7}, {"scales", 6}, {"names", 8}};
    for (const auto& pr : probes) {
        std::vector<uint8_t> needle;
        const size_t len = std::strlen(pr.name);
        needle.push_back(0x0A);                       // field 1（name）, wire type 2
        needle.push_back(static_cast<uint8_t>(len));
        needle.insert(needle.end(), pr.name, pr.name + len);
        needle.push_back(0xA0);                       // field 20（type）, wire type 0：tag varint 低字节
        needle.push_back(0x01);                       // tag varint 高字节 ⇒ 20<<3 = 160
        needle.push_back(static_cast<uint8_t>(pr.official));
        DEBUG_EXPECT_TRUE(contains_bytes(bytes.value(), needle));
    }

    auto parsed = parse_from_buffer(bytes.value());
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok() || !parsed.value().graph || parsed.value().graph->node.empty()) return;
    const node& n = *parsed.value().graph->node[0];

    // 往返自洽：parser 读回的 a.type 等于同一官方值（不是等于被改坏的枚举常量）
    const attribute* p_f = n.find_attribute("epsilon");
    DEBUG_EXPECT_TRUE(p_f != nullptr);
    if (p_f) {
        DEBUG_EXPECT_EQ(p_f->type, 1);   // 官方 FLOAT
        DEBUG_EXPECT_EQ(p_f->type, static_cast<int32_t>(attribute_type::float_));
    }
    const attribute* p_i = n.find_attribute("kernel_shape");
    DEBUG_EXPECT_TRUE(p_i != nullptr);
    if (p_i) {
        DEBUG_EXPECT_EQ(p_i->type, 7);   // 官方 INTS
        DEBUG_EXPECT_EQ(p_i->type, static_cast<int32_t>(attribute_type::ints));
        DEBUG_EXPECT_EQ(p_i->ints.size(), 2u);
        if (p_i->ints.size() == 2u) {
            DEBUG_EXPECT_EQ(p_i->ints[0], 3);
            DEBUG_EXPECT_EQ(p_i->ints[1], 3);
        }
    }
    const attribute* p_s = n.find_attribute("scales");
    DEBUG_EXPECT_TRUE(p_s != nullptr);
    if (p_s) {
        DEBUG_EXPECT_EQ(p_s->type, 6);   // 官方 FLOATS
        DEBUG_EXPECT_EQ(p_s->type, static_cast<int32_t>(attribute_type::floats));
        DEBUG_EXPECT_EQ(p_s->floats.size(), 2u);
    }
    const attribute* p_ss = n.find_attribute("names");
    DEBUG_EXPECT_TRUE(p_ss != nullptr);
    if (p_ss) {
        DEBUG_EXPECT_EQ(p_ss->type, 8);  // 官方 STRINGS
        DEBUG_EXPECT_EQ(p_ss->type, static_cast<int32_t>(attribute_type::strings));
        DEBUG_EXPECT_EQ(p_ss->strings.size(), 2u);
    }
}

// ═══════════════════════════════════════════════════
// 真实模型：Ultralytics YOLOv8n 标准 ONNX 结构与权重排布
// ═══════════════════════════════════════════════════

DEBUG_TEST(onnx, parse_real_yolov8n) {
    std::string path = std::string(SOURCE_DIR) + "/tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx";
    auto rd = parse_from_file(path);
    if (!rd.ok()) {
        printf("[yolov8n] 解析失败: %s\n", rd.error_string().c_str());
        DEBUG_EXPECT_TRUE(false);
        return;
    }

    const model& m = rd.value();
    DEBUG_EXPECT_TRUE(m.graph != nullptr);
    if (!m.graph) return;
    const graph& g = *m.graph;

    auto join = [](const std::vector<std::string>& v) {
        std::string s;
        for (size_t i = 0; i < v.size(); ++i) { if (i) s += ","; s += v[i]; }
        return s;
    };
    auto dims_str = [](const tensor* t) {
        std::string s = "[";
        if (t) {
            for (size_t i = 0; i < t->dims.size(); ++i) {
                if (i) s += ",";
                s += std::to_string(t->dims[i]);
            }
        }
        return s + "]";
    };

    // ── 模型级 ──
    printf("[yolov8n] ===== 模型结构摘要 =====\n");
    printf("[yolov8n] ir_version=%lld producer=%s graph=%s\n",
           (long long)m.ir_version, m.producer_name.c_str(), g.name.c_str());
    DEBUG_EXPECT_EQ(m.ir_version, 7);
    DEBUG_EXPECT_STREQ(m.producer_name.c_str(), "pytorch");
    DEBUG_EXPECT_STREQ(g.name.c_str(), "main_graph");

    printf("[yolov8n] opset count=%zu", m.opset_import.size());
    for (const auto& op : m.opset_import)
        printf("  domain=\"%s\" version=%lld", op.domain.c_str(), (long long)op.version);
    printf("\n");
    DEBUG_EXPECT_EQ(m.opset_import.size(), 1u);
    if (!m.opset_import.empty()) {
        DEBUG_EXPECT_STREQ(m.opset_import[0].domain.c_str(), "");
        DEBUG_EXPECT_EQ(m.opset_import[0].version, 12);
    }

    // ── 图输入 / 输出 ──
    DEBUG_EXPECT_EQ(g.input.size(), 1u);
    if (!g.input.empty()) {
        const value_info& in = g.input[0];
        printf("[yolov8n] input: %s", in.name.c_str());
        DEBUG_EXPECT_STREQ(in.name.c_str(), "images");
        if (in.type && in.type->tensor) {
            const type_tensor& tt = *in.type->tensor;
            const int64_t expect_hw[4] = {1, 3, 640, 640};
            printf(" [");
            for (size_t i = 0; i < tt.shape.dim.size(); ++i) {
                printf("%s%lld", i ? "," : "", (long long)tt.shape.dim[i].dim_value);
                DEBUG_EXPECT_TRUE(tt.shape.dim[i].dim_value_set);
                if (i < 4u) DEBUG_EXPECT_EQ(tt.shape.dim[i].dim_value, expect_hw[i]);
            }
            printf("] elem_type=%d\n", tt.elem_type);
            DEBUG_EXPECT_EQ(tt.elem_type, 1);  // float32
            DEBUG_EXPECT_EQ(tt.shape.dim.size(), 4u);
        } else {
            printf(" (缺失 tensor 类型)\n");
            DEBUG_EXPECT_TRUE(false);
        }
    }
    DEBUG_EXPECT_EQ(g.output.size(), 1u);
    if (!g.output.empty()) {
        printf("[yolov8n] output: %s\n", g.output[0].name.c_str());
        DEBUG_EXPECT_STREQ(g.output[0].name.c_str(), "output0");
    }

    // ── 算子直方图（按数量降序） ──
    std::map<std::string, int> hist;
    for (const auto& n : g.node) if (n) ++hist[n->op_type];
    std::vector<std::pair<std::string, int>> ops(hist.begin(), hist.end());
    std::sort(ops.begin(), ops.end(), [](const std::pair<std::string, int>& a,
                                         const std::pair<std::string, int>& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    printf("[yolov8n] ops:");
    for (size_t i = 0; i < ops.size(); ++i) {
        printf(" %s x%d", ops[i].first.c_str(), ops[i].second);
        if ((i + 1) % 9 == 0 && i + 1 < ops.size()) printf("\n               ");
    }
    printf("\n");
    DEBUG_EXPECT_EQ(hist.size(), 17u);
    const std::pair<const char*, int> expect_ops[] = {
        {"Conv", 64},    {"Mul", 60},     {"Sigmoid", 58}, {"Constant", 22},
        {"Concat", 17},  {"Add", 9},      {"Split", 8},    {"Reshape", 8},
        {"MaxPool", 3},  {"Sub", 2},      {"Resize", 2},   {"Slice", 2},
        {"Div", 2},      {"Transpose", 2},{"Shape", 1},    {"Gather", 1},
        {"Softmax", 1},
    };
    for (const auto& e : expect_ops) {
        auto it = hist.find(e.first);
        DEBUG_EXPECT_TRUE(it != hist.end());
        if (it != hist.end()) DEBUG_EXPECT_EQ(it->second, e.second);
    }

    // ── 节点 / 权重 / 参数量 ──
    size_t total_params = 0;
    for (const auto& t : g.initializer) total_params += t.element_count();
    printf("[yolov8n] nodes=%zu initializers=%zu total_params=%zu\n",
           g.node.size(), g.initializer.size(), total_params);
    DEBUG_EXPECT_EQ(g.node.size(), 262u);
    DEBUG_EXPECT_EQ(g.initializer.size(), 127u);
    DEBUG_EXPECT_EQ(total_params, 3151904u);

    // ── 首 / 末节点 ──
    DEBUG_EXPECT_TRUE(!g.node.empty());
    if (!g.node.empty()) {
        const node& n0 = *g.node.front();
        const node& n1 = *g.node.back();
        printf("[yolov8n] first: op=%s in=[%s] out=[%s]\n",
               n0.op_type.c_str(), join(n0.input).c_str(), join(n0.output).c_str());
        printf("[yolov8n] last :  op=%s in=[%s] out=[%s]\n",
               n1.op_type.c_str(), join(n1.input).c_str(), join(n1.output).c_str());
        DEBUG_EXPECT_STREQ(n0.op_type.c_str(), "Conv");
        DEBUG_EXPECT_EQ(n0.input.size(), 3u);
        if (n0.input.size() == 3u) {
            DEBUG_EXPECT_STREQ(n0.input[0].c_str(), "images");
            DEBUG_EXPECT_STREQ(n0.input[1].c_str(), "model.0.conv.weight");
            DEBUG_EXPECT_STREQ(n0.input[2].c_str(), "model.0.conv.bias");
        }
        DEBUG_EXPECT_STREQ(n1.op_type.c_str(), "Concat");
        DEBUG_EXPECT_TRUE(!n1.output.empty());
        if (!n1.output.empty()) DEBUG_EXPECT_STREQ(n1.output[0].c_str(), "output0");
    }

    // ── 关键张量 ──
    const tensor* w_conv = g.get_initializer("model.0.conv.weight");
    const tensor* w_cls  = g.get_initializer("model.22.cv3.0.2.bias");
    const tensor* w_dfl  = g.get_initializer("model.22.dfl.conv.weight");
    printf("[yolov8n] 关键张量: model.0.conv.weight=%s model.22.cv3.0.2.bias=%s model.22.dfl.conv.weight=%s\n",
           dims_str(w_conv).c_str(), dims_str(w_cls).c_str(), dims_str(w_dfl).c_str());
    DEBUG_EXPECT_TRUE(w_conv != nullptr);
    DEBUG_EXPECT_TRUE(w_cls != nullptr);
    DEBUG_EXPECT_TRUE(w_dfl != nullptr);
    if (w_conv) {
        const int64_t expect_dims[4] = {16, 3, 3, 3};
        DEBUG_EXPECT_EQ(w_conv->dims.size(), 4u);
        if (w_conv->dims.size() == 4u)
            for (size_t i = 0; i < 4u; ++i) DEBUG_EXPECT_EQ(w_conv->dims[i], expect_dims[i]);
        std::vector<float> vals;
        DEBUG_EXPECT_TRUE(w_conv->to_floats(vals));
        DEBUG_EXPECT_EQ(vals.size(), 432u);
    }
    if (w_cls) DEBUG_EXPECT_EQ(w_cls->element_count(), 80u);

    // ── 权重排布体检：dtype / dims / raw 字节 / to_floats / NaN / Inf ──
    size_t n_dt = 0, n_dims = 0, n_raw = 0, n_tf = 0;
    size_t nan_cnt = 0, inf_cnt = 0;
    float vmin = 0.0f, vmax = 0.0f;
    bool has_val = false;
    const size_t total = g.initializer.size();
    for (const auto& t : g.initializer) {
        const size_t n = t.element_count();
        if (t.data_type == 1) ++n_dt;  // float32
        bool dims_pos = true;
        for (int64_t d : t.dims) if (d <= 0) dims_pos = false;
        if (dims_pos) ++n_dims;
        if (t.raw_data.size() == n * 4) ++n_raw;
        std::vector<float> vals;
        if (t.to_floats(vals) && vals.size() == n) ++n_tf;
        for (float x : vals) {
            if (x != x) { ++nan_cnt; continue; }                     // NaN
            if (x > 3.0e38f || x < -3.0e38f) { ++inf_cnt; continue; } // Inf
            if (!has_val) { vmin = vmax = x; has_val = true; }
            else { if (x < vmin) vmin = x; if (x > vmax) vmax = x; }
        }
    }
    printf("[yolov8n] 体检: dtype=1 %zu/%zu dims>0 %zu/%zu raw_bytes 匹配 %zu/%zu to_floats %zu/%zu\n",
           n_dt, total, n_dims, total, n_raw, total, n_tf, total);
    printf("[yolov8n] 数值: NaN=%zu Inf=%zu min=%.6g max=%.6g\n", nan_cnt, inf_cnt, vmin, vmax);
    DEBUG_EXPECT_EQ(n_dt, 127u);
    DEBUG_EXPECT_EQ(n_dims, 127u);
    DEBUG_EXPECT_EQ(n_raw, 127u);
    DEBUG_EXPECT_EQ(n_tf, 127u);
    DEBUG_EXPECT_EQ(nan_cnt, 0u);
    DEBUG_EXPECT_EQ(inf_cnt, 0u);

    // ── DFL 真值锚点：Ultralytics 投影层固定权重 arange(16)，可证明 float 解析/小端字节序正确 ──
    if (w_dfl) {
        const int64_t expect_dims[4] = {1, 16, 1, 1};
        DEBUG_EXPECT_EQ(w_dfl->dims.size(), 4u);
        if (w_dfl->dims.size() == 4u)
            for (size_t i = 0; i < 4u; ++i) DEBUG_EXPECT_EQ(w_dfl->dims[i], expect_dims[i]);
        std::vector<float> dfl;
        DEBUG_EXPECT_TRUE(w_dfl->to_floats(dfl));
        DEBUG_EXPECT_EQ(dfl.size(), 16u);
        printf("[yolov8n] DFL anchor:");
        for (size_t i = 0; i < dfl.size() && i < 16u; ++i) printf(" %g", dfl[i]);
        printf("\n");
        for (size_t i = 0; i < dfl.size() && i < 16u; ++i)
            DEBUG_EXPECT_FLOAT_EQ(dfl[i], static_cast<float>(i), 1e-6);
    }

    // ── 拓扑完整性：每个输入必须是 图输入 / 初始权重 / 更早节点输出（ONNX 要求拓扑有序） ──
    std::set<std::string> known;
    for (const auto& vi : g.input) known.insert(vi.name);
    for (const auto& t : g.initializer) known.insert(t.name);
    for (const auto& n : g.node) {
        if (!n) continue;
        for (const auto& in : n->input) {
            if (!known.count(in))
                printf("[yolov8n] 未解析输入: op=%s input=\"%s\"\n", n->op_type.c_str(), in.c_str());
            DEBUG_EXPECT_TRUE(known.count(in) != 0);  // 实测本文件无空串可选输入，可直接逐输入断言
        }
        for (const auto& out : n->output) known.insert(out);
    }

    // ── attribute 类型值对齐官方 onnx.proto（T2-Pre 回归网，只读断言）──
    // 真实 ultralytics 产物的 kernel_shape/strides/pads/dilations 类型字段都是官方
    // INTS=7；旧枚举把 7 当 TYPE_PROTO，写出侧据此标注会被外部 ONNX 工具误读。
    size_t n_attrs = 0, n_ints_attrs = 0, n_kernel_shape = 0;
    for (const auto& n : g.node) {
        if (!n) continue;
        for (const auto& a : n->attribute) {
            ++n_attrs;
            DEBUG_EXPECT_TRUE(a.type >= 0 && a.type <= 14);   // 官方值域 0..14
            if (a.name == "kernel_shape") {
                ++n_kernel_shape;
                DEBUG_EXPECT_EQ(a.type, 7);                   // 官方 INTS
                DEBUG_EXPECT_TRUE(!a.ints.empty());
            }
            if (a.name == "kernel_shape" || a.name == "strides" ||
                a.name == "pads" || a.name == "dilations") {
                ++n_ints_attrs;
                DEBUG_EXPECT_EQ(a.type, 7);                   // 官方 INTS
            }
        }
    }
    printf("[yolov8n] attribute 类型口径: attrs=%zu INTS=%zu kernel_shape=%zu\n",
           n_attrs, n_ints_attrs, n_kernel_shape);
    DEBUG_EXPECT_TRUE(n_kernel_shape > 0u);
    DEBUG_EXPECT_TRUE(n_ints_attrs >= n_kernel_shape);
}

// ═══════════════════════════════════════════════════
// 入口
// ═══════════════════════════════════════════════════

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}