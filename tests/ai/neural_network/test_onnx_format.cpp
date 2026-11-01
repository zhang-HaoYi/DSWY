// test_onnx_format.cpp - T1 ONNX 自描述格式测试
//
// 覆盖四件事（对应方案 T1 质量门）：
// 1. 属性映射表覆盖 OperatorRegistry 注册的全部算子类型（不静默跳过）；
// 2. 导出产物逐节点写出的 attribute 与映射表逐项一致，parser 读回值正确
//    （kernel_shape/strides/pads/dilations/axis 均非空）；config 上下文存在时
//    条件属性（c2f.shortcut、detect_head.strides/block_order）也写出；
// 3. graph.input dims=[1,3,640,640] + elem_type=float、graph.output 带 dims、
//    metadata 格式键齐备（既有键语义不变）；
// 4. 未登记算子类型 → 确定性错误（不静默导出空属性）。
// 另加一条"自证"用例：声明的 graph.output dims 必须等于真实前向输出的元素数。

#include "debug/test.hpp"

#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/versioning/onnx/onnx_network_config.h"
#include "AI/neural_network/versioning/onnx/onnx_selfdesc.h"

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/attention_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/operators/layout_adaptor_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "parser/onnx/onnx_parser.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace AI::neural_network;

namespace onnx_sd = AI::neural_network::versioning::onnx;
// 顶层存在同名 runtime 命名空间：显式限定避免与 ::runtime 歧义
namespace nn_runtime = AI::neural_network::runtime;

// 临时产物清理（写在 CWD；不清理会残留仓库根/build）
static void cleanup_tmp_onnx_fmt_files() {
    std::error_code ec;
    std::vector<std::filesystem::path> victims;
    for (const auto& e : std::filesystem::directory_iterator(".", ec)) {
        std::error_code ec2;
        if (e.is_regular_file(ec2)) {
            const std::string name = e.path().filename().string();
            if (name.rfind("tmp_onnx_fmt", 0) == 0) victims.push_back(e.path());
        }
    }
    for (const auto& p : victims) {
        std::error_code rc;
        std::filesystem::remove(p, rc);
    }
}

class onnx_format_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
    void tear_down() override { cleanup_tmp_onnx_fmt_files(); }
};

