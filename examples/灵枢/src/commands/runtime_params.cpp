/**
 * @file runtime_params.cpp
 * @brief 运行参数键面、全局配置读取、每模型固定内参与 --set 合理性校验
 *
 * 复用 lingshu_config 的键白名单与 JSON 解析，复用 model_inventory 的
 * .gguf 文件判定；元数据读取按 gguf_parser.h 的键名与类型规则等值实现
 * （该文件传递包含的核心头存在既有编译错误，见下方说明）。
 * 固定内参只在读到 gguf 元数据时才给出上限，缺键或文件缺失时给出缺省
 * 并标记来源，校验时对缺键项跳过，不阻塞 --set。
 */

#include "commands/runtime_params.h"

#include <cstdlib>
#include <fstream>
#include <sstream>

// 固定内参直接复用 gguf_parser.h 的元数据读取逻辑：该头的 parse() 与
// read_metadata_value/read_metadata_kv（gguf_parser.h:347-437）自洽且只依赖
// std::ifstream。但 gguf_parser.h 顶部传递包含 core/tensor.h 与
// core/binary_parser.h，二者存在既有编译错误（network_error::invalid_operation
// 未定义、tell() const 调用非 const tellg），在任何 TU 包含该头都会失败。
// 基线快照含用户并行改动，禁止改动这些核心头。故按方案允许的降级口径，
// 在此以逐字节等价的元数据 reader 复刻 gguf_parser.h 的读取规则，
// 键名/类型/字节序/存储字段全部与 gguf_parser.h 保持一致。
#include "commands/model_inventory.h"
#include "config/lingshu_config.h"
#include "config/path_text.h"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头

namespace fs = std::filesystem;

namespace lingshu {
namespace {

// ===== 与 gguf_parser.h 等价的最小 GGUF 元数据 reader（仅读元数据区）=====
// 键名、类型枚举、字节序与存储字段全部复刻 gguf_parser.h:43-86 与
// gguf_parser.h:347-437，读到的 ctx/层数上限与 gguf_parser 完全一致。
enum class GgufValueType : uint32_t {
    UINT8 = 0, INT8 = 1, UINT16 = 2, INT16 = 3, UINT32 = 4, INT32 = 5,
    FLOAT32 = 6, BOOL = 7, STRING = 8, ARRAY = 9, UINT64 = 10, INT64 = 11,
    FLOAT64 = 12,
};

struct GgufValue {
    GgufValueType type = GgufValueType::UINT8;
    uint64_t val_uint64 = 0;
    int64_t val_int64 = 0;
    double val_float64 = 0.0;
    bool val_bool = false;
    std::string val_string;
    std::vector<GgufValue> val_array;
};

class GgufMetadataReader {
public:
    bool parse(const std::string& path, std::string& error) {
        m_file.open(path, std::ios::binary);
        if (!m_file.is_open()) {
            error = "无法打开文件: " + path;
            return false;
        }
        uint32_t magic = 0;
        uint32_t version = 0;
        uint64_t tensor_count = 0;
        uint64_t metadata_kv_count = 0;
        // gguf_header（gguf_parser.h:131-137）为 4+4+8+8=24 字节紧凑布局
        if (!read_exact(&magic, sizeof(magic)) || !read_exact(&version, sizeof(version)) ||
            !read_exact(&tensor_count, sizeof(tensor_count)) ||
            !read_exact(&metadata_kv_count, sizeof(metadata_kv_count))) {
            error = "读取文件头失败";
            return false;
        }
        if (magic != 0x46554747) {
            error = "无效的 GGUF 魔数 (expected 0x46554747)";
            return false;
        }
        (void)version;
        (void)tensor_count;
        for (uint64_t i = 0; i < metadata_kv_count; ++i) {
            std::string key = read_string();
            if (key.empty()) {
                error = "读取元数据 KV 对失败 at index " + std::to_string(i);
                return false;
            }
            uint32_t type_raw = 0;
            if (!read_exact(&type_raw, sizeof(type_raw))) {
                error = "读取元数据 KV 对失败 at index " + std::to_string(i);
                return false;
            }
            GgufValue value = read_metadata_value(static_cast<GgufValueType>(type_raw));
            m_metadata[std::move(key)] = std::move(value);
        }
        return true;
    }

