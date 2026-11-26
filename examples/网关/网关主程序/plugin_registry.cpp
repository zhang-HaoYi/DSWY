/**
 * @file plugin_registry.cpp
 * @brief T5 插件注册表实现：双目录 manifest 扫描 + 重名规则 + 查询 JSON（C8/C10）
 *
 * 扫描规则（C8）：
 *   - 目录不存在/不可读 → 告警一条，继续扫下一个目录（进程照常启动）；
 *   - 目录下每个子目录若有 manifest.json 则解析；manifest 非法 → 告警，跳过该插件；
 *   - entry 指向的文件缺失 → 告警，插件仍登记（entry_present=false）；
 *   - 同名插件：先扫描到的目录胜出（plugin_scan_dirs 顺序，插件/ 在 web/plugins/ 前），
 *     后到的同名条目丢弃并告警。
 *
 * C12：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 同 TU。
 * 路径编码：一律 path_text.hpp 的 to_utf8 / path_from_utf8，禁裸 .string()。
 */

#include "plugin_registry.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "auth_util.hpp"             // json_escape（手工拼 JSON 用；本头不含 JSON 头）
#include "file/file.hpp"
#include "parser/json/json_value.h"  // C12：仅此 JSON 头
#include "path_text.hpp"             // 路径 ↔ UTF-8 唯一转换入口

namespace fs = std::filesystem;

namespace gateway {
namespace {

/// manifest 字段取值（非字符串 → 空串 + 由调用方记告警）
std::string field_string(const parser::json::json_value& root, const char* key, bool& bad_type) {
    const parser::json::json_value& v = root[key];
    if (v.is_null()) {
        return std::string();
    }
    if (!v.is_string()) {
        bad_type = true;
        return std::string();
    }
    return v.as_string();
}

/// 规范化接管前缀：非空则保证以 '/' 开头、以 '/' 结尾（find_by_takeover 依赖）
std::string normalize_prefix(const std::string& raw) {
    if (raw.empty()) {
        return std::string();
    }
    std::string out = raw;
    if (out.front() != '/') {
        out.insert(out.begin(), '/');
    }
    if (out.back() != '/') {
        out.push_back('/');
    }
    return out;
}

} // namespace

std::size_t plugin_registry::scan(const std::vector<std::string>& scan_dirs) {
    std::vector<plugin_manifest> found;
    std::vector<std::string> warns;
    std::set<std::string> seen_names;   // 重名判定（C8：先扫描到者胜）

    for (const std::string& dir_text : scan_dirs) {
        // ---- 目录枚举：全部包 try/catch（异常绝不逃逸到库请求线程）----
        std::vector<fs::path> sub_dirs;
        try {
            const fs::path dir = path_from_utf8(dir_text);
            std::error_code ec;
            if (!fs::is_directory(dir, ec) || ec) {
                warns.push_back("插件目录不存在或不可读：" + dir_text + "（跳过，不影响启动）");
                continue;
            }
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code sub_ec;
                if (it->is_directory(sub_ec) && !sub_ec) {
                    sub_dirs.push_back(it->path());
                }
            }
            if (ec) {
                warns.push_back("插件目录枚举中断：" + dir_text + "（" + ec.message() +
                                "），已发现的插件仍生效");
            }
        } catch (const std::exception& e) {
            warns.push_back("插件目录枚举异常：" + dir_text + "（" + e.what() + "），已跳过");
            continue;
        } catch (...) {
            warns.push_back("插件目录枚举异常：" + dir_text + "（未知），已跳过");
            continue;
        }

        std::sort(sub_dirs.begin(), sub_dirs.end(),
                  [](const fs::path& a, const fs::path& b) { return to_utf8(a) < to_utf8(b); });

        for (const fs::path& sub : sub_dirs) {
            try {
                const fs::path manifest_path = sub / "manifest.json";
                std::error_code ec;
                if (!fs::is_regular_file(manifest_path, ec) || ec) {
                    // 子目录无 manifest.json：静默跳过（web/plugins 里可能是纯静态插件）
                    continue;
                }
                const std::string manifest_text = to_utf8(manifest_path);
                auto text = file::read_text(manifest_path);
                if (!text) {
                    warns.push_back("插件 manifest 读取失败：" + manifest_text + "（" +
                                    text.error_string() + "）");
                    continue;
                }

                parser::json::json_value root;
                try {
                    root = parser::json::json_value::parse(text.value());
                } catch (const std::exception& e) {
                    warns.push_back("插件 manifest 解析失败：" + manifest_text + "（" + e.what() +
                                    "）");
                    continue;
                } catch (...) {
                    warns.push_back("插件 manifest 解析失败：" + manifest_text + "（未知异常）");
                    continue;
                }
                if (root.is_null() || !root.is_object()) {
                    warns.push_back("插件 manifest 根不是对象：" + manifest_text);
                    continue;
                }

                bool bad_type = false;
                plugin_manifest m;
                m.name = field_string(root, "name", bad_type);
                m.entry = field_string(root, "entry", bad_type);
                m.role = field_string(root, "role", bad_type);
                m.mount = field_string(root, "mount", bad_type);
                m.takeover = normalize_prefix(field_string(root, "takeover", bad_type));
                m.callback = field_string(root, "callback", bad_type);
                m.auth = field_string(root, "auth", bad_type);
                m.source_dir = to_utf8(sub);
                if (m.auth.empty()) {
                    m.auth = "none";   // 预留字段默认值
                }
                if (bad_type) {
                    warns.push_back("插件 manifest 存在非字符串字段（已按空串处理）：" +
                                    manifest_text);
                }
                if (m.name.empty()) {
                    // 无 name 时退回目录名，保证注册表可定位（并告警）
                    m.name = to_utf8(sub.filename());
                    warns.push_back("插件 manifest 缺 name 字段，退回目录名 " + m.name + "：" +
                                    manifest_text);
                }
                if (m.role.empty()) {
                    m.role = "user";
                }
                if (m.takeover.empty() && !m.callback.empty()) {
                    warns.push_back("插件 " + m.name + " 配了 callback 但没有 takeover，不接管任何网址");
                }
                if (!m.takeover.empty() && m.callback.empty()) {
                    warns.push_back("插件 " + m.name + " 配了 takeover " + m.takeover +
                                    " 但没有 callback，接管前缀将回 502");
                }

                // ---- entry 文件存在性：缺失只告警，插件仍登记（C8）----
                if (m.entry.empty()) {
                    warns.push_back("插件 " + m.name + " 缺 entry 字段（入口未知）");
                } else {
                    const fs::path entry_path = sub / path_from_utf8(m.entry);
                    std::error_code entry_ec;
                    m.entry_present = fs::is_regular_file(entry_path, entry_ec) && !entry_ec;
                    if (!m.entry_present) {
                        warns.push_back("插件 " + m.name + " 的 entry 文件缺失：" +
                                        to_utf8(entry_path) + "（插件仍登记，功能可能不可用）");
                    }
                }

                // ---- 重名规则（C8）：先扫描到的目录胜出并告警 ----
                if (seen_names.count(m.name) != 0) {
                    warns.push_back("插件重名 " + m.name + "：以先扫描到的目录为准（" +
                                    m.source_dir + " 的版本被丢弃）");
                    continue;
                }
                seen_names.insert(m.name);
                found.push_back(std::move(m));
            } catch (const std::exception& e) {
                warns.push_back("插件扫描异常：" + to_utf8(sub) + "（" + e.what() + "）");
            } catch (...) {
                warns.push_back("插件扫描异常：" + to_utf8(sub) + "（未知异常）");
            }
        }
    }