namespace {

// 取节点的某个属性（不存在返回 nullptr）
const parser::onnx::attribute* attr_of(const parser::onnx::node& n, const char* name) {
    return n.find_attribute(name);
}

// 节点属性名序列（按写入顺序；ONNX 里 attribute 是 repeated，顺序即写出顺序）
std::vector<std::string> attr_names(const parser::onnx::node& n) {
    std::vector<std::string> out;
    out.reserve(n.attribute.size());
    for (const auto& a : n.attribute) out.push_back(a.name);
    return out;
}

// 断言：节点的属性名序列 == 通用 layout + 映射表的「必填」项（条件项缺省省略）
void expect_attr_names_match_table(const parser::onnx::node& n) {
    const auto* mapping = onnx_sd::find_op_attr_mapping(n.op_type);
    DEBUG_EXPECT_TRUE(mapping != nullptr);
    if (!mapping) return;
    std::vector<std::string> expected;
    expected.push_back(onnx_sd::kLayoutAttrName);
    for (const auto& spec : mapping->attrs) {
        if (spec.required) expected.push_back(spec.name);
    }
    const auto actual = attr_names(n);
    DEBUG_EXPECT_EQ(actual.size(), expected.size());
    if (actual.size() != expected.size()) {
        std::cout << "[属性数量不一致] op_type=" << n.op_type << " 实际=[";
        for (const auto& s : actual) std::cout << s << ",";
        std::cout << "] 期望=[";
        for (const auto& s : expected) std::cout << s << ",";
        std::cout << "]" << std::endl;
        return;
    }
    for (size_t i = 0; i < expected.size(); ++i) {
        DEBUG_EXPECT_EQ(actual[i], expected[i]);
    }
}

// 断言：INT 属性存在且等于期望值
void expect_int_attr(const parser::onnx::node& n, const char* name, int64_t want) {
    const auto* a = attr_of(n, name);
    DEBUG_EXPECT_TRUE(a != nullptr);
    if (!a) { std::cout << "[缺属性] " << n.op_type << "." << name << std::endl; return; }
    DEBUG_EXPECT_TRUE(a->type == static_cast<int32_t>(parser::onnx::attribute_type::int_));
    DEBUG_EXPECT_EQ(a->i, want);
}

// 断言：INTS 属性存在且序列相等
void expect_ints_attr(const parser::onnx::node& n, const char* name,
                      const std::vector<int64_t>& want) {
    const auto* a = attr_of(n, name);
    DEBUG_EXPECT_TRUE(a != nullptr);
    if (!a) { std::cout << "[缺属性] " << n.op_type << "." << name << std::endl; return; }
    DEBUG_EXPECT_TRUE(a->type == static_cast<int32_t>(parser::onnx::attribute_type::ints));
    DEBUG_EXPECT_EQ(a->ints.size(), want.size());
    if (a->ints.size() != want.size()) return;
    for (size_t i = 0; i < want.size(); ++i) DEBUG_EXPECT_EQ(a->ints[i], want[i]);
}

// 断言：FLOAT 属性存在且值相等
void expect_float_attr(const parser::onnx::node& n, const char* name, float want) {
    const auto* a = attr_of(n, name);
    DEBUG_EXPECT_TRUE(a != nullptr);
    if (!a) { std::cout << "[缺属性] " << n.op_type << "." << name << std::endl; return; }
    DEBUG_EXPECT_TRUE(a->type == static_cast<int32_t>(parser::onnx::attribute_type::float_));
    DEBUG_EXPECT_FLOAT_EQ(a->f, want, 1e-6f);
}

// 断言：STRING 属性存在且值相等
void expect_string_attr(const parser::onnx::node& n, const char* name, const std::string& want) {
    const auto* a = attr_of(n, name);
    DEBUG_EXPECT_TRUE(a != nullptr);
    if (!a) { std::cout << "[缺属性] " << n.op_type << "." << name << std::endl; return; }
    DEBUG_EXPECT_TRUE(a->type == static_cast<int32_t>(parser::onnx::attribute_type::string_));
    DEBUG_EXPECT_EQ(a->s, want);
}

// 构造覆盖全部注册算子类型的活算子链（每类型至少一个；detect_head 两种分支深度各一）
std::vector<std::shared_ptr<OperatorBase>> make_all_type_ops() {
    std::vector<std::shared_ptr<OperatorBase>> ops;

    // 卷积 / BN / 激活
    ops.push_back(std::make_shared<operators::Conv2dOperator>(3, 4, 3, 2, 1));
    ops.push_back(std::make_shared<operators::BatchNormOperator>(4));
    ops.push_back(std::make_shared<operators::SiluOperator>());
    ops.push_back(std::make_shared<operators::ActivationOperator>(operators::ActivationType::RELU));
    ops.push_back(std::make_shared<operators::ActivationOperator>(operators::ActivationType::SIGMOID));
    ops.push_back(std::make_shared<operators::ActivationOperator>(operators::ActivationType::LEAKY_RELU));

    // 池化 / 拼接 / 上采样 / 全连接
    ops.push_back(std::make_shared<operators::MaxPoolOperator>(3, 1, 1));
    ops.push_back(std::make_shared<operators::AvgPoolOperator>(2, 2, 0));
    ops.push_back(std::make_shared<operators::ConcatOperator>(3));      // 非缺省 axis
    ops.push_back(std::make_shared<operators::UpsampleOperator>(3, "nearest"));  // 非缺省 scale
    ops.push_back(std::make_shared<operators::DenseOperator>(5, 7));

    // C2f（n=2 → 子链 conv 数 2n+2=6）
    {
        auto op = std::make_shared<operators::C2fOperator>();
        OperatorConfig cfg;
        cfg.type = "c2f";
        cfg.params["in_channels"] = 8;
        cfg.params["out_channels"] = 6;   // 偶数（chunk(2)）
        cfg.params["n"] = 2;
        cfg.params["shortcut"] = true;
        DEBUG_EXPECT_TRUE(op->setup(cfg).ok());
        ops.push_back(op);
    }
    // SPPF（mid_channels=4，kernel=5 ⇒ same padding=2）
    {
        auto op = std::make_shared<operators::SPPFOperator>();
        OperatorConfig cfg;
        cfg.type = "sppf";
        cfg.params["in_channels"] = 8;
        cfg.params["out_channels"] = 6;
        cfg.params["mid_channels"] = 4;
        cfg.params["kernel_size"] = 5;
        DEBUG_EXPECT_TRUE(op->setup(cfg).ok());
        ops.push_back(op);
    }
    // Conv+BN+SiLU 融合算子
    {
        auto op = std::make_shared<operators::ConvBnSiLUOperator>();
        OperatorConfig cfg;
        cfg.type = "conv2d";
        cfg.params["in_channels"] = 3;
        cfg.params["out_channels"] = 4;
        cfg.params["kernel_size"] = 3;
        cfg.params["stride"] = 2;
        cfg.params["padding"] = 1;
        DEBUG_EXPECT_TRUE(op->setup(cfg).ok());
        ops.push_back(op);
    }
    // 检测头：depth=1（两尺度，每头 2 个 Parameter）
    {
        auto op = std::make_shared<operators::DetectHeadOperator>();
        OperatorConfig cfg;
        cfg.type = "detect_head";
        cfg.params["in_channels_list"] = std::vector<int>{4, 8};
        cfg.params["num_classes"] = 3;
        cfg.params["reg_max"] = 16;
        cfg.params["branch_depth"] = 1;
        DEBUG_EXPECT_TRUE(op->setup(cfg).ok());
        ops.push_back(op);
    }
    // 检测头：depth=3（单尺度，每头 10 个 Parameter）
    {
        auto op = std::make_shared<operators::DetectHeadOperator>();
        OperatorConfig cfg;
        cfg.type = "detect_head";
        cfg.params["in_channels_list"] = std::vector<int>{8};
        cfg.params["num_classes"] = 3;
        cfg.params["reg_max"] = 16;
        cfg.params["branch_depth"] = 3;
        DEBUG_EXPECT_TRUE(op->setup(cfg).ok());
        ops.push_back(op);
    }
    // 注意力（sequence 布局）
    {
        auto op = std::make_shared<operators::AttentionOperator>();
        OperatorConfig cfg;
        cfg.type = "attention";
        cfg.params["embed_dim"] = 8;
        cfg.params["num_heads"] = 2;
        cfg.params["dropout"] = 0.0f;
        DEBUG_EXPECT_TRUE(op->setup(cfg).ok());
        ops.push_back(op);
    }
    // 布局适配器（DAGBuilder 自动插入的内部算子）
    ops.push_back(std::make_shared<operators::LayoutAdaptorOperator>(
        operators::LayoutAdaptorKind::IMAGE_TO_SEQ));
    ops.push_back(std::make_shared<operators::LayoutAdaptorOperator>(
        operators::LayoutAdaptorKind::SEQ_TO_IMAGE));
    // 内部原语 + 裸复合容器
    ops.push_back(std::make_shared<operators::ChannelSliceOperator>());
    ops.push_back(std::make_shared<operators::ElementwiseAddOperator>());
    ops.push_back(std::make_shared<operators::CompositeOperator>());

    return ops;
}

// 未登记算子类型（继承 SiluOperator 仅改 type()，其余接口可用）
struct UnknownTypeOp : operators::SiluOperator {
    std::string type() const override { return "unknown_op_type"; }
};

} // namespace

