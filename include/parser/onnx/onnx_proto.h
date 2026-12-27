// onnx_proto.h - ONNX 模型消息结构（自研，纯 C++ 无第三方依赖）
//
// 定义 ONNX protobuf 模型（onnx.proto）对应的 C++ 数据结构。
// 字段编号遵循官方 onnx.proto，便于通用解析/写入标准 ONNX 文件。
// 结构体以读友好、可转为内部表示为首要目标，不承担图执行。
//
// 目标：完整解析 ModelProto / GraphProto / NodeProto / TensorProto /
//       AttributeProto / ValueInfoProto / TypeProto / TensorShapeProto，
//       提取初始权重、算子图、输入输出，供 AI 模块模型导入导出与推理加载。

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <memory>

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser {
namespace onnx {

// ======================= 枚举定义 =======================

// TensorProto.DataType（与官方 onnx 枚举一致）
enum class data_type : int32_t {
    undefined     = 0,
    float_        = 1,
    uint8         = 2,
    int8          = 3,
    uint16        = 4,
    int16         = 5,
    int32         = 6,
    int64         = 7,
    string        = 8,
    bool_         = 9,
    float16       = 10,
    double_       = 11,
    uint32        = 12,
    uint64        = 13,
    complex64     = 14,
    complex128    = 15,
    bfloat16      = 16,
};

// AttributeProto.AttributeType（数值与官方 onnx.proto 的 AttributeProto.AttributeType 一致）
//
// 官方出处：ONNX 官方仓库 onnx.proto，message AttributeProto 内 enum AttributeType：
//   UNDEFINED=0  FLOAT=1  INT=2  STRING=3  TENSOR=4  GRAPH=5
//   FLOATS=6  INTS=7  STRINGS=8  TENSORS=9  GRAPHS=10
//   SPARSE_TENSOR=11  SPARSE_TENSORS=12  TYPE_PROTO=13  TYPE_PROTOS=14
//
// 枚举名沿用仓内历史拼写（float_/int_/string_/graph_ 等带下划线后缀），仅为避免大范围改名；
// 数值一律以上方官方值为准。仓内曾把 sparse_tensor/type_proto 写成 6/7、把复数型写成
// 11..17，与官方错位：解析侧按 protobuf 字段号分派故不受影响，但写出侧的 type 字段会被
// 外部 ONNX 工具误读（例如真实 yolov8n.onnx 的 kernel_shape 类型字段是 7=INTS，旧值会把
// 它标成 TYPE_PROTO）。修改数值时须同步 tests/parser/test_onnx.cpp 的官方值回归断言。
enum class attribute_type : int32_t {
    undefined          = 0,    // UNDEFINED
    float_             = 1,    // FLOAT
    int_               = 2,    // INT
    string_            = 3,    // STRING
    tensor             = 4,    // TENSOR
    graph_             = 5,    // GRAPH
    sparse_tensor      = 11,   // SPARSE_TENSOR
    type_proto         = 13,   // TYPE_PROTO
    floats             = 6,    // FLOATS
    ints               = 7,    // INTS
    strings            = 8,    // STRINGS
    tensors            = 9,    // TENSORS
    graphs             = 10,   // GRAPHS
    sparse_tensors     = 12,   // SPARSE_TENSORS
    type_protos        = 14,   // TYPE_PROTOS
};

// 前向声明
struct node;
struct graph;
struct tensor;
struct sparse_tensor;
struct type_proto;
struct value_info;
struct attribute;

// ======================= 基础结构 =======================

// TensorProto.Segment
struct DSWY_API tensor_segment {
    int64_t begin = 0;
    int64_t end   = 0;
    bool begin_set = false;
    bool end_set   = false;
};

// 张量形状维度（TensorShapeProto.Dimension）
struct DSWY_API shape_dimension {
    std::string dim_param;
    int64_t     dim_value = 0;
    bool        dim_value_set = false;
};

// TensorShapeProto
struct DSWY_API tensor_shape {
    std::vector<shape_dimension> dim;
};

// TypeProto.Tensor
struct DSWY_API type_tensor {
    int32_t            elem_type = 0;   // data_type 枚举值
    tensor_shape       shape;
};

// TypeProto.Sequence
struct DSWY_API type_sequence {
    std::shared_ptr<type_proto> elem_type;
};

// TypeProto
struct DSWY_API type_proto {
    // tensor 类型（绝大多数模型仅用此）
    std::shared_ptr<type_tensor> tensor;
    std::shared_ptr<type_sequence> sequence;
    // denotation（field 6）：官方 onnx 新字段，忽略具体解析
};

// ValueInfoProto（输入/输出/中间值描述）
struct DSWY_API value_info {
    std::string name;
    std::shared_ptr<type_proto> type;
    std::string doc_string;
};

// TensorProto（初始权重 / 常量）
struct DSWY_API tensor {
    std::vector<int64_t> dims;
    int32_t              data_type = static_cast<int32_t>(data_type::undefined);
    std::shared_ptr<tensor_segment> segment;
    // 标量数据（按类型存储，floats/ints/raw 均可）
    std::vector<float>      float_data;
    std::vector<int32_t>    int32_data;
    std::vector<int64_t>    int64_data;
    std::vector<double>     double_data;
    std::vector<uint64_t>   uint64_data;
    std::vector<std::string> string_data;
    // 原始字节（外部存储 / protobuf raw_data）
    std::vector<uint8_t>    raw_data;
    std::string             name;
    std::string             doc_string;
    // 读取原始数据（可选，兼容旧定位）
    bool has_raw = false;

    // 元素总数（按形状计算）
    size_t element_count() const {
        size_t n = 1;
        for (int64_t d : dims) { if (d < 0) return 0; n *= static_cast<size_t>(d); }
        return n;
    }

    // 尝试读取为 float 张量（float_data / raw_data(float) / double_data / int* 转 float）
    bool to_floats(std::vector<float>& out) const {
        if (data_type == static_cast<int32_t>(data_type::float_)) {
            if (!float_data.empty()) { out = float_data; return true; }
            if (has_raw) { out.clear(); out.reserve(raw_data.size() / 4);
                const float* p = reinterpret_cast<const float*>(raw_data.data());
                for (size_t i = 0; i < raw_data.size() / 4; ++i) out.push_back(p[i]);
                return true; }
            return false;
        }
        if (data_type == static_cast<int32_t>(data_type::double_)) {
            out.assign(double_data.begin(), double_data.end());
            return true;
        }
        if (data_type == static_cast<int32_t>(data_type::int64)) {
            out.clear(); out.reserve(int64_data.size());
            for (int64_t v : int64_data) out.push_back(static_cast<float>(v));
            return true;
        }
        if (data_type == static_cast<int32_t>(data_type::int32)) {
            out.assign(int32_data.begin(), int32_data.end());
            return true;
        }
        if (data_type == static_cast<int32_t>(data_type::uint64)) {
            out.clear(); out.reserve(uint64_data.size());
            for (uint64_t v : uint64_data) out.push_back(static_cast<float>(v));
            return true;
        }
        return false;
    }
};

// SparseTensorProto（暂存基本字段）
struct DSWY_API sparse_tensor {
    std::vector<int64_t> dims;
    std::shared_ptr<tensor> values;
    std::shared_ptr<tensor> indices;
};

// 属性（AttributeProto）
struct DSWY_API attribute {
    std::string name;
    int32_t type = static_cast<int32_t>(attribute_type::undefined);
    std::string ref_attr_name;   // field 21（属性Ref，引用共享属性）
    std::string doc_string;      // field 13
    // 标量
    float     f = 0.0f;
    int64_t   i = 0;
    std::string s;
    std::shared_ptr<tensor> t;
    std::shared_ptr<graph> g;
    std::shared_ptr<sparse_tensor> st;
    std::shared_ptr<type_proto> tp;
    // 序列
    std::vector<float> floats;
    std::vector<int64_t> ints;
    std::vector<std::string> strings;
    std::vector<std::shared_ptr<tensor>> tensors;
    std::vector<std::shared_ptr<graph>> graphs;
    std::vector<std::shared_ptr<sparse_tensor>> sparse_tensors;
    std::vector<std::shared_ptr<type_proto>> type_protos;

    // 便捷读取
    bool has_f() const { return type == static_cast<int32_t>(attribute_type::float_) || type == static_cast<int32_t>(attribute_type::floats); }
};

// 算子节点（NodeProto）
struct DSWY_API node {
    std::vector<std::string> input;
    std::vector<std::string> output;
    std::string name;
    std::string op_type;
    std::string domain;
    std::vector<::parser::onnx::attribute> attribute;
    std::string doc_string;
    std::vector<int64_t> overload;   // 零值无意义，保留占位
    std::string control_input;        // 无需复杂处理，保留字符串

    // 按名称查找属性
    const ::parser::onnx::attribute* find_attribute(const std::string& key) const {
        for (const auto& a : attribute) if (a.name == key) return &a;
        return nullptr;
    }
};

// 图（GraphProto）
struct DSWY_API graph {
    std::vector<std::shared_ptr<node>> node;
    std::string name;
    std::vector<tensor> initializer;
    // sparse_initializer（field 15）
    std::vector<sparse_tensor> sparse_initializer;
    std::vector<std::string> doc_string;
    std::vector<value_info> input;
    std::vector<value_info> output;
    std::vector<value_info> value_info;
    // quantization_annotation（field 14）等忽略

    // 便捷：按名称取初始权重
    const tensor* get_initializer(const std::string& name) const {
        for (const auto& t : initializer) if (t.name == name) return &t;
        return nullptr;
    }
};

// OperatorSetIdProto
struct DSWY_API operator_set_id {
    std::string domain;
    int64_t version = 0;
    bool version_set = false;
};

// ModelProto
struct DSWY_API model {
    int64_t ir_version = 0;
    bool ir_version_set = false;
    std::vector<operator_set_id> opset_import;
    std::string producer_name;
    std::string producer_version;
    std::string domain;
    int64_t model_version = 0;
    std::string doc_string;
    std::shared_ptr<graph> graph;
    std::vector<std::pair<std::string, std::string>> metadata_props;  // key=1 val=2

    // 便捷：查询 metadata_props
    const std::string* get_metadata(const std::string& key) const {
        for (const auto& kv : metadata_props) if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

// 解析结果的最高层结构：ModelProto 的持有者
using model_ptr = std::shared_ptr<model>;

} // namespace onnx
} // namespace parser