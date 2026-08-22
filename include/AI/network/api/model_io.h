// model_io.h - 模型序列化与加载
// 支持多种格式的模型保存与加载
//
// 功能：
// - JSON格式序列化
// - 二进制格式序列化
// - 模型版本管理
// - 检查点保存与恢复

#pragma once

#include "network_base.h"
#include "../core/error.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <chrono>
#include <iomanip>

namespace AI {
namespace network {
namespace api {

// 模型格式
enum class model_format {
    JSON,           // JSON格式（可读）
    BINARY,         // 二进制格式（高效）
    HDF5,           // HDF5格式（兼容Keras）
    ONNX            // ONNX格式（跨平台）
};

// 模型元数据
struct model_metadata {
    std::string name;
    std::string version;
    std::string framework = "my-lib";
    std::string created_time;
    std::string modified_time;
    std::string description;
    size_t total_params = 0;
    std::vector<std::string> layer_names;
    std::map<std::string, std::string> custom_fields;
    
    // 生成创建时间
    void set_created_time_now() {
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        std::stringstream ss;
        ss << std::put_time(std::localtime(&time), "%Y-%m-%d %H:%M:%S");
        created_time = ss.str();
    }
};

// 检查点数据
struct checkpoint {
    int epoch;
    float loss;
    float accuracy;
    std::vector<float> parameters;
    model_metadata metadata;
    std::map<std::string, float> metrics;
};

// 模型序列化器
class model_serializer {
public:
    // 保存为JSON
    static result<void> save_json(
        const std::string& path,
        const std::vector<std::vector<float>>& weights,
        const std::vector<std::vector<float>>& biases,
        const model_metadata& metadata
    ) {
        nlohmann::json j;

        // 元数据
        j["metadata"]["name"] = metadata.name;
        j["metadata"]["version"] = metadata.version;
        j["metadata"]["framework"] = metadata.framework;
        j["metadata"]["created_time"] = metadata.created_time;
        j["metadata"]["description"] = metadata.description;
        j["metadata"]["total_params"] = metadata.total_params;
        j["metadata"]["layer_names"] = metadata.layer_names;

        // 权重
        j["weights"] = nlohmann::json::array();
        for (const auto& w : weights) {
            j["weights"].push_back(w);
        }

        // 偏置
        j["biases"] = nlohmann::json::array();
        for (const auto& b : biases) {
            j["biases"].push_back(b);
        }

        // 写入文件
        std::ofstream file(path);
        if (!file.is_open()) {
            return result<void>::failure(
                network_error::file_write_error,
                "无法打开文件: " + path);
        }

        file << j.dump(2);
        return result<void>::success();
    }

    // 从JSON加载
    static result<void> load_json(
        const std::string& path,
        std::vector<std::vector<float>>& weights,
        std::vector<std::vector<float>>& biases,
        model_metadata& metadata
    ) {
        std::ifstream file(path);
        if (!file.is_open()) {
            return result<void>::failure(
                network_error::file_not_found,
                "无法打开文件: " + path);
        }

        try {
            nlohmann::json j;
            file >> j;

            // 元数据
            if (j.contains("metadata")) {
                metadata.name = j["metadata"].value("name", "");
                metadata.version = j["metadata"].value("version", "1.0.0");
                metadata.framework = j["metadata"].value("framework", "my-lib");
                metadata.created_time = j["metadata"].value("created_time", "");
                metadata.description = j["metadata"].value("description", "");
                metadata.total_params = j["metadata"].value("total_params", 0);
                if (j["metadata"].contains("layer_names")) {
                    metadata.layer_names = j["metadata"]["layer_names"].get<std::vector<std::string>>();
                }
            }

            // 权重
            weights.clear();
            if (j.contains("weights")) {
                for (const auto& w : j["weights"]) {
                    weights.push_back(w.get<std::vector<float>>());
                }
            }

            // 偏置
            biases.clear();
            if (j.contains("biases")) {
                for (const auto& b : j["biases"]) {
                    biases.push_back(b.get<std::vector<float>>());
                }
            }
        } catch (const std::exception& e) {
            return result<void>::failure(
                network_error::serialization_error,
                std::string("JSON解析失败: ") + e.what());
        }

        return result<void>::success();
    }
    