// ==============================================================================
// 1. 映射表覆盖注册表的全部算子类型
//    （口径：注册名 ≠ 节点 op_type——ActivationOperator::type() 恒为 "activation"，
//     故用 registry::create(注册名) 造出实例，再校验**实例的 type()** 已登记）
// ==============================================================================
DEBUG_TEST_F(onnx_format_fixture, attr_table_covers_registered_types) {
    const auto types = registry::OperatorRegistry::registered_types();
    DEBUG_EXPECT_TRUE(!types.empty());
    for (const auto& t : types) {
        auto created = registry::OperatorRegistry::create(t);
        DEBUG_EXPECT_TRUE(created.ok());
        if (!created.ok()) {
            std::cout << "[registry 创建失败] " << t << ": " << created.message() << std::endl;
            continue;
        }
        const std::string op_type = created.value()->type();
        const bool found = onnx_sd::find_op_attr_mapping(op_type) != nullptr;
        if (!found) std::cout << "[映射表缺登记] 注册名=" << t << " op_type=" << op_type
                              << std::endl;
        DEBUG_EXPECT_TRUE(found);
    }
    // 反例（防 find 恒真）
    DEBUG_EXPECT_TRUE(onnx_sd::find_op_attr_mapping("no_such_op_type") == nullptr);
    // 映射表自身自洽
    for (const auto& m : onnx_sd::op_attr_table()) {
        DEBUG_EXPECT_TRUE(m.op_type != nullptr);
        for (const auto& spec : m.attrs) {
            DEBUG_EXPECT_TRUE(spec.name != nullptr);
            DEBUG_EXPECT_TRUE(spec.meaning != nullptr);
        }
    }
}

