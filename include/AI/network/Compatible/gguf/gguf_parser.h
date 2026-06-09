// gguf_parser.h - GGUF 二进制格式解析器
// 解析 GGUF（GGML Universal Format）模型文件头、元数据和张量信息
//
// GGUF 格式规范：
// - 魔数: "GGUF" (0x46554747)
// - 版本: uint32_t
// - 张量数: uint64_t
// - 元数据 KV 对数量: uint64_t
// - 元数据 KV 对序列
// - 张量信息序列
// - 填充对齐
// - 张量数据（按张量信息中的偏移量访问）
//
// 遵循 llama.cpp GGUF 规范实现
//
// 注意：此文件已重构，使用核心层组件（tensor.h, model_metadata.h, binary_parser.h）

#pragma once

#include "../../core/tensor.h"
#include "../../core/model_metadata.h"
#include "../../core/binary_parser.h"
#include "gguf_quant.h"

#include <vector>
#include <string>
#include <map>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <memory>
#include <functional>

namespace AI {
namespace network {
namespace compatible {
namespace gguf {

// ========== GGUF 特定类型 ==========

// GGUF 元数据值类型枚举（GGUF 格式特有）
enum class gguf_metadata_value_type : uint32_t {
    UINT8   = 0,
    INT8    = 1,
    UINT16  = 2,
    INT16   = 3,
    UINT32  = 4,
    INT32   = 5,
    FLOAT32 = 6,
    BOOL    = 7,
    STRING  = 8,
    ARRAY   = 9,
    UINT64  = 10,
    INT64   = 11,
    FLOAT64 = 12,
};

// GGUF 元数据值（GGUF 格式特有）
struct gguf_metadata_value {
    gguf_metadata_value_type type = gguf_metadata_value_type::UINT8;

    // 标量值
    uint64_t  val_uint64  = 0;
    int64_t   val_int64   = 0;
    double    val_float64 = 0.0;
    bool      val_bool    = false;

    // 字符串
    std::string val_string;

    // 数组
    std::vector<gguf_metadata_value> val_array;

    // 便捷访问
    uint8_t  as_uint8()  const { return static_cast<uint8_t>(val_uint64); }
    int8_t   as_int8()   const { return static_cast<int8_t>(val_int64); }
    uint16_t as_uint16() const { return static_cast<uint16_t>(val_uint64); }
    int16_t  as_int16()  const { return static_cast<int16_t>(val_int64); }
    uint32_t as_uint32() const { return static_cast<uint32_t>(val_uint64); }
    int32_t  as_int32()  const { return static_cast<int32_t>(val_int64); }
    float    as_float32()const { return static_cast<float>(val_float64); }
    double   as_float64()const { return val_float64; }
    bool     as_bool()   const { return val_bool; }
    const std::string& as_string() const { return val_string; }
};

// ========== 张量信息（向后兼容） ==========

// GGUF 张量信息结构（向后兼容，映射到核心层）
struct gguf_tensor_info {
    std::string name;           // 张量名称
    uint32_t    n_dims = 0;     // 维度数
    std::vector<uint64_t> dims; // 各维度大小
    ggml_type   type = ggml_type::F32; // 量化类型
    uint64_t    offset = 0;     // 张量数据在文件中的偏移量

    // 计算元素总数
    uint64_t nelements() const {
        if (dims.empty()) return 0;
        uint64_t n = 1;
        for (auto d : dims) n *= d;
        return n;
    }

    // 计算数据大小（字节）
    uint64_t data_size() const {
        return quantized_size(type, nelements());
    }

    // 转换为核心层 tensor_info
    core::tensor_info to_core_tensor_info() const {
        core::tensor_info info;
        info.name = name;
        info.dtype = type;
        info.offset = offset;
        info.location = core::tensor_location::CPU;

        // 转换维度
        for (auto d : dims) {
            info.shape.dims.push_back(static_cast<size_t>(d));
        }

        return info;
    }
};

// ========== GGUF 文件头 ==========

#pragma pack(push, 1)
struct gguf_header {
    uint32_t magic;        // "GGUF"
    uint32_t version;      // 版本号
    uint64_t tensor_count; // 张量数量
    uint64_t metadata_kv_count; // 元数据 KV 对数量
};
#pragma pack(pop)

// ========== GGUF 解析器 ==========

class gguf_parser {
public:
    gguf_parser() = default;