    const GgufValue* metadata(const std::string& key) const {
        const auto it = m_metadata.find(key);
        return it != m_metadata.end() ? &it->second : nullptr;
    }

private:
    bool read_exact(void* buf, std::size_t size) {
        return static_cast<bool>(m_file.read(static_cast<char*>(buf),
                                             static_cast<std::streamsize>(size)));
    }

    std::string read_string() {
        uint64_t len = 0;
        if (!read_exact(&len, sizeof(len))) {
            return std::string();
        }
        // 损坏文件防护：异常长度一律按读取失败处理（合法 gguf 不会触发）
        if (len > (64ULL << 20)) {
            return std::string();
        }
        std::string text(static_cast<std::size_t>(len), '\0');
        if (len > 0 && !read_exact(&text[0], static_cast<std::size_t>(len))) {
            return std::string();
        }
        return text;
    }

    GgufValue read_metadata_value(GgufValueType type) {
        GgufValue val;
        val.type = type;
        switch (type) {
            case GgufValueType::UINT8: {
                uint8_t v = 0;
                if (read_exact(&v, sizeof(v))) val.val_uint64 = v;
                break;
            }
            case GgufValueType::INT8: {
                int8_t v = 0;
                if (read_exact(&v, sizeof(v))) val.val_int64 = v;
                break;
            }
            case GgufValueType::UINT16: {
                uint16_t v = 0;
                if (read_exact(&v, sizeof(v))) val.val_uint64 = v;
                break;
            }
            case GgufValueType::INT16: {
                int16_t v = 0;
                if (read_exact(&v, sizeof(v))) val.val_int64 = v;
                break;
            }
            case GgufValueType::UINT32: {
                uint32_t v = 0;
                if (read_exact(&v, sizeof(v))) val.val_uint64 = v;
                break;
            }
            case GgufValueType::INT32: {
                int32_t v = 0;
                if (read_exact(&v, sizeof(v))) val.val_int64 = v;
                break;
            }
            case GgufValueType::FLOAT32: {
                float v = 0.0f;
                if (read_exact(&v, sizeof(v))) val.val_float64 = v;
                break;
            }
            case GgufValueType::BOOL: {
                uint8_t v = 0;
                if (read_exact(&v, sizeof(v))) val.val_bool = (v != 0);
                break;
            }
            case GgufValueType::STRING: {
                val.val_string = read_string();
                break;
            }
            case GgufValueType::ARRAY: {
                uint32_t elem_type_raw = 0;
                if (!read_exact(&elem_type_raw, sizeof(elem_type_raw))) break;
                uint64_t len = 0;
                if (!read_exact(&len, sizeof(len))) break;
                if (len > (1ULL << 24)) break;
                for (uint64_t i = 0; i < len; ++i) {
                    val.val_array.push_back(
                        read_metadata_value(static_cast<GgufValueType>(elem_type_raw)));
                }
                break;
            }
            case GgufValueType::UINT64: {
                read_exact(&val.val_uint64, sizeof(val.val_uint64));
                break;
            }
            case GgufValueType::INT64: {
                read_exact(&val.val_int64, sizeof(val.val_int64));
                break;
            }
            case GgufValueType::FLOAT64: {
                read_exact(&val.val_float64, sizeof(val.val_float64));
                break;
            }
        }
        return val;
    }