// ==============================================================================
// 2. 逐算子类型的 attribute 写出 + parser 读回断言
// ==============================================================================
DEBUG_TEST_F(onnx_format_fixture, attributes_written_and_parsed_per_type) {
    const std::string path = "tmp_onnx_fmt_attrs.onnx";
    auto ops = make_all_type_ops();
    auto saved = CheckpointIO::save_onnx(ops, path);
    DEBUG_EXPECT_TRUE(saved.ok());
    if (!saved.ok()) { std::cout << "[save_onnx 失败] " << saved.message() << std::endl; return; }

    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const auto* g = parsed.value().graph.get();
    DEBUG_EXPECT_TRUE(g != nullptr);
    if (!g) return;
    DEBUG_EXPECT_EQ(g->node.size(), ops.size());
    if (g->node.size() != ops.size()) return;

    // 2.1 每个节点的属性集合与映射表逐项一致；layout 与活算子一致（节点不空）
    for (size_t i = 0; i < ops.size(); ++i) {
        const auto& n = *g->node[i];
        DEBUG_EXPECT_EQ(n.op_type, ops[i]->type());
        DEBUG_EXPECT_TRUE(!n.attribute.empty());   // 「不得留空 attribute」
        expect_attr_names_match_table(n);
        expect_string_attr(n, onnx_sd::kLayoutAttrName, layout_name(ops[i]->layout()));
    }

    // 2.2 逐类型的关键结构值（kernel_shape/pads/strides/dilations/axis 均非空）
    const auto& n0 = *g->node[0];   // conv2d(3→4,k3,s2,p1)
    expect_int_attr(n0, "in_channels", 3);
    expect_int_attr(n0, "out_channels", 4);
    expect_ints_attr(n0, "kernel_shape", {3, 3});
    expect_ints_attr(n0, "strides", {2, 2});
    expect_ints_attr(n0, "pads", {1, 1, 1, 1});
    expect_ints_attr(n0, "dilations", {1, 1});
    expect_int_attr(n0, "groups", 1);

    const auto& n1 = *g->node[1];   // batch_norm(4)
    expect_int_attr(n1, "num_features", 4);
    expect_float_attr(n1, "epsilon", 1e-5f);
    expect_float_attr(n1, "momentum", 0.1f);

    // 激活：op_type 恒为 "activation"，具体种类经 activation 属性自描述
    const auto& n2 = *g->node[2];   // silu：无结构超参 ⇒ 只有通用 layout
    DEBUG_EXPECT_EQ(n2.op_type, std::string("silu"));
    DEBUG_EXPECT_EQ(n2.attribute.size(), static_cast<size_t>(1));
    if (!n2.attribute.empty()) {
        DEBUG_EXPECT_EQ(n2.attribute[0].name, std::string(onnx_sd::kLayoutAttrName));
    }
    const auto& n3 = *g->node[3];   // relu
    DEBUG_EXPECT_EQ(n3.op_type, std::string("activation"));
    expect_string_attr(n3, "activation", "relu");
    DEBUG_EXPECT_TRUE(attr_of(n3, "alpha") == nullptr);
    const auto& n4 = *g->node[4];   // sigmoid
    expect_string_attr(n4, "activation", "sigmoid");
    const auto& n5 = *g->node[5];   // leaky_relu（无 config ⇒ alpha 省略）
    expect_string_attr(n5, "activation", "leaky_relu");
    DEBUG_EXPECT_TRUE(attr_of(n5, "alpha") == nullptr);

    const auto& n6 = *g->node[6];   // max_pool2d(3,1,1)
    expect_ints_attr(n6, "kernel_shape", {3, 3});
    expect_ints_attr(n6, "strides", {1, 1});
    expect_ints_attr(n6, "pads", {1, 1, 1, 1});
    expect_int_attr(n6, "ceil_mode", 0);

    const auto& n7 = *g->node[7];   // avg_pool2d(2,2,0)
    expect_ints_attr(n7, "kernel_shape", {2, 2});
    expect_ints_attr(n7, "strides", {2, 2});
    expect_ints_attr(n7, "pads", {0, 0, 0, 0});
    expect_int_attr(n7, "count_include_pad", 0);

    const auto& n8 = *g->node[8];   // concat(axis=3)
    expect_int_attr(n8, "axis", 3);

    const auto& n9 = *g->node[9];   // upsample(3, nearest)
    expect_float_attr(n9, "scale", 3.0f);
    expect_string_attr(n9, "mode", "nearest");

    const auto& n10 = *g->node[10]; // dense(5→7)
    expect_int_attr(n10, "in_features", 5);
    expect_int_attr(n10, "out_features", 7);
    expect_int_attr(n10, "axis", -1);

    const auto& n11 = *g->node[11]; // c2f(in8,out6,n2)
    expect_int_attr(n11, "in_channels", 8);
    expect_int_attr(n11, "out_channels", 6);
    expect_int_attr(n11, "n", 2);
    // 无 config 上下文 ⇒ shortcut 为条件属性，省略（不是写 0 猜值）
    DEBUG_EXPECT_TRUE(attr_of(n11, "shortcut") == nullptr);

    const auto& n12 = *g->node[12]; // sppf(in8,mid4,out6,k5)
    expect_int_attr(n12, "in_channels", 8);
    expect_int_attr(n12, "mid_channels", 4);
    expect_int_attr(n12, "out_channels", 6);
    expect_ints_attr(n12, "kernel_shape", {5, 5});
    expect_ints_attr(n12, "strides", {1, 1});
    expect_ints_attr(n12, "pads", {2, 2, 2, 2});

    const auto& n13 = *g->node[13]; // conv_bn_silu(3→4,k3,s2,p1)
    expect_int_attr(n13, "in_channels", 3);
    expect_int_attr(n13, "out_channels", 4);
    expect_ints_attr(n13, "kernel_shape", {3, 3});
    expect_ints_attr(n13, "strides", {2, 2});
    expect_ints_attr(n13, "pads", {1, 1, 1, 1});
    expect_float_attr(n13, "epsilon", 1e-5f);
    expect_float_attr(n13, "momentum", 0.1f);

    const auto& n14 = *g->node[14]; // detect_head depth=1
    expect_int_attr(n14, "num_classes", 3);
    expect_int_attr(n14, "reg_max", 16);
    expect_int_attr(n14, "num_scales", 2);
    expect_ints_attr(n14, "in_channels_list", {4, 8});
    expect_int_attr(n14, "branch_depth", 1);
    DEBUG_EXPECT_TRUE(attr_of(n14, "strides") == nullptr);      // 条件属性（无 config）

    const auto& n15 = *g->node[15]; // detect_head depth=3
    expect_int_attr(n15, "num_scales", 1);
    expect_int_attr(n15, "branch_depth", 3);

    const auto& n16 = *g->node[16]; // attention(E=8,heads=2)
    expect_int_attr(n16, "embed_dim", 8);
    expect_int_attr(n16, "num_heads", 2);
    expect_int_attr(n16, "head_dim", 4);

    const auto& n17 = *g->node[17]; // layout adaptor image→seq
    expect_string_attr(n17, "kind", "image_to_seq");
    const auto& n18 = *g->node[18]; // layout adaptor seq→image
    expect_string_attr(n18, "kind", "seq_to_image");

    const auto& n21 = *g->node[21]; // 裸 composite
    expect_int_attr(n21, "sub_operator_count", 0);
}

