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
/// T3 外部内存调控键：external_memory_control / external_memory_base_url /
/// external_memory_timeout_ms / external_callback_token 写入走通用校验（见 validate_external_value）
const char* const k_config_keys[] = {
    "port", "models_dir", "llama_backend",
    "external_memory_control", "external_memory_base_url",
    "external_memory_timeout_ms", "external_callback_token",
};

/// T3 llama 后端键的合法取值（活动后端；auto 表示自动探测本机加速栈）
const char* const k_llama_backend_values[] = {"auto", "cuda", "rocm", "vk", "cpu"};

/// T5 v1 API 键的静态键表（--show / 校验共用，与运行参数键面分离）
const char* const k_v1_config_keys[] = {
    "jit", "model_ttl", "cache_ttl", "v1_auth",
};

/// T3 外部内存调控键的静态键表（--show / 校验共用，避免多处硬编码）
const char* const k_external_config_keys[] = {
    "external_memory_control", "external_memory_base_url",
    "external_memory_timeout_ms", "external_callback_token",
};

/// T4 资源预算键的静态键表（与运行参数键面分离，不进 runtime_param_defaults）
/// 两键互为正交：kv_cache_budget_bytes 超限硬拒绝、context_budget_tokens 超限钳制
const char* const k_budget_config_keys[] = {
    "kv_cache_budget_bytes", "context_budget_tokens",
};

/// T4 资源预算键形态校验：正整数（0 不写入，代表「不设限」由缺省表达）
/// 大值口径：kv_cache_budget_bytes 允许 > 2GiB，必须用 long long 而非 int 判界
bool validate_budget_value(const std::string& key, const std::string& text,
                           std::string& error) {
    long long parsed = 0;
    try {
        std::size_t pos = 0;
        parsed = std::stoll(text, &pos, 10);
        if (pos != text.size() || parsed < 1) {
            throw std::invalid_argument("invalid");
        }
    } catch (...) {
        error = key + " 值须为正整数（收到 " + text + "；0 表示不设限，请直接删除该键）";
        return false;
    }
    if (key == "context_budget_tokens" && parsed > 1048576LL) {
        error = key + " 值须在 1-1048576 之间（收到 " + text + "）";
        return false;
    }
    return true;
}

/// T3 llama_backend 键判定（与 validate_config_value / 写入形态校验共用）
bool is_llama_backend_key(const std::string& key) {
    return key == "llama_backend";
}

/// T3 llama_backend 形态校验：仅接受 auto|cuda|rocm|vk|cpu 五个字面量
bool validate_llama_backend_value(const std::string& text, std::string& error) {
    for (const char* allowed : k_llama_backend_values) {
        if (text == allowed) {
            return true;
        }
    }
    error = "llama_backend 值须为 auto|cuda|rocm|vk|cpu 之一（收到 " + text + "）";
    return false;
}

/// 归一化 k=v 的键名：models 别名改写为 models_dir，其余原样（T9 裁定）
std::string normalize_config_key(const std::string& key) {
    if (key == "models") {
        return "models_dir";
    }
    return key;
}

/// T5 v1 API 键判定（与预算键同构）
bool is_v1_config_key(const std::string& key) {
    for (const char* allowed : k_v1_config_keys) {
        if (key == allowed) {
            return true;
        }
    }
    return false;
}

/// 键是否在写入白名单内（归一化后判定）
/// T1：运行参数键与资源预算键不再进 config.json 白名单，它们按模型落 params.json
bool is_writable_key(const std::string& key) {
    for (const char* allowed : k_config_keys) {
        if (key == allowed) {
            return true;
        }
    }
    return is_v1_config_key(key);
}

/// 模型参数键的改道提示（T1 分目录迁移，报错文案共用）
std::string model_key_redirect_text(const std::string& key) {
    return "运行参数/预算键 " + key +
           " 已按模型存放：请带 model=<模型名> 写入 config/model/<模型>/params.json"
           "（全局键可直接写 config.json）";
}

