/**
 * @file model_config.cpp
 * @brief 每模型运行参数分目录读写实现（路径拼装 / 缺失回默认 / 建目录合并原子写）
 *
 * 目录键规则与 model_scope/model_scope_client.cpp 的 model_dir_name 等值实现
 * （两级展开两级、裸名单级、空段与点点段判非法），因此与 resolve_model_dir
 * 的模型名口径对齐；两处规则若改动必须同步。参数根固定多套一层 model
 * （用户裁定：config/model/<发布者>/<模型>/）。
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 * UTF-8 路径纪律（gateway_config / lingshu_config 同坑）：文本读写走 fstream
 * 的 fs::path 重载，路径值经 path_text.h 转换，绝不用 path::string()。
 */

#include "config/model_config.h"

#include <fstream>
#include <sstream>
#include <string>

#include "commands/runtime_params.h"
#include "config/lingshu_config.h"
#include "config/path_text.h"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头

namespace fs = std::filesystem;

namespace lingshu {
namespace {

/// config 子目录名（与 exe 旁 config.json 同级的容器）
const char* const kConfigDirName = "config";
/// 模型参数根（用户裁定多套一层 model，与 config.json 分层隔离）
const char* const kModelDirName = "model";
/// 每模型参数文件名
const char* const kParamsFileName = "params.json";
/// 与参数文件同目录的说明文件名（内容回写由后续任务负责）
const char* const kReadmeFileName = "README.md";

/// 11 键内置默认：9 个运行参数键 + 2 个预算键（0 = 不设限）
/// 预算默认不进 runtime_param_defaults()，后者仍保持 9 键（键面语义分工见 config.md）
const std::map<std::string, std::string>& model_param_defaults() {
    static const std::map<std::string, std::string> defaults = [] {
        std::map<std::string, std::string> merged = runtime_param_defaults();
        for (const std::string& key : budget_config_keys()) {
            merged[key] = "0";
        }
        return merged;
    }();
    return defaults;
}

/// 解析 JSON 文本（失败返回 null 值，不抛出；与 config / runtime 侧同一 C10 口径）
parser::json::json_value parse_json_or_null(const std::string& text) {
    try {
        return parser::json::json_value::parse(text);
    } catch (...) {
        return parser::json::json_value();
    }
}

/// 整数形态校验：只接受纯整数字符串（与 runtime_params.cpp 的口径一致）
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

/// 预算键读取侧解析：非负整数（kv 允许 > 2GiB，必须走 long long）；
/// 越界回默认由调用方记告警
bool parse_budget_value(const std::string& key, const std::string& text,
                        long long& out) {
    if (text.empty()) {
        return false;
    }
    std::size_t pos = 0;
    try {
        const long long value = std::stoll(text, &pos, 10);
        if (pos != text.size() || value < 0) {
            return false;
        }
        if (key == "context_budget_tokens" && value > 1048576LL) {
            return false;
        }
        out = value;
        return true;
    } catch (...) {
        return false;
    }
}

/// 键值转 JSON（运行参数数值键存 int；预算键存 double 避免 3 GiB 被 int 截断；
/// kv_cache_type 存字符串）。入参已过 validate_config_value
parser::json::json_value key_value_json(const std::string& key,
                                        const std::string& text) {
    if (key == "kv_cache_type") {
        return parser::json::json_value(text);
    }
    if (is_budget_config_key(key)) {
        return parser::json::json_value(static_cast<double>(std::stoll(text)));
    }
    return parser::json::json_value(std::stoi(text));
}

/// 键面错误文案用（11 个模型参数键，顿号连接）
std::string model_keys_text() {
    std::string text;
    for (const auto& entry : model_param_defaults()) {
        if (!text.empty()) {
            text += "、";
        }
        text += entry.first;
    }
    return text;
}

} // namespace

std::string model_params_relative_dir(const std::string& model_name) {
    if (model_name.empty()) {
        return std::string();
    }
    const std::size_t slash = model_name.find('/');
    if (slash == std::string::npos) {
        // 裸名（单段）：点点段会逃出参数目录，判非法
        if (model_name == "." || model_name == "..") {
            return std::string();
        }
        return model_name;
    }
    const std::string owner = model_name.substr(0, slash);
    const std::string name = model_name.substr(slash + 1);
    if (owner.empty() || name.empty() || owner == "." || owner == ".." ||
        name == "." || name == ".." || name.find('/') != std::string::npos) {
        return std::string();
    }
    return model_name;
}

fs::path model_params_dir(const fs::path& exe_dir, const std::string& model_name) {
    const std::string rel = model_params_relative_dir(model_name);
    if (rel.empty()) {
        return fs::path();
    }
    const fs::path rel_path = path_from_utf8(rel);
    if (rel_path.empty()) {
        return fs::path();
    }
    return exe_dir / path_from_utf8(kConfigDirName) /
           path_from_utf8(kModelDirName) / rel_path;
}

fs::path model_params_file(const fs::path& exe_dir, const std::string& model_name) {
    const fs::path dir = model_params_dir(exe_dir, model_name);
    if (dir.empty()) {
        return fs::path();
    }
    return dir / path_from_utf8(kParamsFileName);
}

fs::path model_readme_file(const fs::path& exe_dir, const std::string& model_name) {
    const fs::path dir = model_params_dir(exe_dir, model_name);
    if (dir.empty()) {
        return fs::path();
    }
    return dir / path_from_utf8(kReadmeFileName);
}

bool is_model_param_key(const std::string& key) {
    return is_runtime_param_key(key) || is_budget_config_key(key);
}

std::map<std::string, std::string> load_model_params(const fs::path& exe_dir,
                                                     const std::string& model_name,
                                                     std::vector<std::string>& warnings) {
    // 内置默认即键面全集（9 运行参数 + 2 预算）
    std::map<std::string, std::string> result = model_param_defaults();

    const fs::path path = model_params_file(exe_dir, model_name);
    if (path.empty()) {
        // 无模型上下文（空名或畸形名）：给默认值，由调用方注明来源
        return result;
    }
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) {
        // 目录或 params.json 缺失：读侧只读不写，绝不生成文件
        return result;
    }

