/**
 * @file lingshu_config.cpp
 * @brief config.json 读写实现（三档优先级 / 首次自动生成 / 键白名单归一 / 损坏回默认 / 原子写）
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 * UTF-8 路径纪律（网关 gateway_config.cpp 同坑）：文件读写走 fstream 的
 * fs::path 重载（宽路径），文本值经 path_text.h 的 to_utf8 / path_from_utf8，
 * 绝不用 path::string() 取配置值（ACP 缺字抛 1113 -> 0xC0000409）。
 */

#include "config/lingshu_config.h"

#include <fstream>
#include <sstream>
#include <string>

#include "commands/runtime_params.h"
#include "config/path_text.h"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头

namespace fs = std::filesystem;

namespace lingshu {
namespace {

/// 写入键白名单（T9 裁定 + T4 扩展）：models 是 models_dir 的写入别名，先归一再校验
const char* const k_config_keys[] = {"port", "models_dir"};

/// 归一化 k=v 的键名：models 别名改写为 models_dir，其余原样（T9 裁定）
std::string normalize_config_key(const std::string& key) {
    if (key == "models") {
        return "models_dir";
    }
    return key;
}

/// 键是否在写入白名单内（归一化后判定；运行参数键走独立键面）
bool is_writable_key(const std::string& key) {
    for (const char* allowed : k_config_keys) {
        if (key == allowed) {
            return true;
        }
    }
    return is_runtime_param_key(key);
}

/// 合法键列表（错误文案用，含全部运行参数键）
std::string allowed_keys_text() {
    std::string text = "port、models_dir";
    for (const auto& entry : runtime_param_defaults()) {
        text += "、" + entry.first;
    }
    return text;
}

/// 运行参数键的形态校验：数值键受范围约束，布尔键限 0/1，字符串键非空
bool validate_runtime_value(const std::string& key, const std::string& text,
                            std::string& error) {
    if (key == "kv_cache_type") {
        if (text.empty()) {
            error = "kv_cache_type 值不能为空";
            return false;
        }
        return true;
    }
    int value = 0;
    try {
        std::size_t pos = 0;
        const long long parsed = std::stoll(text, &pos, 10);
        if (pos != text.size() || parsed < -2147483648LL || parsed > 2147483647LL) {
            throw std::invalid_argument("trailing");
        }
        value = static_cast<int>(parsed);
    } catch (...) {
        error = key + " 值须为整数（收到 " + text + "）";
        return false;
    }
    bool valid = true;
    if (key == "context_length" || key == "cil_max_history") {
        valid = value > 0;
    } else if (key == "gpu_layers") {
        valid = value >= -1;
    } else if (key == "thread_count" || key == "n_batch") {
        valid = value > 0;
    } else if (key == "mlock" || key == "offload_kv_to_gpu" || key == "flash_attn") {
        valid = value == 0 || value == 1;
    }
    if (!valid) {
        error = key + " 值非法（收到 " + text + "）";
    }
    return valid;
}

/// 相对路径按 exe 目录解析；绝对路径原样（UTF-8 通道构造）
fs::path resolve_under(const fs::path& dir, const std::string& value) {
    const fs::path p = path_from_utf8(value);
    if (p.empty()) {
        return fs::path();
    }
    return p.is_absolute() ? p : dir / p;
}

/// 一次性读入文本文件（失败返回 false，error 给原因）
bool read_text_file(const fs::path& path, std::string& out, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        error = "无法打开文件";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) {
        error = "读取失败（磁盘错误）";
        return false;
    }
    out = ss.str();
    return true;
}

/// 解析 JSON 文本（失败返回 null 值，不抛出；C10 兜底口径）
parser::json::json_value parse_json_or_null(const std::string& text) {
    try {
        return parser::json::json_value::parse(text);
    } catch (...) {
        return parser::json::json_value();
    }
}

/// 原子写：临时文件 + rename 覆盖（读者不见半截文件；共用生成与写入两条路径）
bool atomic_write_config(const fs::path& path, const std::string& serialized,
                         std::string& error) {
    const fs::path tmp = path.string() + ".tmp";
    std::error_code ec;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            error = "临时文件创建失败（目录不存在或无写权限）";
            return false;
        }
        out.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
        out.flush();
        if (!out.good()) {
            error = "写入失败（磁盘满或 IO 错误）";
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }

    // Windows 上 rename 目标已存在会失败：先 remove 再 rename（同目录内近似原子）
    fs::rename(tmp, path, ec);
    if (ec) {
        std::error_code remove_ec;
        fs::remove(path, remove_ec);
        ec.clear();
        fs::rename(tmp, path, ec);
        if (ec) {
            error = "配置文件替换失败（" + ec.message() + "）";
            fs::remove(tmp, remove_ec);
            return false;
        }
    }
    return true;
}

} // namespace

fs::path config_file_path(const fs::path& exe_dir) {
    return exe_dir / "config.json";
}

LingshuConfig load_config(const fs::path& exe_dir) {
    LingshuConfig cfg;
    // 内置默认：端口 8765；模型目录 exe 旁 models（UTF-8 通道构造，见 path_text）
    cfg.models_dir = to_utf8(exe_dir / path_from_utf8("models"));

    const fs::path path = config_file_path(exe_dir);
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) {
        // 只读不写：自动生成由 ensure_default_config 在指定角色路径触发（T9）
        cfg.warnings.emplace_back("config.json 不存在，全部使用默认值");
        return cfg;
    }

    std::string text;
    std::string read_error;
    if (!read_text_file(path, text, read_error)) {
        cfg.warnings.emplace_back("config.json 读取失败（" + read_error + "），全部使用默认值");
        return cfg;
    }

    // 解析失败回默认不崩（C10）：json_value::parse 语法错误抛异常，此处兜底
    parser::json::json_value root = parse_json_or_null(text);
    if (root.is_null() || !root.is_object()) {
        cfg.warnings.emplace_back("config.json 解析失败（非法 JSON 或根非对象），全部使用默认值");
        return cfg;
    }
    cfg.from_file = true;

    // ---- port：1-65535 整数；越界或类型错回默认并告警 ----
    const auto& port_v = root["port"];
    if (!port_v.is_null()) {
        if (port_v.is_number()) {
            const int p = port_v.as_int();
            if (p >= 1 && p <= 65535) {
                cfg.port = p;
            } else {
                cfg.warnings.emplace_back("config.json 字段 port 超出 1-65535，使用默认 8765");
            }
        } else {
            cfg.warnings.emplace_back("config.json 字段 port 类型错误（应为 number），使用默认 8765");
        }
    }

    // ---- models_dir 与 models 同义互认（T9 键归一）：models_dir 优先，models 兜底 ----
    const auto& models_dir_v = root["models_dir"];
    const auto& models_v = root["models"];
    if (!models_dir_v.is_null()) {
        if (models_dir_v.is_string()) {
            const fs::path resolved = resolve_under(exe_dir, models_dir_v.as_string());
            if (!resolved.empty()) {
                cfg.models_dir = to_utf8(resolved);
            } else {
                cfg.warnings.emplace_back("config.json 字段 models_dir 路径转换失败，使用默认值");
            }
        } else {
            cfg.warnings.emplace_back("config.json 字段 models_dir 类型错误（应为 string），使用默认值");
        }
        if (!models_v.is_null()) {
            cfg.warnings.emplace_back(
                "config.json 同时存在 models_dir 与 models，以 models_dir 为准");
        }
    } else if (!models_v.is_null()) {
        if (models_v.is_string()) {
            const fs::path resolved = resolve_under(exe_dir, models_v.as_string());
            if (!resolved.empty()) {
                cfg.models_dir = to_utf8(resolved);
            } else {
                cfg.warnings.emplace_back("config.json 字段 models 路径转换失败，使用默认值");
            }
        } else {
            cfg.warnings.emplace_back("config.json 字段 models 类型错误（应为 string），使用默认值");
        }
    }

    // ---- 未知键：忽略并告警（扩展位，读取侧不报错；models/models_dir 已消费）----
    for (const auto& entry : root.as_object()) {
        if (entry.first != "port" && entry.first != "models" &&
            entry.first != "models_dir" && !is_runtime_param_key(entry.first)) {
            cfg.warnings.emplace_back("config.json 未知字段忽略: " + entry.first);
        }
    }

    return cfg;
}