// ==============================================================================
// 3. config 上下文存在时，条件属性（c2f.shortcut / detect_head.strides/block_order）写出
// ==============================================================================
DEBUG_TEST_F(onnx_format_fixture, config_context_writes_conditional_attrs) {
    const std::string path = "tmp_onnx_fmt_cond.onnx";
    auto ops = make_all_type_ops();
    // 只取 c2f + detect_head(depth=1) 两个节点做条件属性验证
    std::vector<std::shared_ptr<OperatorBase>> picked = {ops[11], ops[14]};
    const std::vector<std::string> names = {"c2f_0", "detect_0"};
    const std::vector<Connection> conns = {
        {"input", "c2f_0", -1},
        {"c2f_0", "detect_0", -1},
    };

    NetworkConfig cfg;
    cfg.name = "cond_net";
    OperatorConfig oc2f;
    oc2f.type = "c2f";
    oc2f.name = "c2f_0";
    oc2f.params["in_channels"] = 8;
    oc2f.params["out_channels"] = 6;
    oc2f.params["n"] = 2;
    oc2f.params["shortcut"] = true;
    OperatorConfig odet;
    odet.type = "detect_head";
    odet.name = "detect_0";
    odet.params["strides"] = std::vector<int>{8, 16, 32};
    odet.params["block_order"] = std::string("reg_first");
    cfg.operators = {oc2f, odet};
    cfg.connections = conns;
    cfg.dataset.img_size = 64;

    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &names;
    ctx.connections = &conns;

    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(picked, path, nullptr, &ctx).ok());

    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const auto* g = parsed.value().graph.get();
    DEBUG_EXPECT_TRUE(g != nullptr && g->node.size() == 2);
    if (!g || g->node.size() != 2) return;

    expect_int_attr(*g->node[0], "shortcut", 1);
    expect_ints_attr(*g->node[1], "strides", {8, 16, 32});
    expect_string_attr(*g->node[1], "block_order", "reg_first");
    // 由 config 解析出的同名配置键不只是"写得出"，还要能同时保持必填项
    expect_int_attr(*g->node[0], "n", 2);
    expect_int_attr(*g->node[1], "branch_depth", 1);
}