/// 合法键列表（错误文案用，只列 config.json 的 10 个可写键；
/// 模型参数 11 键不在本列表，改由后缀的 model= 改道提示表达）
std::string allowed_keys_text() {
    std::string text = "port、models_dir、llama_backend";
    for (const char* key : k_external_config_keys) {
        text += "、" + std::string(key);
    }
    for (const char* key : k_v1_config_keys) {
        text += "、" + std::string(key);
    }
    text += "；运行参数/预算键（context_length 等 11 键）须带 model= 写入 config/model/<模型>/params.json";
    return text;
}

/// T3 外部内存调控键的形态校验：布尔 0/1、地址非空字符串、超时正整数、回调 token 非空字符串
bool is_external_config_key(const std::string& key) {
    for (const char* allowed : k_external_config_keys) {
        if (key == allowed) {
            return true;
        }
    }
    return false;
}

bool validate_external_value(const std::string& key, const std::string& text,
                             std::string& error) {
    if (key == "external_memory_control") {
        if (text != "0" && text != "1") {
            error = key + " 值须为 0 或 1（收到 " + text + "）";
            return false;
        }
        return true;
    }
    if (key == "external_memory_timeout_ms") {
        int value = 0;
        try {
            std::size_t pos = 0;
            const long long parsed = std::stoll(text, &pos, 10);
            if (pos != text.size() || parsed < 1 || parsed > 2147483647LL) {
                throw std::invalid_argument("invalid");
            }
            value = static_cast<int>(parsed);
        } catch (...) {
            error = key + " 值须为正整数（收到 " + text + "）";
            return false;
        }
        (void)value;
        return true;
    }
    // external_memory_base_url / external_callback_token：非空字符串
    if (text.empty()) {
        error = key + " 值不能为空";
        return false;
    }
    return true;
}

/// T5 v1 API 键的形态校验：布尔限 0/1，ttl 为非负整数秒（0 表示不启用）
bool validate_v1_value(const std::string& key, const std::string& text,
                       std::string& error) {
    if (key == "jit" || key == "v1_auth") {
        if (text != "0" && text != "1") {
            error = key + " 值须为 0 或 1（收到 " + text + "）";
            return false;
        }
        return true;
    }
    long long parsed = 0;
    try {
        std::size_t pos = 0;
        parsed = std::stoll(text, &pos, 10);
        if (pos != text.size() || parsed < 0 || parsed > 2147483647LL) {
            throw std::invalid_argument("invalid");
        }
    } catch (...) {
        error = key + " 值须为非负整数秒（收到 " + text + "）";
        return false;
    }
    (void)parsed;
    return true;
}

/// 运行参数键的形态校验：数值键受范围约束，布尔键限 0/1，字符串键非空
bool validate_runtime_value(const std::string& key, const std::string& text,
                            std::string& error) {
    // T3 llama 后端键走独立校验（五值枚举）
    if (is_llama_backend_key(key)) {
        return validate_llama_backend_value(text, error);
    }
    // T3 外部内存调控键走独立校验（布尔/超时/字符串）
    if (is_external_config_key(key)) {
        return validate_external_value(key, text, error);
    }
    // T4 资源预算键走独立校验（大值口径，允许 > 2GiB）
    if (is_budget_config_key(key)) {
        return validate_budget_value(key, text, error);
    }
    // T5 v1 API 键走独立校验（布尔 0/1、ttl 非负整数秒）
    if (is_v1_config_key(key)) {
        return validate_v1_value(key, text, error);
    }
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

/// 解析 JSON 文本（失败返回 null 值，不抛出；C10 兜底口径）
parser::json::json_value parse_json_or_null(const std::string& text) {
    try {
        return parser::json::json_value::parse(text);
    } catch (...) {
        return parser::json::json_value();
    }
}

} // namespace

fs::path config_file_path(const fs::path& exe_dir) {
    return exe_dir / "config.json";
}

bool is_budget_config_key(const std::string& key) {
    for (const char* allowed : k_budget_config_keys) {
        if (key == allowed) {
            return true;
        }
    }
    return false;
}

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