    std::lock_guard<std::mutex> lock(mutex_);
    plugins_ = std::move(found);
    warnings_ = std::move(warns);
    return warnings_.size();
}

std::vector<plugin_manifest> plugin_registry::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return plugins_;
}

bool plugin_registry::find_by_takeover(const std::string& path, plugin_manifest& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const plugin_manifest* best = nullptr;
    for (const plugin_manifest& m : plugins_) {
        if (m.takeover.empty()) {
            continue;
        }
        if (path.compare(0, m.takeover.size(), m.takeover) != 0) {
            continue;
        }
        // 最长前缀优先（嵌套接管前缀时更具体的胜出）
        if (best == nullptr || m.takeover.size() > best->takeover.size()) {
            best = &m;
        }
    }
    if (best == nullptr) {
        return false;
    }
    out = *best;
    return true;
}

std::vector<std::string> plugin_registry::warnings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return warnings_;
}

std::size_t plugin_registry::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return plugins_.size();
}

std::string plugin_registry::to_json(bool detailed) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string body = "{\"ok\":true,\"scope\":\"";
    body += detailed ? "admin" : "user";
    body += "\",\"count\":" + std::to_string(plugins_.size()) + ",\"plugins\":[";
    for (std::size_t i = 0; i < plugins_.size(); ++i) {
        const plugin_manifest& m = plugins_[i];
        if (i != 0) {
            body += ",";
        }
        body += "{\"name\":\"" + json_escape(m.name) + "\",\"entry\":\"" +
                json_escape(m.entry) + "\",\"role\":\"" + json_escape(m.role) +
                "\",\"mount\":\"" + json_escape(m.mount) + "\",\"takeover\":\"" +
                json_escape(m.takeover) + "\",\"callback\":\"" + json_escape(m.callback) + "\"";
        if (detailed) {
            // admin 全量字段：entry 是否真实存在、来源目录、预留 auth、管理地址
            body += ",\"entry_present\":";
            body += m.entry_present ? "true" : "false";
            body += ",\"auth\":\"" + json_escape(m.auth) + "\",\"source_dir\":\"" +
                    json_escape(m.source_dir) + "\"";
            body += ",\"admin_url\":\"/admin/plugins\"";
        }
        body += "}";
    }
    body += "]";
    if (detailed) {
        // C10：admin 额外获得管理地址（token 治理 + 插件只读详版）
        body += ",\"admin_endpoints\":[\"/admin\",\"/admin/tokens\",\"/admin/sessions\","
                "\"/admin/audit\",\"/admin/plugins\"]";
    }
    body += "}";
    return body;
}

} // namespace gateway