    // 解析 GGUF 文件
    // path: 文件路径
    // 返回: 成功与否
    bool parse(const std::string& path) {
        // 关闭之前的文件
        close();

        m_file.open(path, std::ios::binary);
        if (!m_file.is_open()) {
            m_error = "无法打开文件: " + path;
            return false;
        }

        // 读取文件头
        gguf_header header;
        if (!read_exact(&header, sizeof(header))) {
            m_error = "读取文件头失败";
            return false;
        }

        // 验证魔数 "GGUF"
        if (header.magic != 0x46554747) {
            m_error = "无效的 GGUF 魔数 (expected 0x46554747)";
            return false;
        }

        m_version       = header.version;
        m_tensor_count  = header.tensor_count;
        m_metadata_kv_count = header.metadata_kv_count;

        // 读取元数据 KV 对
        for (uint64_t i = 0; i < m_metadata_kv_count; ++i) {
            auto kv = read_metadata_kv();
            if (kv.first.empty()) {
                m_error = "读取元数据 KV 对失败 at index " + std::to_string(i);
                return false;
            }
            m_metadata[kv.first] = std::move(kv.second);
        }

        // 读取张量信息
        m_tensors.resize(m_tensor_count);
        for (uint64_t i = 0; i < m_tensor_count; ++i) {
            if (!read_tensor_info(m_tensors[i])) {
                m_error = "读取张量信息失败 at index " + std::to_string(i);
                return false;
            }
        }

        // 记录张量数据起始偏移（当前文件位置）
        m_data_start = m_file.tellg();

        return true;
    }

    // 关闭解析器
    void close() {
        if (m_file.is_open()) {
            m_file.close();
        }
        m_metadata.clear();
        m_tensors.clear();
        m_version = 0;
        m_tensor_count = 0;
        m_metadata_kv_count = 0;
        m_data_start = 0;
        m_error.clear();
    }

    // ========== 数据访问 ==========

    // 获取版本号
    uint32_t version() const { return m_version; }

    // 获取张量数量
    uint64_t tensor_count() const { return m_tensor_count; }

    // 获取元数据（按名称）
    const gguf_metadata_value* metadata(const std::string& key) const {
        auto it = m_metadata.find(key);
        return it != m_metadata.end() ? &it->second : nullptr;
    }

    // 获取所有元数据
    const std::map<std::string, gguf_metadata_value>& all_metadata() const {
        return m_metadata;
    }

    // 获取所有张量信息
    const std::vector<gguf_tensor_info>& tensors() const { return m_tensors; }

    // 按名称查找张量
    const gguf_tensor_info* find_tensor(const std::string& name) const {
        for (const auto& t : m_tensors) {
            if (t.name == name) return &t;
        }
        return nullptr;
    }

    // 读取张量数据到缓冲区
    // tensor: 张量信息
    // output: 输出的反量化 F32 数据
    bool load_tensor_data(const gguf_tensor_info& tensor,
                          std::vector<float>& output) {
        size_t data_size = static_cast<size_t>(tensor.data_size());
        std::vector<uint8_t> raw(data_size);

        if (!read_at(tensor.offset + m_data_start, raw.data(), data_size)) {
            m_error = "读取张量数据失败: " + tensor.name;
            return false;
        }

        // 反量化到 F32
        dequantize(raw.data(), tensor.type,
                   static_cast<size_t>(tensor.nelements()), output);
        return true;
    }

    // 读取指定张量的原始数据（保持量化格式）
    bool load_tensor_raw(const gguf_tensor_info& tensor,
                         std::vector<uint8_t>& output) {
        size_t data_size = static_cast<size_t>(tensor.data_size());
        output.resize(data_size);

        if (!read_at(tensor.offset + m_data_start,
                     output.data(), data_size)) {
            m_error = "读取张量原始数据失败: " + tensor.name;
            return false;
        }
        return true;
    }

    // 获取错误信息
    const std::string& error() const { return m_error; }

    // 检查是否已解析
    bool is_loaded() const { return m_file.is_open(); }

    // 获取模型摘要字符串
    std::string summary() const {
        std::ostringstream oss;
        oss << "GGUF 模型信息:\n";
        oss << "  版本: v" << m_version << "\n";
        oss << "  张量数: " << m_tensor_count << "\n";
        oss << "  元数据项: " << m_metadata_kv_count << "\n";

        // 常用元数据
        auto* name = metadata("general.name");
        if (name) oss << "  名称: " << name->as_string() << "\n";

        auto* desc = metadata("general.description");
        if (desc) oss << "  描述: " << desc->as_string() << "\n";

        auto* arch = metadata("general.architecture");
        if (arch) oss << "  架构: " << arch->as_string() << "\n";

        auto* ftype = metadata("general.file_type");
        if (ftype) oss << "  文件类型: " << ftype->as_int32() << "\n";

        // 张量列表
        oss << "\n  张量列表:\n";
        for (const auto& t : m_tensors) {
            oss << "    - " << t.name
                << " [" << ggml_type_name(t.type) << "]"
                << " (";
            for (size_t i = 0; i < t.dims.size(); ++i) {
                if (i > 0) oss << "x";
                oss << t.dims[i];
            }
            oss << ")\n";
        }

        return oss.str();
    }

private:
    // ========== 底层读取 ==========

    // 从文件读取精确字节数
    bool read_exact(void* buf, size_t size) {
        return static_cast<bool>(m_file.read(static_cast<char*>(buf), size));
    }