// ==============================================================================
// 4. 未登记算子类型 → 确定性错误（不得静默导出空 attribute）
// ==============================================================================
DEBUG_TEST_F(onnx_format_fixture, unknown_operator_type_fails_loudly) {
    const std::string path = "tmp_onnx_fmt_unknown.onnx";
    std::vector<std::shared_ptr<OperatorBase>> ops;
    ops.push_back(std::make_shared<UnknownTypeOp>());

    auto saved = CheckpointIO::save_onnx(ops, path);
    DEBUG_EXPECT_TRUE(!saved.ok());
    DEBUG_EXPECT_TRUE(saved.error() == mylib::error_code::unsupported);
    DEBUG_EXPECT_TRUE(saved.message().find("unknown_op_type") != std::string::npos);
}

// ==============================================================================
// 5. yolov8 整图：graph.input dims=[1,3,640,640] / elem_type=float / output dims /
//    metadata 格式键
// ==============================================================================
DEBUG_TEST_F(onnx_format_fixture, yolov8_graph_dims_and_metadata) {
    const std::string path = "tmp_onnx_fmt_yolov8.onnx";
    auto cfg_res = ConfigParser::parse_json(yolov8::presets::YOLOV8_SMALL_JSON);
    DEBUG_EXPECT_TRUE(cfg_res.ok());
    if (!cfg_res.ok()) return;
    NetworkConfig cfg = cfg_res.value();
    cfg.dataset.img_size = 640;              // 与训练侧 letterbox 目标尺寸同源
    const int nc = 5;                        // 模拟 DAGTrainer 把 detect_head 的 auto nc 解析为实测值
    for (auto& op : cfg.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = nc;
    }

    auto dag_res = nn_runtime::DAGBuilder::build(cfg);
    DEBUG_EXPECT_TRUE(dag_res.ok());
    if (!dag_res.ok()) { std::cout << dag_res.message() << std::endl; return; }
    const auto& dag = *dag_res.value();
    std::cout << "[DAG] 融合后算子数=" << dag.operators.size() << std::endl;

    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &dag.operator_names;
    ctx.connections = &dag.connections;
    auto saved = CheckpointIO::save_onnx(dag.operators, path, nullptr, &ctx);
    DEBUG_EXPECT_TRUE(saved.ok());
    if (!saved.ok()) { std::cout << saved.message() << std::endl; return; }

    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const auto& m = parsed.value();
    const auto* g = m.graph.get();
    DEBUG_EXPECT_TRUE(g != nullptr);
    if (!g) return;

    // 5.1 graph.input：dims=[1,3,640,640] 且 elem_type=float
    DEBUG_EXPECT_EQ(g->input.size(), static_cast<size_t>(1));
    if (!g->input.empty() && g->input[0].type && g->input[0].type->tensor) {
        const auto& t = *g->input[0].type->tensor;
        DEBUG_EXPECT_EQ(g->input[0].name, std::string("input"));
        DEBUG_EXPECT_EQ(t.elem_type, static_cast<int32_t>(parser::onnx::data_type::float_));
        DEBUG_EXPECT_EQ(t.shape.dim.size(), static_cast<size_t>(4));
        if (t.shape.dim.size() == 4) {
            DEBUG_EXPECT_TRUE(t.shape.dim[0].dim_value_set && t.shape.dim[0].dim_value == 1);
            DEBUG_EXPECT_TRUE(t.shape.dim[1].dim_value_set && t.shape.dim[1].dim_value == 3);
            DEBUG_EXPECT_TRUE(t.shape.dim[2].dim_value_set && t.shape.dim[2].dim_value == 640);
            DEBUG_EXPECT_TRUE(t.shape.dim[3].dim_value_set && t.shape.dim[3].dim_value == 640);
        }
    }

    // 5.2 graph.output：dims 存在且与解析式一致
    //     Σ_scale (4*reg_max + nc) × H_s × W_s，640 输入对应 80/40/20
    const int64_t per_scale = 4 * 16 + nc;
    const int64_t expect_out = per_scale * (80 * 80 + 40 * 40 + 20 * 20);
    DEBUG_EXPECT_EQ(g->output.size(), static_cast<size_t>(1));
    if (!g->output.empty() && g->output[0].type && g->output[0].type->tensor) {
        const auto& t = *g->output[0].type->tensor;
        DEBUG_EXPECT_EQ(t.elem_type, static_cast<int32_t>(parser::onnx::data_type::float_));
        DEBUG_EXPECT_EQ(t.shape.dim.size(), static_cast<size_t>(1));
        if (t.shape.dim.size() == 1) {
            DEBUG_EXPECT_TRUE(t.shape.dim[0].dim_value_set);
            DEBUG_EXPECT_EQ(t.shape.dim[0].dim_value, expect_out);
        }
    }

    // 5.3 metadata 格式键（既有键语义不变，新增键齐备）
    DEBUG_EXPECT_TRUE(m.get_metadata("format") != nullptr);
    DEBUG_EXPECT_TRUE(m.get_metadata("checkpoint_version") != nullptr);
    DEBUG_EXPECT_TRUE(m.get_metadata("mylib_config") != nullptr);
    const std::string* form = m.get_metadata("mylib_graph_form");
    DEBUG_EXPECT_TRUE(form != nullptr && *form == onnx_sd::kGraphFormFused);
    const std::string* schema = m.get_metadata("mylib_attr_schema");
    DEBUG_EXPECT_TRUE(schema != nullptr &&
                      *schema == std::to_string(onnx_sd::kAttrSchemaVersion));
    const std::string* count = m.get_metadata("mylib_operator_count");
    DEBUG_EXPECT_TRUE(count != nullptr);
    if (count) DEBUG_EXPECT_EQ(*count, std::to_string(g->node.size()));
    const std::string* input_layout = m.get_metadata("mylib_input_layout");
    DEBUG_EXPECT_TRUE(input_layout != nullptr && *input_layout == "image");

    // 5.4 每个节点都有属性，且 conv 系的 kernel_shape/pads/strides 非空
    size_t conv_nodes = 0;
    for (const auto& n : g->node) {
        DEBUG_EXPECT_TRUE(n != nullptr);
        if (!n) continue;
        DEBUG_EXPECT_TRUE(!n->attribute.empty());
        if (n->op_type == "conv_bn_silu" || n->op_type == "conv2d") {
            ++conv_nodes;
            DEBUG_EXPECT_TRUE(attr_of(*n, "kernel_shape") != nullptr);
            DEBUG_EXPECT_TRUE(attr_of(*n, "strides") != nullptr);
            DEBUG_EXPECT_TRUE(attr_of(*n, "pads") != nullptr);
        }
        if (n->op_type == "concat") {
            DEBUG_EXPECT_TRUE(attr_of(*n, "axis") != nullptr);
        }
    }
    DEBUG_EXPECT_TRUE(conv_nodes >= 1);
}