    // 保存为二进制
    static result<void> save_binary(
        const std::string& path,
        const std::vector<std::vector<float>>& weights,
        const std::vector<std::vector<float>>& biases,
        const model_metadata& metadata
    ) {
        std::ofstream file(path, std::ios::binary);
        if (!file.is_open()) {
            return result<void>::failure(
                network_error::file_write_error,
                "无法打开二进制文件: " + path);
        }

        // 写入魔数
        uint32_t magic = 0x4D4C4E4B;  // "MLNK"
        file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));

        // 写入版本
        uint32_t version = 1;
        file.write(reinterpret_cast<const char*>(&version), sizeof(version));

        // 写入层数
        uint32_t num_layers = static_cast<uint32_t>(weights.size());
        file.write(reinterpret_cast<const char*>(&num_layers), sizeof(num_layers));

        // 写入每层权重
        for (size_t i = 0; i < weights.size(); ++i) {
            uint32_t w_size = static_cast<uint32_t>(weights[i].size());
            file.write(reinterpret_cast<const char*>(&w_size), sizeof(w_size));
            file.write(reinterpret_cast<const char*>(weights[i].data()),
                      w_size * sizeof(float));

            uint32_t b_size = static_cast<uint32_t>(biases[i].size());
            file.write(reinterpret_cast<const char*>(&b_size), sizeof(b_size));
            file.write(reinterpret_cast<const char*>(biases[i].data()),
                      b_size * sizeof(float));
        }

        return result<void>::success();
    }

    // 保存展平权重块为二进制（复合网络特化：yolov8 等无逐层 weights/biases 二维结构）
    // 由原 save_binary 改造而来，配合 JSON 主文件保存网络原生模型
    static result<void> save_weights_binary(
        const std::string& path,
        const float* data, size_t count,
        const std::string& model_type = "yolov8"
    ) {
        std::ofstream file(path, std::ios::binary);
        if (!file.is_open()) {
            return result<void>::failure(
                network_error::file_write_error,
                "无法打开权重文件: " + path);
        }

        // 写入魔数 "MLWT"
        uint32_t magic = 0x4D4C5754;
        file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));

        // 写入版本
        uint32_t version = 1;
        file.write(reinterpret_cast<const char*>(&version), sizeof(version));

        // 写入模型类型（供加载时校验）
        uint32_t type_len = static_cast<uint32_t>(model_type.size());
        file.write(reinterpret_cast<const char*>(&type_len), sizeof(type_len));
        file.write(model_type.data(), static_cast<std::streamsize>(type_len));

        // 写入参数数量与数据
        uint64_t num = count;
        file.write(reinterpret_cast<const char*>(&num), sizeof(num));
        if (count > 0) {
            file.write(reinterpret_cast<const char*>(data),
                       static_cast<std::streamsize>(count * sizeof(float)));
        }

