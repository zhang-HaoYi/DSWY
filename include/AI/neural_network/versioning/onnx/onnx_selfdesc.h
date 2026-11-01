// onnx_selfdesc.h - ONNX 图自描述（算子属性映射表 + 图输入/输出维度推断）
//
// 职责（T1）：
// - 算子属性映射表：声明仓内每个可导出算子类型必须写出的 ONNX attribute 集合、
//   值类型、取值来源（活算子实例 / 同名 OperatorConfig）与语义；
// - 属性采集：按映射表从活算子实例（权威：真正跑的就是它）读取结构超参，
//   活算子未暴露的字段回落到 ctx 提供的同名 OperatorConfig；
// - 图输入/输出维度推断：给定图输入形状，按 NCHW（或 dense/attention 的 2D/3D）
//   契约逐节点传播，产出 graph.output 的 dims（能定值就定值，不能定值给符号维度）。
//
// 设计约束：
// - **不改任何算子/推理数值行为**：本模块只读算子公开访问器、Parameter 形状与
//   子算子结构，不调用 forward/backward，不写任何算子成员；
// - 未登记算子类型 → 调用方必须拿到**确定性错误**，不得静默写出空属性
//   （见 `collect_attributes` 的 unsupported 分支）；
// - 属性名与 NetworkConfig 的 params 键同名（in_channels/out_channels/n/kernel_size…），
//   供 T2 标准图展开与 T3 反向识别共用同一套语义；
// - 全程 mylib::result，不抛异常。
//
// 与 checkpoint_io 的关系：`checkpoint_io.cpp` 的 save_onnx 逐个节点调
// `collect_attributes`，图输出调 `infer_graph_shapes`；本模块不依赖 checkpoint_io。

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mylib/result.hpp"
#include "parser/onnx/onnx_proto.h"

namespace AI::neural_network {
class OperatorBase;
struct NetworkConfig;
struct OperatorConfig;
struct Connection;
} // namespace AI::neural_network