// ==============================================================================
// 6. 显式维度覆盖（OnnxSaveContext::input_dims / output_dims）+ 符号维度
// ==============================================================================
DEBUG_TEST_F(onnx_format_fixture, dims_override_and_symbolic_dims) {
    const std::string path = "tmp_onnx_fmt_override.onnx";
    std::vector<std::shared_ptr<OperatorBase>> ops;
    ops.push_back(std::make_shared<operators::DenseOperator>(6, 4));
    ops.push_back(std::make_shared<operators::DenseOperator>(4, 2));

    const std::vector<int64_t> in_dims = {1, 6};
    const std::vector<int64_t> out_dims = {1, -1};      // -1 ⇒ dim_param
    OnnxSaveContext ctx;
    ctx.input_dims = &in_dims;
    ctx.output_dims = &out_dims;

    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(ops, path, nullptr, &ctx).ok());
    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const auto* g = parsed.value().graph.get();
    DEBUG_EXPECT_TRUE(g != nullptr && !g->input.empty() && !g->output.empty());
    if (!g || g->input.empty() || g->output.empty()) return;

    if (g->input[0].type && g->input[0].type->tensor) {
        const auto& dims = g->input[0].type->tensor->shape.dim;
        DEBUG_EXPECT_EQ(dims.size(), static_cast<size_t>(2));
        if (dims.size() == 2) {
            DEBUG_EXPECT_TRUE(dims[0].dim_value == 1);
            DEBUG_EXPECT_TRUE(dims[1].dim_value == 6);
        }
    }
    if (g->output[0].type && g->output[0].type->tensor) {
        const auto& dims = g->output[0].type->tensor->shape.dim;
        DEBUG_EXPECT_EQ(dims.size(), static_cast<size_t>(2));
        if (dims.size() == 2) {
            DEBUG_EXPECT_TRUE(dims[0].dim_value == 1);
            DEBUG_EXPECT_TRUE(!dims[1].dim_value_set);
            DEBUG_EXPECT_EQ(dims[1].dim_param, std::string("dynamic"));
        }
    }
}