        return result<void>::success();
    }

    // 加载展平权重块（与 save_weights_binary 配对）
    static result<void> load_weights_binary(
        const std::string& path,
        std::vector<float>& out,
        const std::string& expected_type = "yolov8"
    ) {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) {
            return result<void>::failure(
                network_error::file_not_found,
                "无法打开权重文件: " + path);
        }

        // 读取魔数
        uint32_t magic;
        file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
        if (magic != 0x4D4C5754) {
            return result<void>::failure(
                network_error::serialization_error,
                "权重文件魔数不匹配");
        }

        // 读取版本
        uint32_t version;
        file.read(reinterpret_cast<char*>(&version), sizeof(version));

        // 读取模型类型并校验
        uint32_t type_len;
        file.read(reinterpret_cast<char*>(&type_len), sizeof(type_len));
        std::string type(type_len, '\0');
        file.read(&type[0], static_cast<std::streamsize>(type_len));
        if (!expected_type.empty() && type != expected_type) {
            return result<void>::failure(
                network_error::serialization_error,
                "权重文件类型不匹配: " + type);
        }

        // 读取参数数量与数据
        uint64_t num;
        file.read(reinterpret_cast<char*>(&num), sizeof(num));
        out.resize(static_cast<size_t>(num));
        if (num > 0) {
            file.read(reinterpret_cast<char*>(out.data()),
                      static_cast<std::streamsize>(num * sizeof(float)));
        }

        return result<void>::success();
    }
    
    // 从二进制加载
    static result<void> load_binary(
        const std::string& path,
        std::vector<std::vector<float>>& weights,
        std::vector<std::vector<float>>& biases,
        model_metadata& metadata
    ) {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) {
            return result<void>::failure(
                network_error::file_not_found,
                "无法打开二进制文件: " + path);
        }

        // 读取魔数
        uint32_t magic;
        file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
        if (magic != 0x4D4C4E4B) {
            return result<void>::failure(
                network_error::serialization_error,
                "二进制文件魔数不匹配");
        }

        // 读取版本
        uint32_t version;
        file.read(reinterpret_cast<char*>(&version), sizeof(version));

        // 读取层数
        uint32_t num_layers;
        file.read(reinterpret_cast<char*>(&num_layers), sizeof(num_layers));

        weights.resize(num_layers);
        biases.resize(num_layers);

        for (uint32_t i = 0; i < num_layers; ++i) {
            uint32_t w_size;
            file.read(reinterpret_cast<char*>(&w_size), sizeof(w_size));
            weights[i].resize(w_size);
            file.read(reinterpret_cast<char*>(weights[i].data()),
                     w_size * sizeof(float));

            uint32_t b_size;
            file.read(reinterpret_cast<char*>(&b_size), sizeof(b_size));
            biases[i].resize(b_size);
            file.read(reinterpret_cast<char*>(biases[i].data()),
                     b_size * sizeof(float));
        }

        return result<void>::success();
    }
    
    // 保存检查点
    static result<void> save_checkpoint(
        const std::string& path,
        const checkpoint& cp
    ) {
        nlohmann::json j;

        j["epoch"] = cp.epoch;
        j["loss"] = cp.loss;
        j["accuracy"] = cp.accuracy;
        j["parameters"] = cp.parameters;

        j["metadata"]["name"] = cp.metadata.name;
        j["metadata"]["version"] = cp.metadata.version;

        for (const auto& [key, value] : cp.metrics) {
            j["metrics"][key] = value;
        }

        std::ofstream file(path);
        if (!file.is_open()) {
            return result<void>::failure(
                network_error::file_write_error,
                "无法打开检查点文件: " + path);
        }

        file << j.dump(2);
        return result<void>::success();
    }
    
    // 加载检查点
    static result<void> load_checkpoint(
        const std::string& path,
        checkpoint& cp
    ) {
        std::ifstream file(path);
        if (!file.is_open()) {
            return result<void>::failure(
                network_error::file_not_found,
                "无法打开检查点文件: " + path);
        }

        try {
            nlohmann::json j;
            file >> j;

            cp.epoch = j.value("epoch", 0);
            cp.loss = j.value("loss", 0.0f);
            cp.accuracy = j.value("accuracy", 0.0f);
            cp.parameters = j.value("parameters", std::vector<float>{});

            if (j.contains("metadata")) {
                cp.metadata.name = j["metadata"].value("name", "");
                cp.metadata.version = j["metadata"].value("version", "1.0.0");
            }

            if (j.contains("metrics")) {
                for (auto& [key, value] : j["metrics"].items()) {
                    cp.metrics[key] = value.get<float>();
                }
            }
        } catch (const std::exception& e) {
            return result<void>::failure(
                network_error::serialization_error,
                std::string("检查点解析失败: ") + e.what());
        }

        return result<void>::success();
    }
    
    // 自动检测格式
    static model_format detect_format(const std::string& path) {
        std::string ext = std::filesystem::path(path).extension().string();
        
        if (ext == ".json") return model_format::JSON;
        if (ext == ".bin" || ext == ".dat") return model_format::BINARY;
        if (ext == ".h5" || ext == ".hdf5") return model_format::HDF5;
        if (ext == ".onnx") return model_format::ONNX;
        
        return model_format::JSON;
    }
};