    std::string text;
    std::string read_error;
    if (!read_text_file(path, text, read_error)) {
        warnings.emplace_back("params.json 读取失败（" + read_error + "），使用内置缺省");
        return result;
    }
    const parser::json::json_value root = parse_json_or_null(text);
    if (root.is_null() || !root.is_object()) {
        warnings.emplace_back("params.json 解析失败（非法 JSON 或根非对象），使用内置缺省");
        return result;
    }

    for (const auto& entry : model_param_defaults()) {
        const auto& value = root[entry.first];
        if (value.is_null()) {
            continue;  // 缺键保持内置默认
        }
        if (entry.first == "kv_cache_type") {
            if (value.is_string()) {
                result[entry.first] = value.as_string();
            } else {
                warnings.emplace_back("params.json 字段 kv_cache_type 类型错误，使用内置缺省");
            }
        } else if (is_budget_config_key(entry.first)) {
            // 预算键走 long long（kv 预算允许 > 2GiB，as_int 会截断）
            if (value.is_number()) {
                long long parsed = 0;
                if (parse_budget_value(entry.first,
                                       std::to_string(static_cast<long long>(value.as_number())),
                                       parsed)) {
                    result[entry.first] = std::to_string(parsed);
                } else {
                    warnings.emplace_back("params.json 字段 " + entry.first +
                                         " 数值非法，使用内置缺省");
                }
            } else if (value.is_string()) {
                long long parsed = 0;
                if (parse_budget_value(entry.first, value.as_string(), parsed)) {
                    result[entry.first] = std::to_string(parsed);
                } else {
                    warnings.emplace_back("params.json 字段 " + entry.first +
                                         " 数值非法，使用内置缺省");
                }
            } else {
                warnings.emplace_back("params.json 字段 " + entry.first +
                                     " 类型错误，使用内置缺省");
            }
        } else if (value.is_number() || value.is_string()) {
            const std::string text_value =
                value.is_string() ? value.as_string() : std::to_string(value.as_int());
            int dummy = 0;
            if (parse_int_value(text_value, dummy)) {
                result[entry.first] = text_value;
            } else {
                warnings.emplace_back("params.json 字段 " + entry.first + " 数值非法，使用内置缺省");
            }
        } else {
            warnings.emplace_back("params.json 字段 " + entry.first + " 类型错误，使用内置缺省");
        }
    }
    return result;
}

bool write_model_params(const fs::path& exe_dir, const std::string& model_name,
                        const std::vector<std::pair<std::string, std::string>>& kvs,
                        std::string& error) {
    error.clear();
    const fs::path path = model_params_file(exe_dir, model_name);
    if (path.empty()) {
        error = "模型名为空或非法（须为 裸名 或 发布者/模型名 两段，且不得含空段与点点段）";
        return false;
    }
    if (kvs.empty()) {
        error = "缺少可写入的 k=v 参数";
        return false;
    }

    // ---- 键面与形态校验（白名单口径复用 config 层，非法值拒绝写坏文件）----
    for (const auto& kv : kvs) {
        if (kv.first.empty()) {
            error = "键名为空";
            return false;
        }
        if (!is_model_param_key(kv.first)) {
            error = "键 " + kv.first + " 不属于模型参数键面（合法键：" +
                    model_keys_text() +
                    "）；运行参数/预算键写 config/model/<模型>/params.json，全局键写 exe 旁 config.json";
            return false;
        }
        std::string value_error;
        if (!validate_config_value(kv.first, kv.second, value_error)) {
            error = value_error;
            return false;
        }
    }

    // ---- 建目录（两级/单级同构；同目录 README.md 一并就位）----
    std::error_code ec;
    const fs::path dir = path.parent_path();
    fs::create_directories(dir, ec);
    if (ec) {
        error = "创建模型参数目录失败（" + to_utf8(dir) + "）：" + ec.message();
        return false;
    }

    // ---- 底稿：内置默认值打底，已有文件的键面内键覆盖默认（损坏以默认为底）----
    parser::json::json_value::object_type obj;
    for (const auto& entry : model_param_defaults()) {
        obj[entry.first] = key_value_json(entry.first, entry.second);
    }
    if (fs::is_regular_file(path, ec) && !ec) {
        std::string text;
        std::string read_error;
        if (read_text_file(path, text, read_error)) {
            const parser::json::json_value root = parse_json_or_null(text);
            if (root.is_object()) {
                for (const auto& entry : root.as_object()) {
                    if (is_model_param_key(entry.first)) {
                        obj[entry.first] = entry.second;
                    }
                }
            }
        }
    }

    // ---- 合并本次 k=v 后原子写（先 .tmp 再 rename，读者不见半截文件）----
    for (const auto& kv : kvs) {
        obj[kv.first] = key_value_json(kv.first, kv.second);
    }
    const std::string serialized = parser::json::json_value(std::move(obj)).serialize();
    return atomic_write_text_file(path, serialized, error);
}

} // namespace lingshu
