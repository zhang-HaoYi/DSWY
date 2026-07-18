// model_metadata.h - 神经网络模型元数据
// 提供通用的模型信息描述和管理接口
//
// 功能：
// - 模型基本信息（名称、版本、架构）
// - 模型配置（层结构、参数数量）
// - 训练信息（训练轮数、优化器）
// - 元数据键值存储

#pragma once

#include <string>
#include <vector>
#include <map>
#include <variant>
#include <cstdint>
#include <sstream>

namespace AI {
namespace network {
namespace core {

// ========== 元数据值类型 ==========

// 元数据值（变体类型）
using metadata_value = std::variant<
    int64_t,        // 整数
    double,         // 浮点数
    bool,           // 布尔值
    std::string,    // 字符串
    std::vector<int64_t>,   // 整数数组
    std::vector<double>,    // 浮点数组
    std::vector<std::string> // 字符串数组
>;

// 元数据键值对
using metadata_kv = std::map<std::string, metadata_value>;

// ========== 模型基本信息 ==========

// 模型架构类型
enum class model_architecture {
    UNKNOWN,
    MLP,        // 多层感知机
    CNN,        // 卷积神经网络
    RNN,        // 循环神经网络
    TRANSFORMER,// Transformer
    GPT,        // GPT 系列
    BERT,       // BERT 系列
    LLAMA,      // LLaMA 系列
    YOLO,       // YOLO 系列
    CUSTOM      // 自定义
};

// 架构类型转字符串
inline std::string architecture_to_string(model_architecture arch) {
    switch (arch) {
        case model_architecture::MLP: return "MLP";
        case model_architecture::CNN: return "CNN";
        case model_architecture::RNN: return "RNN";
        case model_architecture::TRANSFORMER: return "Transformer";
        case model_architecture::GPT: return "GPT";
        case model_architecture::BERT: return "BERT";
        case model_architecture::LLAMA: return "LLaMA";
        case model_architecture::YOLO: return "YOLO";
        case model_architecture::CUSTOM: return "Custom";
        default: return "Unknown";
    }
}

// 字符串转架构类型
inline model_architecture string_to_architecture(const std::string& s) {
    if (s == "MLP") return model_architecture::MLP;
    if (s == "CNN") return model_architecture::CNN;
    if (s == "RNN") return model_architecture::RNN;
    if (s == "Transformer") return model_architecture::TRANSFORMER;
    if (s == "GPT") return model_architecture::GPT;
    if (s == "BERT") return model_architecture::BERT;
    if (s == "LLaMA" || s == "LLAMA") return model_architecture::LLAMA;
    if (s == "YOLO") return model_architecture::YOLO;
    if (s == "Custom") return model_architecture::CUSTOM;
    return model_architecture::UNKNOWN;
}

// ========== 模型元数据结构 ==========

// 模型元数据
struct model_metadata {
    // 基本信息
    std::string name;                       // 模型名称
    std::string version;                    // 模型版本
    std::string description;                // 模型描述
    model_architecture architecture = model_architecture::UNKNOWN;  // 架构类型

    // 网络结构
    std::vector<size_t> layer_sizes;        // 层大小
    size_t num_layers = 0;                  // 层数
    size_t num_parameters = 0;              // 参数数量
    size_t num_tensors = 0;                 // 张量数量

    // 输入/输出
    size_t input_size = 0;                  // 输入维度
    size_t output_size = 0;                 // 输出维度
    size_t context_length = 0;              // 上下文长度（LLM）
    size_t embedding_dim = 0;               // 嵌入维度

    // 训练信息
    size_t epochs = 0;                      // 训练轮数
    float learning_rate = 0.0f;             // 学习率
    std::string optimizer;                  // 优化器
    std::string loss_function;              // 损失函数

    // 量化信息
    std::string quantization_type;          // 量化类型
    size_t quantized_size = 0;              // 量化后大小
    size_t original_size = 0;               // 原始大小

    // 文件信息
    std::string file_path;                  // 文件路径
    size_t file_size = 0;                   // 文件大小
    std::string file_format;                // 文件格式
    uint32_t file_version = 0;              // 文件版本

    // 扩展元数据
    metadata_kv custom_metadata;            // 自定义元数据

    // ========== 辅助方法 ==========

    // 获取元数据值
    template<typename T>
    T get_metadata(const std::string& key, const T& default_value = T{}) const {
        auto it = custom_metadata.find(key);
        if (it == custom_metadata.end()) {
            return default_value;
        }

        try {
            return std::get<T>(it->second);
        } catch (const std::bad_variant_access&) {
            return default_value;
        }
    }