namespace AI::neural_network::versioning::onnx {

// ==============================================================================
// 属性映射表
// ==============================================================================

// 属性值类型（与 parser::onnx::attribute_type 的标量/序列一一对应）
enum class attr_kind {
    int_,    // AttributeProto.i   （INT）
    ints,    // AttributeProto.ints（INTS）
    float_,  // AttributeProto.f   （FLOAT）
    floats,  // AttributeProto.floats（FLOATS）
    string_, // AttributeProto.s   （STRING）
};

// 属性取值来源
enum class attr_source {
    live,   // 活算子实例（公共访问器 / Parameter 形状 / 子算子结构）—— 权威来源
    config, // ctx 提供的同名 OperatorConfig（活算子未暴露的字段，缺失则省略）
};

// 单个属性的登记项
struct attr_spec {
    const char* name;    // ONNX attribute 名
    attr_kind kind;      // 值类型
    attr_source source;  // 取值来源
    bool required;       // true = 缺失即导出失败；false = 条件写出（缺失仅登记到 omitted）
    const char* meaning; // 语义说明（手册「自描述 attribute 表」逐行同源）
};

// 一个算子类型的属性集合（不含通用属性 layout，见 kLayoutAttrName）
struct op_attr_mapping {
    const char* op_type;          // 内部算子类型，与 OperatorBase::type() 全等
    std::vector<attr_spec> attrs; // 该类型的业务属性（顺序即写出顺序）
    const char* note;             // 结构说明（固定值/派生方式）
};

// 属性 Schema 版本：任一属性名/类型/来源变化都必须递增（随 metadata_props 落盘）
inline constexpr int kAttrSchemaVersion = 1;

// 通用属性：每个节点都写，值为算子声明的布局（image / sequence）
inline constexpr const char* kLayoutAttrName = "layout";

// 图形态标识：内部融合图（T2 会追加标准算子图形态，值不同）
inline constexpr const char* kGraphFormFused = "fused";

// 全量映射表（覆盖 builtin_registry 注册的全部可导出算子类型）
const std::vector<op_attr_mapping>& op_attr_table();

// 按类型查映射表；未登记返回 nullptr
const op_attr_mapping* find_op_attr_mapping(const std::string& op_type);

// ==============================================================================
// 属性采集
// ==============================================================================

// 采集上下文
// - config/operator_names：携带 resolved NetworkConfig（融合前结构）时，按节点名解析
//   同名 OperatorConfig 供 attr_source::config 使用；缺省时该类属性省略；
// - omitted：输出参数，记录本次因缺少 config 上下文或键缺失而未写出的条件属性名。
struct attr_context {
    const NetworkConfig* config = nullptr;
    const std::vector<std::string>* operator_names = nullptr;
    const OperatorConfig* config_op = nullptr;   // 已按节点名解析好的同名配置（可空）
    std::vector<std::string> omitted;            // 输出：未写出的条件属性名
};

// 采集一个节点的全部属性（含通用 layout）。
// 错误：算子类型未登记 → mylib::error_code::unsupported（消息含类型名与登记表入口）；
//       活算子结构参数不可读（未 setup / 形状不符）→ serialization_error。
mylib::result<std::vector<parser::onnx::attribute>>
collect_attributes(OperatorBase& op, attr_context& ctx);

// ==============================================================================
// 图输入/输出维度推断
// ==============================================================================

// 单个维度：定值 or 符号名（二者皆空 = 该维未知，调用方不应构造这种 dim_desc）
struct dim_desc {
    bool known = false;   // true → value 有效；false → param 为符号维度名
    int64_t value = 0;
    std::string param;    // 符号维度名（dim_param），如 "height" / "sequence_length"
};

inline dim_desc dim_value(int64_t v) { return dim_desc{true, v, {}}; }
inline dim_desc dim_symbol(std::string name) { return dim_desc{false, 0, std::move(name)}; }

// 形状：dims 为空 = 秩未知（写出侧不写 shape，绝不猜秩）
struct shape_hint {
    std::vector<dim_desc> dims;
    bool rank_known() const { return !dims.empty(); }
    bool fully_known() const {
        if (dims.empty()) return false;
        for (const auto& d : dims) if (!d.known) return false;
        return true;
    }
};

// 显式覆盖（OnnxSaveContext::input_dims）→ shape_hint
shape_hint shape_from_dims(const std::vector<int64_t>& dims);

// 推断图输入形状：
// - 首算子 dense → [1, in_features]；attention → [1, "sequence_length", embed_dim]；
//   其余 image 布局算子 → [1, in_channels, H, W]；
// - in_channels 从首算子派生不出时写符号维度 "in_channels"；
// - H/W 取 config->dataset.img_size（>0 时，与训练侧 letterbox 目标尺寸同源），
//   否则写符号维度 "height"/"width"；
// - ops 为空 → 秩未知（保持旧行为：不写 shape）。
shape_hint infer_graph_input_shape(const std::vector<std::shared_ptr<OperatorBase>>& ops,
                                   const NetworkConfig* config);

// 逐节点形状传播；返回与 ops 同序的节点输出形状（无法推断处为秩未知）。
// 仅供图输出（最后一个节点）使用；中间节点的 value_info 本轮不写出。
mylib::result<std::vector<shape_hint>> infer_graph_shapes(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::vector<std::string>& names,
    const std::vector<Connection>& connections,
    const shape_hint& graph_input,
    const NetworkConfig* config);

// 形状 → ONNX value_info（dims 空则不写 shape，elem_type 照常写）
parser::onnx::value_info make_value_info(const std::string& name,
                                         const shape_hint& shape,
                                         int32_t elem_type);

// 首算子输入通道数（派生不出返回 0）；供 graph.input dims 与测试复用
size_t first_op_in_channels(const std::shared_ptr<OperatorBase>& op);

} // namespace AI::neural_network::versioning::onnx