// ==============================================================================
// 7. 自证：声明的 graph.output dims == 真实前向输出元素数（单 onnx 重建 → 前向）
// ==============================================================================
DEBUG_TEST_F(onnx_format_fixture, declared_output_dims_match_forward) {
    const std::string path = "tmp_onnx_fmt_forward.onnx";
    const size_t input_hw = 64;
    const int nc = 5;

    auto cfg_res = ConfigParser::parse_json(yolov8::presets::YOLOV8_SMALL_JSON);
    DEBUG_EXPECT_TRUE(cfg_res.ok());
    if (!cfg_res.ok()) return;
    NetworkConfig cfg = cfg_res.value();
    cfg.dataset.img_size = static_cast<int>(input_hw);
    for (auto& op : cfg.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = nc;
    }

    auto dag_res = nn_runtime::DAGBuilder::build(cfg);
    DEBUG_EXPECT_TRUE(dag_res.ok());
    if (!dag_res.ok()) { std::cout << dag_res.message() << std::endl; return; }
    const auto& dag = *dag_res.value();

    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &dag.operator_names;
    ctx.connections = &dag.connections;
    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(dag.operators, path, nullptr, &ctx).ok());

    // 声明值（64 输入 ⇒ 8/4/2 三个尺度）
    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const auto* g = parsed.value().graph.get();
    DEBUG_EXPECT_TRUE(g != nullptr && !g->output.empty());
    if (!g || g->output.empty()) return;
    DEBUG_EXPECT_TRUE(g->output[0].type && g->output[0].type->tensor);
    const auto& out_dims = g->output[0].type->tensor->shape.dim;
    DEBUG_EXPECT_EQ(out_dims.size(), static_cast<size_t>(1));
    if (out_dims.size() != 1) return;
    const int64_t declared = out_dims[0].dim_value;
    const int64_t expect_elems = (4 * 16 + nc) * (8 * 8 + 4 * 4 + 2 * 2);
    DEBUG_EXPECT_EQ(declared, expect_elems);

    // 单 onnx 重建 → 建图 → 载权重 → 真前向
    auto rebuilt = versioning::onnx::load_network_config_from_onnx(path);
    DEBUG_EXPECT_TRUE(rebuilt.ok());
    if (!rebuilt.ok()) { std::cout << rebuilt.message() << std::endl; return; }

    inference::InferenceEngine engine;
    auto build = engine.build_dag(rebuilt.value());
    DEBUG_EXPECT_TRUE(build.ok());
    if (!build.ok()) { std::cout << build.message() << std::endl; return; }
    engine.set_training(false);
    auto loaded = engine.load(path);
    DEBUG_EXPECT_TRUE(loaded.ok());
    if (!loaded.ok()) { std::cout << loaded.message() << std::endl; return; }

    Tensor input({1, 3, input_hw, input_hw});
    auto fwd = engine.forward_dag({input});
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) { std::cout << fwd.message() << std::endl; return; }
    DEBUG_EXPECT_EQ(fwd.value().size(), static_cast<size_t>(1));
    if (fwd.value().empty()) return;
    std::cout << "[前向输出] size=" << fwd.value()[0].size()
              << " 声明 dims=" << declared << std::endl;
    DEBUG_EXPECT_EQ(static_cast<int64_t>(fwd.value()[0].size()), declared);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