    std::ifstream m_file;
    std::map<std::string, GgufValue> m_metadata;
};


/// 全局运行参数键 -> 内置缺省（数值字符串，0/1 表达开关）
const std::map<std::string, std::string>& defaults_map() {
    static const std::map<std::string, std::string> defaults = {
        {"context_length", "4096"},
        {"gpu_layers", "-1"},
        {"thread_count", "4"},
        {"n_batch", "512"},
        {"mlock", "0"},
        {"offload_kv_to_gpu", "1"},
        {"flash_attn", "0"},
        {"kv_cache_type", "f16"},
        {"cil_max_history", "8"},
    };
    return defaults;
}

/// JSON 文本解析（失败返回 null 值，不抛出；与 config 侧同一 C10 口径）
parser::json::json_value parse_json_or_null(const std::string& text) {
    try {
        return parser::json::json_value::parse(text);
    } catch (...) {
        return parser::json::json_value();
    }
}

/// GGUF 元数据转整数：优先 int64，再 uint64，最后 float64（限 int 范围，正数才收）
bool metadata_int(const GgufMetadataReader& parser,
                  const std::string& key, int& out) {
    const GgufValue* value = parser.metadata(key);
    if (value == nullptr) {
        return false;
    }
    using gguf_value_type = GgufValueType;
    long long number = 0;
    bool ok = true;
    switch (value->type) {
        case gguf_value_type::UINT8:
        case gguf_value_type::UINT16:
        case gguf_value_type::UINT32:
        case gguf_value_type::UINT64:
            if (value->val_uint64 > static_cast<uint64_t>(2147483647LL)) {
                ok = false;
            } else {
                number = static_cast<long long>(value->val_uint64);
            }
            break;
        case gguf_value_type::INT8:
        case gguf_value_type::INT16:
        case gguf_value_type::INT32:
        case gguf_value_type::INT64:
            number = value->val_int64;
            break;
        case gguf_value_type::FLOAT32:
        case gguf_value_type::FLOAT64:
            if (value->val_float64 < 1.0 || value->val_float64 > 2147483647.0) {
                ok = false;
            } else {
                number = static_cast<long long>(value->val_float64);
            }
            break;
        default:
            ok = false;
            break;
    }
    if (!ok || number <= 0 || number > 2147483647LL) {
        return false;
    }
    out = static_cast<int>(number);
    return true;
}

/// GGUF 元数据转字符串（仅 string 类型接受，且非空）
bool metadata_string(const GgufMetadataReader& parser,
                     const std::string& key, std::string& out) {
    const GgufValue* value = parser.metadata(key);
    if (value == nullptr ||
        value->type != GgufValueType::STRING) {
        return false;
    }
    out = value->val_string;
    return !out.empty();
}

/// 整数形态校验：只接受纯整数字符串（无前后空白或尾随字符）
bool parse_int_value(const std::string& text, int& out) {
    if (text.empty()) {
        return false;
    }
    std::size_t pos = 0;
    try {
        const long long value = std::stoll(text, &pos, 10);
        if (pos != text.size() || value < -2147483648LL || value > 2147483647LL) {
            return false;
        }
        out = static_cast<int>(value);
        return true;
    } catch (...) {
        return false;
    }
}

/// 在目录内找第一个 .gguf 文件（大小写不敏感，复用 model_inventory 判定）
std::string first_gguf_file(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || ec) {
        return std::string();
    }
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) {
            break;
        }
        std::error_code type_ec;
        if (entry.is_regular_file(type_ec) && !type_ec) {
            names.push_back(to_utf8(entry.path().filename()));
        }
    }
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        if (is_model_file_name(name)) {
            return name;
        }
    }
    return std::string();
}

} // namespace

const std::map<std::string, std::string>& runtime_param_defaults() {
    return defaults_map();
}

bool is_runtime_param_key(const std::string& key) {
    return defaults_map().find(key) != defaults_map().end();
}

