// model_io.cpp - model_exporter 方法实现
// 将 model_io.h 中的大型方法分离到编译单元
// ONNX 通用解析/序列化复用 parser/onnx 模块（自研标准 protobuf，无第三方依赖）

#include "AI/network/api/model_io.h"

#include "parser/onnx/onnx_parser.h"
#include "parser/onnx/onnx_writer.h"

#include <cstring>
#include <cstdlib>
#include <algorithm>

namespace AI {
namespace network {
namespace api {

namespace {

using parser::onnx::model;
using parser::onnx::graph;
using parser::onnx::node;
using parser::onnx::tensor;
using parser::onnx::value_info;
using parser::onnx::type_proto;
using parser::onnx::type_tensor;
using parser::onnx::shape_dimension;
using parser::onnx::data_type;
using parser::onnx::operator_set_id;

// 将 float 数组编码为 ONNX 初始权重张量（raw_data 存储）
tensor make_float_tensor(const std::vector<float>& data, const std::string& name) {
    tensor t;
    t.dims = { static_cast<int64_t>(data.size()) };
    t.data_type = static_cast<int32_t>(data_type::float_);
    t.name = name;
    t.has_raw = true;
    t.raw_data.resize(data.size() * sizeof(float));
    if (!data.empty()) {
        std::memcpy(t.raw_data.data(), data.data(), data.size() * sizeof(float));
    }
    return t;
}

// 从 name 解析权重/偏置索引（"weights_i" / "biases_i"）
int parse_index(const std::string& name, const char* prefix) {
    size_t pos = name.find(prefix);
    if (pos == std::string::npos) return -1;
    std::string tail = name.substr(pos + strlen(prefix));
    // 允许前缀后跟随任意非数字字符再取数字
    size_t p = tail.find_first_of("0123456789");
    if (p == std::string::npos) return -1;
    return std::atoi(tail.c_str() + p);
}

} // namespace

// ========== model_exporter ==========

result<void> model_exporter::export_model(
    const std::string& path,
    const std::vector<std::vector<float>>& weights,
    const std::vector<std::vector<float>>& biases,
    const model_metadata& metadata,
    export_format format
) {
    switch (format) {
        case export_format::JSON:
            return model_serializer::save_json(path, weights, biases, metadata);
        case export_format::BINARY:
            return model_serializer::save_binary(path, weights, biases, metadata);
        case export_format::ONNX:
            return export_onnx(path, weights, biases, metadata);
        default:
            return result<void>::failure(
                network_error::invalid_argument,
                "不支持的导出格式");
    }
}

result<void> model_exporter::convert(
    const std::string& src_path,
    const std::string& dst_path,
    export_format target_format
) {
    std::vector<std::vector<float>> weights, biases;
    model_metadata metadata;

    // 自动检测源格式并加载
    auto src_format = model_serializer::detect_format(src_path);

    switch (src_format) {
        case model_format::JSON: {
            auto r = model_serializer::load_json(src_path, weights, biases, metadata);
            if (!r.ok()) return r;
            break;
        }
        case model_format::BINARY: {
            auto r = model_serializer::load_binary(src_path, weights, biases, metadata);
            if (!r.ok()) return r;
            break;
        }
        case model_format::ONNX: {
            auto r = load_onnx(src_path, weights, biases, metadata);
            if (!r.ok()) return r;
            break;
        }
        default:
            return result<void>::failure(
                network_error::invalid_argument,
                "不支持的源格式");
    }

    // 导出为目标格式
    return export_model(dst_path, weights, biases, metadata, target_format);
}

result<void> model_exporter::export_onnx(
    const std::string& path,
    const std::vector<std::vector<float>>& weights,
    const std::vector<std::vector<float>>& biases,
    const model_metadata& metadata
) {
    // 构建标准 ONNX ModelProto：初始权重写入 graph.initializer，模型信息入 metadata_props
    model m;
    m.ir_version = 7;
    m.ir_version_set = true;
    m.producer_name = metadata.framework.empty() ? "my-lib" : metadata.framework;

    operator_set_id opset;
    opset.version = 13;
    opset.version_set = true;
    m.opset_import.push_back(opset);

    m.metadata_props.emplace_back("model_name", metadata.name);
    m.metadata_props.emplace_back("model_type", "weights");
    m.metadata_props.emplace_back("total_params",
        std::to_string(metadata.total_params));
    m.metadata_props.emplace_back("num_layers",
        std::to_string(weights.size()));

    auto g = std::make_shared<graph>();
    g->name = metadata.name.empty() ? "model" : metadata.name;

    // 权重与偏置按层写入 initializer（命名 weights_i / biases_i，便于还原布局）
    for (size_t i = 0; i < weights.size(); ++i) {
        g->initializer.push_back(make_float_tensor(
            weights[i], "weights_" + std::to_string(i)));
        if (i < biases.size()) {
            g->initializer.push_back(make_float_tensor(
                biases[i], "biases_" + std::to_string(i)));
        }
    }

    // 输入输出占位（数值网络：向量输入 → 向量输出）
    value_info input;
    input.name = "input";
    input.type = std::make_shared<type_proto>();
    input.type->tensor = std::make_shared<type_tensor>();
    input.type->tensor->elem_type = static_cast<int32_t>(data_type::float_);
    shape_dimension dim_d; dim_d.dim_param = "N";  // 动态维度
    // 未补输入长度，使用未知维度
    input.type->tensor->shape.dim = { dim_d };
    g->input.push_back(input);

    value_info output = input;
    output.name = "output";
    g->output.push_back(output);

    m.graph = g;

    auto wres = parser::onnx::to_file(m, path);
    if (!wres.ok()) {
        return result<void>::failure(
            network_error::file_write_error,
            "ONNX 导出失败: " + wres.error_string());
    }
    return result<void>::success();
}

result<void> model_exporter::load_onnx(
    const std::string& path,
    std::vector<std::vector<float>>& weights,
    std::vector<std::vector<float>>& biases,
    model_metadata& metadata
) {
    auto r = parser::onnx::parse_from_file(path);
    if (!r.ok()) {
        return result<void>::failure(
            network_error::serialization_error,
            "ONNX 解析失败: " + r.error_string());
    }
    const model& m = r.value();

    metadata.name = m.get_metadata("model_name")
                        ? *m.get_metadata("model_name") : "";
    if (!m.producer_name.empty()) metadata.framework = m.producer_name;

    weights.clear();
    biases.clear();

    if (!m.graph) return result<void>::success();

    // 提取全部 initializer：优先按 weights_i/biases_i 布局，其余按通用语义分组
    size_t wc = 0, bc = 0;
    std::vector<std::vector<float>> wcache, bcache;
    for (const auto& t : m.graph->initializer) {
        std::vector<float> vals;
        if (!t.to_floats(vals)) continue;
        int widx = parse_index(t.name, "weights_");
        int bidx = parse_index(t.name, "biases_");
        if (bidx >= 0) {
            if (static_cast<size_t>(bcache.size()) <= static_cast<size_t>(bidx))
                bcache.resize(static_cast<size_t>(bidx) + 1);
            bcache[static_cast<size_t>(bidx)] = std::move(vals);
            bc = std::max(bc, static_cast<size_t>(bidx) + 1);
        } else if (widx >= 0) {
            if (static_cast<size_t>(wcache.size()) <= static_cast<size_t>(widx))
                wcache.resize(static_cast<size_t>(widx) + 1);
            wcache[static_cast<size_t>(widx)] = std::move(vals);
            wc = std::max(wc, static_cast<size_t>(widx) + 1);
        } else {
            // 通用：名字含 "bias" 归偏置，否则归权重（保持出现顺序）
            if (t.name.find("bias") != std::string::npos) {
                bcache.push_back(std::move(vals)); ++bc;
            } else {
                wcache.push_back(std::move(vals)); ++wc;
            }
        }
    }
    wcache.resize(wc);
    bcache.resize(bc);
    weights = std::move(wcache);
    biases = std::move(bcache);

    return result<void>::success();
}

} // namespace api
} // namespace network
} // namespace AI
