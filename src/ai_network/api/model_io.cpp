// model_io.cpp - model_exporter 方法实现
// 将 model_io.h 中的大型方法分离到编译单元

#include "AI/network/api/model_io.h"

namespace AI {
namespace network {
namespace api {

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
    std::ofstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return result<void>::failure(
            network_error::file_write_error,
            "无法打开ONNX文件: " + path);
    }

    // ONNX 魔数
    const char onnx_magic[] = "ONNX";
    file.write(onnx_magic, 4);

    // 版本号
    uint32_t version = 1;
    file.write(reinterpret_cast<const char*>(&version), sizeof(version));

    // 元数据 JSON
    nlohmann::json meta;
    meta["ir_version"] = 7;
    meta["producer_name"] = metadata.framework;
    meta["model_name"] = metadata.name;
    meta["total_params"] = metadata.total_params;
    meta["layer_count"] = weights.size();

    std::string meta_str = meta.dump();
    uint64_t meta_len = meta_str.size();
    file.write(reinterpret_cast<const char*>(&meta_len), sizeof(meta_len));
    file.write(meta_str.c_str(), meta_len);

    // 权重数据（扁平化所有层的权重+偏置）
    std::vector<float> all_weights;
    for (size_t i = 0; i < weights.size(); ++i) {
        all_weights.insert(all_weights.end(), weights[i].begin(), weights[i].end());
        if (i < biases.size()) {
            all_weights.insert(all_weights.end(), biases[i].begin(), biases[i].end());
        }
    }

    uint64_t param_count = all_weights.size();
    file.write(reinterpret_cast<const char*>(&param_count), sizeof(param_count));
    if (param_count > 0) {
        file.write(reinterpret_cast<const char*>(all_weights.data()),
                   param_count * sizeof(float));
    }

    file.close();
    return result<void>::success();
}

} // namespace api
} // namespace network
} // namespace AI