std::map<std::string, std::string> load_runtime_params(
    const fs::path& exe_dir, std::vector<std::string>& warnings) {
    std::map<std::string, std::string> result = defaults_map();
    const fs::path path = config_file_path(exe_dir);
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) {
        return result;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        warnings.emplace_back("运行参数读取：config.json 打开失败，使用内置缺省");
        return result;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const parser::json::json_value root = parse_json_or_null(ss.str());
    if (!root.is_object()) {
        warnings.emplace_back("运行参数读取：config.json 解析失败，使用内置缺省");
        return result;
    }
    for (const auto& entry : defaults_map()) {
        const auto& value = root[entry.first];
        if (value.is_null()) {
            continue;
        }
        if (entry.first == "kv_cache_type") {
            if (value.is_string()) {
                result[entry.first] = value.as_string();
            } else {
                warnings.emplace_back("运行参数字段 " + entry.first + " 类型错误，使用内置缺省");
            }
        } else if (value.is_number() || value.is_string()) {
            const std::string text = value.is_string() ? value.as_string()
                                                       : std::to_string(value.as_int());
            int dummy = 0;
            if (parse_int_value(text, dummy)) {
                result[entry.first] = text;
            } else {
                warnings.emplace_back("运行参数字段 " + entry.first + " 数值非法，使用内置缺省");
            }
        } else {
            warnings.emplace_back("运行参数字段 " + entry.first + " 类型错误，使用内置缺省");
        }
    }
    return result;
}

ModelFixedParams inspect_model_fixed_params_in_dir(const std::string& model_name,
                                                    const fs::path& model_dir) {
    ModelFixedParams fixed;
    fixed.model = model_name;
    fixed.source = "not_found";

    const std::string gguf_name = first_gguf_file(model_dir);
    if (gguf_name.empty()) {
        fixed.note = "未找到 gguf 文件，ctx 与层数上限校验跳过";
        return fixed;
    }
    fixed.gguf = gguf_name;
    const fs::path gguf_path = model_dir / path_from_utf8(gguf_name);

    GgufMetadataReader parser;
    std::string parse_error;
    if (!parser.parse(to_utf8(gguf_path), parse_error)) {
        fixed.source = "not_found";
        fixed.note = "gguf 解析失败（" + parse_error + "），ctx 与层数上限校验跳过";
        return fixed;
    }
    fixed.source = "gguf";

    std::string arch;
    if (metadata_string(parser, "general.architecture", arch)) {
        const std::string ctx_key = arch + ".context_length";
        const std::string ctx_alt = arch + ".max_position_embeddings";
        const std::string layers_key = arch + ".block_count";
        const std::string layers_alt = arch + ".num_hidden_layers";
        if (!metadata_int(parser, ctx_key, fixed.max_context_length) &&
            !metadata_int(parser, ctx_alt, fixed.max_context_length)) {
            fixed.note = "gguf 缺 context_length 元数据，ctx 上限校验跳过";
        }
        if (!metadata_int(parser, layers_key, fixed.total_layers) &&
            !metadata_int(parser, layers_alt, fixed.total_layers)) {
            if (!fixed.note.empty()) {
                fixed.note += "；";
            }
            fixed.note += "gguf 缺 block_count 元数据，层数上限校验跳过";
        }
    } else {
        fixed.note = "gguf 缺 general.architecture 元数据，ctx 与层数上限校验跳过";
    }
    return fixed;
}

bool validate_runtime_params(
    const std::vector<std::pair<std::string, std::string>>& kvs,
    const ModelFixedParams& fixed, std::string& error) {
    for (const auto& kv : kvs) {
        if (kv.first != "context_length" && kv.first != "gpu_layers") {
            continue;
        }
        int value = 0;
        if (!parse_int_value(kv.second, value)) {
            continue;  // 形态问题交给 config 层拒绝，固定内参只管合理性
        }
        if (kv.first == "context_length" && fixed.max_context_length > 0 &&
            value > fixed.max_context_length) {
            error = "context_length " + kv.second + " 超过模型训练上限 " +
                    std::to_string(fixed.max_context_length);
            return false;
        }
        if (kv.first == "gpu_layers" && fixed.total_layers > 0 &&
            value > fixed.total_layers) {
            error = "gpu_layers " + kv.second + " 超过模型总层数 " +
                    std::to_string(fixed.total_layers);
            return false;
        }
    }
    error.clear();
    return true;
}

} // namespace lingshu