bool ensure_default_config(const fs::path& exe_dir, std::string& error) {
    error.clear();
    const fs::path path = config_file_path(exe_dir);
    std::error_code ec;
    if (fs::exists(path, ec)) {
        return true;  // 已有文件（哪怕损坏）不自动重写，修复语义只走 --set
    }

    // 默认配置：port 8765 + models_dir exe 旁 models（UTF-8 通道构造）
    parser::json::json_value::object_type obj;
    obj["port"] = parser::json::json_value(8765);
    obj["models_dir"] =
        parser::json::json_value(to_utf8(exe_dir / path_from_utf8("models")));
    const std::string serialized = parser::json::json_value(std::move(obj)).serialize();
    if (!atomic_write_config(path, serialized, error)) {
        error = "默认 config.json 生成失败：" + error;
        return false;
    }
    return true;
}

int resolve_port(int cli_port, const LingshuConfig& cfg) {
    if (cli_port > 0) {
        return cli_port;  // 档 1：命令行显式值
    }
    return cfg.port;      // 档 2：config.json（load_config 已保证其为 1-65535，默认 8765）
}

bool write_config_pairs(const fs::path& exe_dir,
                        const std::vector<std::pair<std::string, std::string>>& kvs,
                        std::string& error) {
    error.clear();

    // ---- 键白名单把关（T9）：先归一 models 别名，白名单外键直接报错退 1 ----
    std::vector<std::pair<std::string, std::string>> normalized;
    normalized.reserve(kvs.size());
    for (const auto& kv : kvs) {
        if (kv.first.empty()) {
            error = "键名为空";
            return false;
        }
        const std::string key = normalize_config_key(kv.first);
        if (!is_writable_key(key)) {
            error = "未知键 " + kv.first + "（合法键：" + allowed_keys_text() +
                    "；models 为 models_dir 别名）";
            return false;
        }
        normalized.emplace_back(key, kv.second);
    }

    // ---- port 形态校验（避免写坏文件）----
    for (const auto& kv : normalized) {
        if (kv.first != "port") {
            continue;
        }
        int value = 0;
        try {
            std::size_t pos = 0;
            value = std::stoi(kv.second, &pos);
            if (pos != kv.second.size()) {
                throw std::invalid_argument("trailing");
            }
        } catch (...) {
            error = "port 值须为 1-65535 的整数（收到 " + kv.second + "）";
            return false;
        }
        if (value < 1 || value > 65535) {
            error = "port 值须为 1-65535（收到 " + kv.second + "）";
            return false;
        }
    }

    // ---- 运行参数形态校验（非法值拒绝写坏文件）----
    for (const auto& kv : normalized) {
        if (!is_runtime_param_key(kv.first)) {
            continue;
        }
        std::string value_error;
        if (!validate_runtime_value(kv.first, kv.second, value_error)) {
            error = value_error;
            return false;
        }
    }

    // ---- 底稿：已有文件读入（损坏以空对象为底重写，修复语义）；models 键归一 ----
    parser::json::json_value::object_type obj;
    const fs::path path = config_file_path(exe_dir);
    std::error_code ec;
    if (fs::is_regular_file(path, ec) && !ec) {
        std::string text;
        std::string read_error;
        if (read_text_file(path, text, read_error)) {
            const parser::json::json_value root = parse_json_or_null(text);
            if (root.is_object()) {
                obj = root.as_object();
            } else {
                obj.clear();  // 损坏文件：清空重写
            }
        }
        // 既有 models 键归一为 models_dir（T9）：models_dir 已存在时不动 models_dir
        const auto models_it = obj.find("models");
        if (models_it != obj.end() && models_it->second.is_string()) {
            const auto dir_it = obj.find("models_dir");
            if (dir_it == obj.end()) {
                obj["models_dir"] = models_it->second;
            }
            obj.erase(models_it);
        }
    }

    // ---- 合并 k=v（port 与数值运行参数存 number，路径与字符串键存 string）----
    for (const auto& kv : normalized) {
        if (kv.first == "port" ||
            (is_runtime_param_key(kv.first) && kv.first != "kv_cache_type")) {
            obj[kv.first] = parser::json::json_value(std::stoi(kv.second));
        } else {
            obj[kv.first] = parser::json::json_value(kv.second);
        }
    }

    const std::string serialized = parser::json::json_value(std::move(obj)).serialize();
    return atomic_write_config(path, serialized, error);
}

} // namespace lingshu