bool validate_config_value(const std::string& key, const std::string& text,
                           std::string& error) {
    // 统一走运行参数校验口径（其内部按外部键 / 预算键 / v1 键分流）
    return validate_runtime_value(key, text, error);
}

bool atomic_write_text_file(const fs::path& path, const std::string& serialized,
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

std::vector<std::string> external_config_keys() {
    std::vector<std::string> keys;
    for (const char* key : k_external_config_keys) {
        keys.emplace_back(key);
    }
    return keys;
}

std::vector<std::string> budget_config_keys() {
    std::vector<std::string> keys;
    for (const char* key : k_budget_config_keys) {
        keys.emplace_back(key);
    }
    return keys;
}

std::vector<std::string> v1_config_keys() {
    std::vector<std::string> keys;
    for (const char* key : k_v1_config_keys) {
        keys.emplace_back(key);
    }
    return keys;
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

    // ---- T3 llama_backend：auto|cuda|rocm|vk|cpu，非法值回 auto 并告警 ----
    {
        const auto& backend_v = root["llama_backend"];
        if (!backend_v.is_null()) {
            if (backend_v.is_string()) {
                std::string value_error;
                if (validate_llama_backend_value(backend_v.as_string(), value_error)) {
                    cfg.llama_backend = backend_v.as_string();
                } else {
                    cfg.warnings.emplace_back("config.json 字段 llama_backend 值非法（" +
                                              backend_v.as_string() + "），使用默认 auto");
                }
            } else {
                cfg.warnings.emplace_back("config.json 字段 llama_backend 类型错误（应为 string），使用默认 auto");
            }
        }
    }

    // ---- T3 外部内存调控键：类型错误回默认并告警（校验口径与写入侧一致）----
    {
        const auto& control_v = root["external_memory_control"];
        if (!control_v.is_null()) {
            if (control_v.is_number() || control_v.is_string()) {
                const std::string text = control_v.is_string()
                                             ? control_v.as_string()
                                             : std::to_string(control_v.as_int());
                std::string value_error;
                if (validate_external_value("external_memory_control", text, value_error)) {
                    cfg.external_memory_control = text == "1";
                } else {
                    cfg.warnings.emplace_back("config.json 字段 external_memory_control 类型或值错误，使用默认 false");
                }
            } else {
                cfg.warnings.emplace_back("config.json 字段 external_memory_control 类型错误，使用默认 false");
            }
        }
        const auto& timeout_v = root["external_memory_timeout_ms"];
        if (!timeout_v.is_null()) {
            if (timeout_v.is_number() || timeout_v.is_string()) {
                const std::string text = timeout_v.is_string()
                                             ? timeout_v.as_string()
                                             : std::to_string(timeout_v.as_int());
                std::string value_error;
                if (validate_external_value("external_memory_timeout_ms", text, value_error)) {
                    cfg.external_memory_timeout_ms = std::stoi(text);
                } else {
                    cfg.warnings.emplace_back("config.json 字段 external_memory_timeout_ms 类型或值错误，使用默认 2000");
                }
            } else {
                cfg.warnings.emplace_back("config.json 字段 external_memory_timeout_ms 类型错误，使用默认 2000");
            }
        }
        const auto& base_url_v = root["external_memory_base_url"];
        if (!base_url_v.is_null()) {
            if (base_url_v.is_string()) {
                cfg.external_memory_base_url = base_url_v.as_string();
            } else {
                cfg.warnings.emplace_back("config.json 字段 external_memory_base_url 类型错误，使用默认空串");
            }
        }
        const auto& callback_v = root["external_callback_token"];
        if (!callback_v.is_null()) {
            if (callback_v.is_string()) {
                cfg.external_callback_token = callback_v.as_string();
            } else {
                cfg.warnings.emplace_back("config.json 字段 external_callback_token 类型错误，使用默认空串");
            }
        }
    }

    // ---- T4 资源预算键（T1 起 config.json 侧只作 server 端全局兜底，写入已改道 params.json）：
    // 正整数字面量，大值须走 long long（int 会在 > 2GiB 截断）----
    {
        const auto& kv_budget_v = root["kv_cache_budget_bytes"];
        if (!kv_budget_v.is_null()) {
            // T1 裁定：存量预算键降级为全局兜底，仍读入本结构（v1 拉起缺
            // 模型参数文件时用），但已不是按模型取值的主来源，故记告警指路
            cfg.warnings.emplace_back(
                "config.json 预算键 kv_cache_budget_bytes 已降级为全局兜底，"
                "按模型写入 config/model/<模型>/params.json");
            if (kv_budget_v.is_number()) {
                const double raw = kv_budget_v.as_number();
                if (raw >= 0.0) {
                    cfg.kv_cache_budget_bytes = static_cast<std::uint64_t>(raw);
                } else {
                    cfg.warnings.emplace_back("config.json 字段 kv_cache_budget_bytes 为负数，使用默认 0（不设限）");
                }
            } else {
                cfg.warnings.emplace_back("config.json 字段 kv_cache_budget_bytes 类型错误（应为 number），使用默认 0（不设限）");
            }
        }
        const auto& ctx_budget_v = root["context_budget_tokens"];
        if (!ctx_budget_v.is_null()) {
            cfg.warnings.emplace_back(
                "config.json 预算键 context_budget_tokens 已降级为全局兜底，"
                "按模型写入 config/model/<模型>/params.json");
            if (ctx_budget_v.is_number()) {
                const double raw = ctx_budget_v.as_number();
                if (raw >= 0.0 && raw <= 1048576.0) {
                    cfg.context_budget_tokens = static_cast<int>(raw);
                } else {
                    cfg.warnings.emplace_back("config.json 字段 context_budget_tokens 超出 0-1048576，使用默认 0（不设限）");
                }
            } else {
                cfg.warnings.emplace_back("config.json 字段 context_budget_tokens 类型错误（应为 number），使用默认 0（不设限）");
            }
        }
    }

    // ---- T5 v1 API 键：布尔 0/1、ttl 非负整数秒（类型错回默认并告警）----
    {
        const auto& jit_v = root["jit"];
        if (!jit_v.is_null()) {
            if (jit_v.is_boolean()) {
                cfg.jit = jit_v.as_bool();
            } else if (jit_v.is_number() || jit_v.is_string()) {
                const std::string text = jit_v.is_string()
                                             ? jit_v.as_string()
                                             : std::to_string(jit_v.as_int());
                std::string value_error;
                if (validate_v1_value("jit", text, value_error)) {
                    cfg.jit = text == "1";
                } else {
                    cfg.warnings.emplace_back("config.json 字段 jit 类型或值错误，使用默认 true");
                }
            } else {
                cfg.warnings.emplace_back("config.json 字段 jit 类型错误，使用默认 true");
            }
        }
        const auto& auth_v = root["v1_auth"];
        if (!auth_v.is_null()) {
            if (auth_v.is_boolean()) {
                cfg.v1_auth = auth_v.as_bool();
            } else if (auth_v.is_number() || auth_v.is_string()) {
                const std::string text = auth_v.is_string()
                                             ? auth_v.as_string()
                                             : std::to_string(auth_v.as_int());
                std::string value_error;
                if (validate_v1_value("v1_auth", text, value_error)) {
                    cfg.v1_auth = text == "1";
                } else {
                    cfg.warnings.emplace_back("config.json 字段 v1_auth 类型或值错误，使用默认 false");
                }
            } else {
                cfg.warnings.emplace_back("config.json 字段 v1_auth 类型错误，使用默认 false");
            }
        }
        const auto& model_ttl_v = root["model_ttl"];
        if (!model_ttl_v.is_null()) {
            if (model_ttl_v.is_number() || model_ttl_v.is_string()) {
                const std::string text = model_ttl_v.is_string()
                                             ? model_ttl_v.as_string()
                                             : std::to_string(model_ttl_v.as_int());
                std::string value_error;
                if (validate_v1_value("model_ttl", text, value_error)) {
                    cfg.model_ttl = std::stoi(text);
                } else {
                    cfg.warnings.emplace_back("config.json 字段 model_ttl 类型或值错误，使用默认 0");
                }
            } else {
                cfg.warnings.emplace_back("config.json 字段 model_ttl 类型错误，使用默认 0");
            }
        }
        const auto& cache_ttl_v = root["cache_ttl"];
        if (!cache_ttl_v.is_null()) {
            if (cache_ttl_v.is_number() || cache_ttl_v.is_string()) {
                const std::string text = cache_ttl_v.is_string()
                                             ? cache_ttl_v.as_string()
                                             : std::to_string(cache_ttl_v.as_int());
                std::string value_error;
                if (validate_v1_value("cache_ttl", text, value_error)) {
                    cfg.cache_ttl = std::stoi(text);
                } else {
                    cfg.warnings.emplace_back("config.json 字段 cache_ttl 类型或值错误，使用默认 0");
                }
            } else {
                cfg.warnings.emplace_back("config.json 字段 cache_ttl 类型错误，使用默认 0");
            }
        }
    }

    // ---- 未知键：忽略并告警（扩展位，读取侧不报错；models/models_dir、外部键、预算键、v1 键已消费）----
    for (const auto& entry : root.as_object()) {
        if (is_runtime_param_key(entry.first)) {
            // T1 分目录迁移（C4 裁定）：历史运行参数键不迁移、不读取，
            // 一律不作为参数来源，只记告警提示新位置
            cfg.warnings.emplace_back(
                "config.json 运行参数键 " + entry.first +
                " 已迁至 config/model/<模型>/params.json，本键不再生效");
            continue;
        }
        if (entry.first != "port" && entry.first != "models" &&
            entry.first != "models_dir" && !is_llama_backend_key(entry.first) &&
            !is_external_config_key(entry.first) && !is_budget_config_key(entry.first) &&
            !is_v1_config_key(entry.first)) {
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
    obj["llama_backend"] = parser::json::json_value("auto");
    const std::string serialized = parser::json::json_value(std::move(obj)).serialize();
    if (!atomic_write_text_file(path, serialized, error)) {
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
        if (is_runtime_param_key(key) || is_budget_config_key(key)) {
            // T1：运行参数键与预算键改道 params.json，这里直接报错而不是静默写废键
            error = model_key_redirect_text(key);
            return false;
        }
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

    // ---- 运行参数 / llama_backend / 外部键 / 预算键 / v1 键形态校验（非法值拒绝写坏文件）----
    for (const auto& kv : normalized) {
        if (!is_runtime_param_key(kv.first) && !is_llama_backend_key(kv.first) &&
            !is_external_config_key(kv.first) && !is_budget_config_key(kv.first) &&
            !is_v1_config_key(kv.first)) {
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

    // ---- 合并 k=v（port 与数值型运行参数/外部键存 number，字符串键存 string）----
    // T4 预算键单独分流：kv_cache_budget_bytes 允许超过 2GiB，必须走 stoll 再转
    // double，否则 stoi 会在 3221225472 这类值上抛 out_of_range，写不进去。
    for (const auto& kv : normalized) {
        if (is_budget_config_key(kv.first)) {
            obj[kv.first] =
                parser::json::json_value(static_cast<double>(std::stoll(kv.second)));
            continue;
        }
        const bool numeric = kv.first == "port" ||
                             (is_runtime_param_key(kv.first) && kv.first != "kv_cache_type") ||
                             kv.first == "external_memory_control" ||
                             kv.first == "external_memory_timeout_ms" ||
                             is_v1_config_key(kv.first);
        if (numeric) {
            obj[kv.first] = parser::json::json_value(std::stoi(kv.second));
        } else {
            obj[kv.first] = parser::json::json_value(kv.second);
        }
    }

    const std::string serialized = parser::json::json_value(std::move(obj)).serialize();
    return atomic_write_text_file(path, serialized, error);
}

} // namespace lingshu
