/**
 * @file gateway_config.cpp
 * @brief gateway.json 解析实现（parser::json::json_value）
 *
 * C12：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 */

#include "gateway_config.hpp"

#include <exception>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "file/file.hpp"
#include "parser/json/json_value.h"  // C12：仅此 JSON 头
#include "path_text.hpp"             // 路径 ↔ UTF-8 唯一转换入口（T3 崩溃/静态托管修复）

namespace fs = std::filesystem;

namespace gateway {
namespace {

/// 相对路径按 exe 目录解析；绝对路径原样
///
/// ⚠ 两个历史坑（勿回退）：
///   1) 不要用 `.string()` 取窄串 —— 目标代码页缺字时 MSVC 会抛
///      std::system_error(1113)，从 main 逃逸即 0xC0000409；
///   2) 不要用 `fs::path(std::string)` 直接构造 —— 它按**本地 ACP** 解释窄字节，
///      而 gateway.json 与内部配置都是 UTF-8，中文路径会在此被二次转码。
/// 统一走 gateway::path_from_utf8（标准 u8 通道，与 to_utf8 严格互逆）。
fs::path resolve_under(const fs::path& dir, const std::string& value) {
    const fs::path p = gateway::path_from_utf8(value);
    return p.is_absolute() ? p : dir / p;
}

/// path → 配置字段字符串（UTF-8 存储，不抛异常；见 path_text.hpp）
std::string to_cfg_string(const fs::path& p) { return gateway::to_utf8(p); }

} // namespace

gateway_config load_gateway_config(const fs::path& dir) {
    gateway_config cfg;

    // ---- 全量默认值（T3-T5 消费；均为 exe 目录相对） ----
    // 全部经 to_cfg_string（= to_utf8）转 **UTF-8**：既避免 path::string() 的
    // std::system_error(1113) 崩溃，也保证下游 path_from_utf8 严格互逆。
    cfg.web_root = to_cfg_string(dir / "web");
    cfg.ledger_path = to_cfg_string(dir / "gateway_ledger.json");
    cfg.audit_path = to_cfg_string(dir / "gateway_audit.jsonl");
    // ⚠ T5 修：这里曾写成 `dir / "插件"` —— fs::path 的窄构造按**本地 ACP**（GBK）解释
    // 字符串字面量，而源码字面量是 UTF-8（/utf-8），于是 "插件" 的 6 个字节被当 GBK
    // 解成「鎻掍欢」，默认扫描目录根本不存在（实测 |WAR| 打印 C:\...\鎻掍欢）。
    // 必须走 path_from_utf8 显式声明「这是 UTF-8」，与 to_utf8 严格互逆。
    // 目录名同样用 UTF-8 通道构造，避免再犯同一错误。
    const fs::path plugin_dir = path_from_utf8("插件");
    cfg.plugin_scan_dirs = { to_cfg_string(dir / plugin_dir),
                             to_cfg_string(dir / "web" / "plugins") };

    const fs::path path = dir / "gateway.json";
    if (!fs::exists(path)) {
        cfg.warnings.emplace_back("gateway.json 不存在，全部使用默认值（不自动生成）");
        return cfg;
    }

    auto text = file::read_text(path);
    if (!text) {
        cfg.warnings.emplace_back("gateway.json 读取失败（" + text.error_string() +
                                  "），全部使用默认值");
        return cfg;
    }

    // 修复轮 3：json_value::parse 在语法错误时**抛异常**（不是返回 null），原实现未捕获
    // 即一路冒到 main 顶层 → 打印「网关异常终止：JSON 解析错误」并 exit 3。
    // 这与本文件与 gateway_config.hpp 的设计意图（「文件缺失或非法时回退默认值」）
    // 直接相悖：用户手改 gateway.json 少写一个逗号就再也起不来。故此处包 try/catch，
    // 解析失败一律回退**全部默认值**并记一条告警（调用方按角色输出到 stdout 或 |WAR|）。
    parser::json::json_value root;
    try {
        root = parser::json::json_value::parse(text.value());
    } catch (const std::exception& e) {
        cfg.warnings.emplace_back(std::string("gateway.json 解析失败（") + e.what() +
                                  "），全部使用默认值");
        return cfg;
    } catch (...) {
        cfg.warnings.emplace_back("gateway.json 解析失败（未知异常），全部使用默认值");
        return cfg;
    }
    if (root.is_null() || !root.is_object()) {
        cfg.warnings.emplace_back("gateway.json 解析失败（非法 JSON 或根非对象），全部使用默认值");
        return cfg;
    }
    cfg.config_loaded = true;

    auto mismatch = [&cfg](const char* key, const char* expect) {
        cfg.warnings.emplace_back(std::string("gateway.json 字段 ") + key +
                                  " 类型错误（应为 " + expect + "），使用默认值");
    };

    // ---- 未知字段：忽略并告警 ----
    static const std::set<std::string> known = {
        "port", "web_root", "ledger_path", "audit_path", "plugin_scan_dirs",
        "rate_limit", "token_ttl_seconds", "allow_register", "admin_bootstrap"
    };
    for (const auto& entry : root.as_object()) {
        if (known.find(entry.first) == known.end()) {
            cfg.warnings.emplace_back("gateway.json 未知字段忽略: " + entry.first);
        }
    }

    // ---- port：1-65535 数字 ----
    const auto& port_v = root["port"];
    if (!port_v.is_null()) {
        if (port_v.is_number()) {
            const int p = port_v.as_int();
            if (p >= 1 && p <= 65535) {
                cfg.port = static_cast<uint16_t>(p);
            } else {
                cfg.warnings.emplace_back("gateway.json 字段 port 超出 1-65535，使用默认 8080");
            }
        } else {
            mismatch("port", "number");
        }
    }

    // ---- 路径三件套：字符串，相对值按 exe 目录解析 ----
    const auto& web_root_v = root["web_root"];
    if (!web_root_v.is_null()) {
        if (web_root_v.is_string()) {
            cfg.web_root = to_cfg_string(resolve_under(dir, web_root_v.as_string()));
        } else {
            mismatch("web_root", "string");
        }
    }

    const auto& ledger_v = root["ledger_path"];
    if (!ledger_v.is_null()) {
        if (ledger_v.is_string()) {
            cfg.ledger_path = to_cfg_string(resolve_under(dir, ledger_v.as_string()));
        } else {
            mismatch("ledger_path", "string");
        }
    }

    const auto& audit_v = root["audit_path"];
    if (!audit_v.is_null()) {
        if (audit_v.is_string()) {
            cfg.audit_path = to_cfg_string(resolve_under(dir, audit_v.as_string()));
        } else {
            mismatch("audit_path", "string");
        }
    }

    // ---- plugin_scan_dirs：字符串数组，相对值按 exe 目录解析 ----
    const auto& scan_v = root["plugin_scan_dirs"];
    if (!scan_v.is_null()) {
        if (scan_v.is_array()) {
            std::vector<std::string> dirs;
            bool all_string = true;
            for (std::size_t i = 0; i < scan_v.size(); ++i) {
                const auto& item = scan_v[i];
                if (!item.is_string()) {
                    all_string = false;
                    break;
                }
                dirs.push_back(to_cfg_string(resolve_under(dir, item.as_string())));
            }
            if (all_string) {
                if (dirs.empty()) {
                    cfg.warnings.emplace_back("gateway.json 字段 plugin_scan_dirs 为空，不扫描任何插件目录");
                }
                cfg.plugin_scan_dirs = std::move(dirs);
            } else {
                mismatch("plugin_scan_dirs", "string 数组");
            }
        } else {
            mismatch("plugin_scan_dirs", "array");
        }
    }

    // ---- rate_limit：正整数（每 token 每分钟配额） ----
    const auto& rate_v = root["rate_limit"];
    if (!rate_v.is_null()) {
        if (rate_v.is_number()) {
            const int v = rate_v.as_int();
            if (v > 0) {
                cfg.rate_limit_per_minute = v;
            } else {
                cfg.warnings.emplace_back("gateway.json 字段 rate_limit 需为正数，使用默认 120");
            }
        } else {
            mismatch("rate_limit", "number");
        }
    }

    // ---- token_ttl_seconds：正整数 ----
    const auto& ttl_v = root["token_ttl_seconds"];
    if (!ttl_v.is_null()) {
        if (ttl_v.is_number()) {
            const int v = ttl_v.as_int();
            if (v > 0) {
                cfg.token_ttl_seconds = v;
            } else {
                cfg.warnings.emplace_back("gateway.json 字段 token_ttl_seconds 需为正数，使用默认 604800");
            }
        } else {
            mismatch("token_ttl_seconds", "number");
        }
    }

    // ---- allow_register / admin_bootstrap：布尔 ----
    const auto& register_v = root["allow_register"];
    if (!register_v.is_null()) {
        if (register_v.is_boolean()) {
            cfg.allow_register = register_v.as_bool();
        } else {
            mismatch("allow_register", "boolean");
        }
    }

    const auto& bootstrap_v = root["admin_bootstrap"];
    if (!bootstrap_v.is_null()) {
        if (bootstrap_v.is_boolean()) {
            cfg.admin_bootstrap = bootstrap_v.as_bool();
        } else {
            mismatch("admin_bootstrap", "boolean");
        }
    }

    return cfg;
}

} // namespace gateway