    // 设置元数据值
    template<typename T>
    void set_metadata(const std::string& key, const T& value) {
        custom_metadata[key] = value;
    }

    // 检查元数据是否存在
    bool has_metadata(const std::string& key) const {
        return custom_metadata.find(key) != custom_metadata.end();
    }

    // 生成摘要字符串
    std::string summary() const {
        std::ostringstream oss;
        oss << "=== 模型信息 ===\n";
        oss << "名称: " << name << "\n";
        oss << "版本: " << version << "\n";
        oss << "架构: " << architecture_to_string(architecture) << "\n";
        oss << "描述: " << description << "\n";

        oss << "\n网络结构:\n";
        oss << "  层数: " << num_layers << "\n";
        oss << "  参数数量: " << num_parameters << "\n";
        oss << "  张量数量: " << num_tensors << "\n";

        if (!layer_sizes.empty()) {
            oss << "  层大小: ";
            for (size_t i = 0; i < layer_sizes.size(); ++i) {
                if (i > 0) oss << " → ";
                oss << layer_sizes[i];
            }
            oss << "\n";
        }

        if (input_size > 0 || output_size > 0) {
            oss << "  输入维度: " << input_size << "\n";
            oss << "  输出维度: " << output_size << "\n";
        }

        if (context_length > 0) {
            oss << "  上下文长度: " << context_length << "\n";
            oss << "  嵌入维度: " << embedding_dim << "\n";
        }

        if (!quantization_type.empty()) {
            oss << "\n量化信息:\n";
            oss << "  类型: " << quantization_type << "\n";
            oss << "  量化后大小: " << quantized_size << " 字节\n";
            oss << "  原始大小: " << original_size << " 字节\n";
            if (original_size > 0) {
                float ratio = static_cast<float>(quantized_size) / original_size * 100.0f;
                oss << "  压缩率: " << ratio << "%\n";
            }
        }

        if (!file_path.empty()) {
            oss << "\n文件信息:\n";
            oss << "  路径: " << file_path << "\n";
            oss << "  格式: " << file_format << "\n";
            oss << "  大小: " << file_size << " 字节\n";
            oss << "  版本: v" << file_version << "\n";
        }

        return oss.str();
    }
};

// ========== 模型元数据构建器 ==========

class model_metadata_builder {
public:
    model_metadata_builder& set_name(const std::string& name) {
        m_metadata.name = name;
        return *this;
    }

    model_metadata_builder& set_version(const std::string& version) {
        m_metadata.version = version;
        return *this;
    }

    model_metadata_builder& set_description(const std::string& desc) {
        m_metadata.description = desc;
        return *this;
    }

    model_metadata_builder& set_architecture(model_architecture arch) {
        m_metadata.architecture = arch;
        return *this;
    }

    model_metadata_builder& set_layer_sizes(const std::vector<size_t>& sizes) {
        m_metadata.layer_sizes = sizes;
        m_metadata.num_layers = sizes.size();
        return *this;
    }

    model_metadata_builder& set_num_parameters(size_t n) {
        m_metadata.num_parameters = n;
        return *this;
    }

    model_metadata_builder& set_input_output(size_t input, size_t output) {
        m_metadata.input_size = input;
        m_metadata.output_size = output;
        return *this;
    }

    model_metadata_builder& set_context(size_t context_len, size_t embed_dim) {
        m_metadata.context_length = context_len;
        m_metadata.embedding_dim = embed_dim;
        return *this;
    }

    model_metadata_builder& set_quantization(const std::string& type,
                                            size_t quantized, size_t original) {
        m_metadata.quantization_type = type;
        m_metadata.quantized_size = quantized;
        m_metadata.original_size = original;
        return *this;
    }

    model_metadata_builder& set_file(const std::string& path,
                                    const std::string& format,
                                    size_t size,
                                    uint32_t version) {
        m_metadata.file_path = path;
        m_metadata.file_format = format;
        m_metadata.file_size = size;
        m_metadata.file_version = version;
        return *this;
    }

    template<typename T>
    model_metadata_builder& set_custom(const std::string& key, const T& value) {
        m_metadata.set_metadata(key, value);
        return *this;
    }

    model_metadata build() const {
        return m_metadata;
    }

private:
    model_metadata m_metadata;
};

} // namespace core
} // namespace network
} // namespace AI
