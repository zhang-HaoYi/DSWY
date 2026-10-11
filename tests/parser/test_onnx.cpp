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
}

// ═══════════════════════════════════════════════════
// 入口
// ═══════════════════════════════════════════════════

int main(int argc, char** argv) {
    debug::test::runner_config config;
    return debug::test::run_all_tests(config);
}