// 模型管理器
class model_manager {
public:
    // 获取默认模型目录
    static std::string get_default_model_dir() {
        return "models/";
    }
    
    // 生成模型文件名
    static std::string generate_model_name(
        const std::string& base_name,
        const std::string& suffix = ""
    ) {
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        std::stringstream ss;
        ss << base_name << "_" 
           << std::put_time(std::localtime(&time), "%Y%m%d_%H%M%S");
        if (!suffix.empty()) {
            ss << "_" << suffix;
        }
        ss << ".json";
        return ss.str();
    }
    
    // 确保目录存在
    static bool ensure_dir(const std::string& path) {
        std::filesystem::path p(path);
        if (p.has_parent_path()) {
            std::error_code ec;
            return std::filesystem::create_directories(p.parent_path(), ec);
        }
        return true;
    }
    
    // 列出目录中的所有模型
    static std::vector<std::string> list_models(const std::string& dir) {
        std::vector<std::string> models;
        
        if (!std::filesystem::exists(dir)) {
            return models;
        }
        
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            if (entry.is_regular_file()) {
                std::string ext = entry.path().extension().string();
                if (ext == ".json" || ext == ".bin" || ext == ".h5") {
                    models.push_back(entry.path().string());
                }
            }
        }
        
        // 按修改时间排序（最新的在前）
        std::sort(models.begin(), models.end(),
            [](const std::string& a, const std::string& b) {
                return std::filesystem::last_write_time(a) > 
                       std::filesystem::last_write_time(b);
            });
        
        return models;
    }
    
    // 删除旧模型（保留最近N个）
    static void cleanup_old_models(
        const std::string& dir,
        int keep_count = 5
    ) {
        auto models = list_models(dir);
        
        for (size_t i = keep_count; i < models.size(); ++i) {
            std::filesystem::remove(models[i]);
        }
    }
};

// ========== P1 扩展：模型导出功能 ==========

// 导出格式枚举
enum class export_format {
    JSON,           // JSON 格式（可读）
    BINARY,         // 二进制格式（高效）
    ONNX,           // ONNX 格式（跨平台兼容）
    TENSORFLOW,     // TensorFlow SavedModel
    PYTORCH         // PyTorch 格式
};

// 模型导出器
class model_exporter {
public:
    // 导出模型到指定格式
    static result<void> export_model(
        const std::string& path,
        const std::vector<std::vector<float>>& weights,
        const std::vector<std::vector<float>>& biases,
        const model_metadata& metadata,
        export_format format = export_format::JSON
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

    // 格式转换（加载 → 再保存为新格式）
    static result<void> convert(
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

    // 获取导出格式的文件扩展名
    static std::string get_extension(export_format format) {
        switch (format) {
            case export_format::JSON:       return ".json";
            case export_format::BINARY:     return ".bin";
            case export_format::ONNX:       return ".onnx";
            case export_format::TENSORFLOW: return ".pb";
            case export_format::PYTORCH:    return ".pt";
            default:                        return ".bin";
        }
    }

private:
    // ONNX 导出（基础骨架）
    static result<void> export_onnx(
        const std::string& path,
        const std::vector<std::vector<float>>& weights,
        const std::vector<std::vector<float>>& biases,
        const model_metadata& metadata
    ) {
        // ONNX 格式使用 protobuf 序列化
        // 当前仅输出占位文件，完整实现需要 protobuf 库
        std::ofstream file(path, std::ios::binary);
        if (!file.is_open()) {
            return result<void>::failure(
                network_error::file_write_error,
                "无法打开ONNX文件: " + path);
        }

        // 写入 ONNX 魔数
        const char onnx_magic[] = "ONNX\x00\x00\x00\x08";
        file.write(onnx_magic, 8);

        // 写入模型版本
        uint64_t ir_version = 7;
        file.write(reinterpret_cast<const char*>(&ir_version), sizeof(ir_version));

        // 写入层数
        uint64_t num_layers = weights.size();
        file.write(reinterpret_cast<const char*>(&num_layers), sizeof(num_layers));

        file.close();
        return result<void>::success();
    }
};

} // namespace api
} // namespace network
} // namespace AI