    // 从文件指定偏移读取
    bool read_at(int64_t offset, void* buf, size_t size) {
        auto orig = m_file.tellg();
        m_file.seekg(offset, std::ios::beg);
        bool ok = read_exact(buf, size);
        m_file.seekg(orig);
        return ok;
    }

    // 读取字符串（GGUF 格式：uint64_t 长度 + UTF-8 数据）
    std::string read_string() {
        uint64_t len;
        if (!read_exact(&len, sizeof(len))) return "";
        std::string s(len, '\0');
        if (len > 0 && !read_exact(&s[0], len)) return "";
        return s;
    }

    // 读取元数据值
    gguf_metadata_value read_metadata_value(gguf_metadata_value_type type) {
        gguf_metadata_value val;
        val.type = type;

        switch (type) {
            case gguf_metadata_value_type::UINT8: {
                uint8_t v;
                if (read_exact(&v, sizeof(v))) val.val_uint64 = v;
                break;
            }
            case gguf_metadata_value_type::INT8: {
                int8_t v;
                if (read_exact(&v, sizeof(v))) val.val_int64 = v;
                break;
            }
            case gguf_metadata_value_type::UINT16: {
                uint16_t v;
                if (read_exact(&v, sizeof(v))) val.val_uint64 = v;
                break;
            }
            case gguf_metadata_value_type::INT16: {
                int16_t v;
                if (read_exact(&v, sizeof(v))) val.val_int64 = v;
                break;
            }
            case gguf_metadata_value_type::UINT32: {
                uint32_t v;
                if (read_exact(&v, sizeof(v))) val.val_uint64 = v;
                break;
            }
            case gguf_metadata_value_type::INT32: {
                int32_t v;
                if (read_exact(&v, sizeof(v))) val.val_int64 = v;
                break;
            }
            case gguf_metadata_value_type::FLOAT32: {
                float v;
                if (read_exact(&v, sizeof(v))) val.val_float64 = v;
                break;
            }
            case gguf_metadata_value_type::BOOL: {
                uint8_t v;
                if (read_exact(&v, sizeof(v))) val.val_bool = (v != 0);
                break;
            }
            case gguf_metadata_value_type::STRING: {
                val.val_string = read_string();
                break;
            }
            case gguf_metadata_value_type::ARRAY: {
                uint32_t elem_type_raw;
                if (!read_exact(&elem_type_raw, sizeof(elem_type_raw))) break;
                auto elem_type = static_cast<gguf_metadata_value_type>(elem_type_raw);

                uint64_t len;
                if (!read_exact(&len, sizeof(len))) break;

                for (uint64_t i = 0; i < len; ++i) {
                    val.val_array.push_back(read_metadata_value(elem_type));
                }
                break;
            }
            case gguf_metadata_value_type::UINT64: {
                if (read_exact(&val.val_uint64, sizeof(val.val_uint64))) break;
                break;
            }
            case gguf_metadata_value_type::INT64: {
                if (read_exact(&val.val_int64, sizeof(val.val_int64))) break;
                break;
            }
            case gguf_metadata_value_type::FLOAT64: {
                if (read_exact(&val.val_float64, sizeof(val.val_float64))) break;
                break;
            }
        }

        return val;
    }

    // 读取一个元数据 KV 对
    std::pair<std::string, gguf_metadata_value> read_metadata_kv() {
        std::string key = read_string();
        if (key.empty()) return {};

        uint32_t type_raw;
        if (!read_exact(&type_raw, sizeof(type_raw))) return {};
        auto type = static_cast<gguf_metadata_value_type>(type_raw);

        auto value = read_metadata_value(type);
        return {key, std::move(value)};
    }

    // 读取一个张量信息
    bool read_tensor_info(gguf_tensor_info& info) {
        // 张量名称
        info.name = read_string();
        if (info.name.empty()) return false;

        // 维度数
        uint32_t n_dims;
        if (!read_exact(&n_dims, sizeof(n_dims))) return false;
        info.n_dims = n_dims;

        // 量化类型
        uint32_t type_raw;
        if (!read_exact(&type_raw, sizeof(type_raw))) return false;
        info.type = static_cast<ggml_type>(type_raw);

        // 各维度大小（按降序读取：最快变化的维度最后）
        info.dims.resize(n_dims);
        for (uint32_t i = 0; i < n_dims; ++i) {
            if (!read_exact(&info.dims[i], sizeof(uint64_t))) return false;
        }

        // 数据偏移量（相对于张量数据起始位置）
        if (!read_exact(&info.offset, sizeof(uint64_t))) return false;

        return true;
    }

    std::ifstream m_file;
    uint32_t  m_version = 0;
    uint64_t  m_tensor_count = 0;
    uint64_t  m_metadata_kv_count = 0;
    int64_t   m_data_start = 0;
    std::string m_error;

    std::map<std::string, gguf_metadata_value> m_metadata;
    std::vector<gguf_tensor_info> m_tensors;
};

} // namespace gguf
} // namespace compatible
} // namespace network
} // namespace AI