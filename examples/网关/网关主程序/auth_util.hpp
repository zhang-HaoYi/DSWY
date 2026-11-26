/**
 * @file auth_util.hpp
 * @brief T4 通用小工具：时间、常量时间 token 比较、JSON 转义、cookie 解析、IP 提取
 *
 * 全部 inline，无需改 CMakeLists.txt。
 * - token 比较**只用** uid::sk_token_equal（C6/T1 常量时间），网关侧不自研比较；
 * - 时间统一 epoch 秒（台账 issued_at/expires_at、限流窗口、审计 ts 都用它）；
 * - 本文件不含 JSON 头，避免 C12 混包含风险。
 */
#pragma once

#include <chrono>
#include <cstddef>
#include <ctime>
#include <string>

#include "auth_types.hpp"
#include "id/uid.hpp"                          // sk_token_equal / is_valid_sk_token（C13）
#include "network/core/http_request.hpp"       // request / headers_type（只读工具，不解析 JSON）

namespace gateway {

/// 当前时间（epoch 秒）
inline long long now_epoch_seconds() {
    return static_cast<long long>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

/// epoch 秒 → ISO-8601 本地时间（YYYY-MM-DDTHH:MM:SS；审计与展示用，失败回显数字）
inline std::string format_epoch(long long epoch_seconds) {
    if (epoch_seconds <= 0) {
        return std::string();
    }
    const std::time_t t = static_cast<std::time_t>(epoch_seconds);
    std::tm tm_buf{};
#ifdef _WIN32
    if (localtime_s(&tm_buf, &t) != 0) {
        return std::to_string(epoch_seconds);
    }
#else
    if (localtime_r(&t, &tm_buf) == nullptr) {
        return std::to_string(epoch_seconds);
    }
#endif
    char buf[32] = {0};
    if (std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm_buf) == 0) {
        return std::to_string(epoch_seconds);
    }
    return std::string(buf);
}

/**
 * @brief token 常量时间比较（唯一入口：uid::sk_token_equal）
 *
 * 禁止在网关内写 `a == b` 比较 token（T4 硬性：常量时间比较）。
 */
inline bool uid_token_equal(const std::string& lhs, const std::string& rhs) {
    return uid::sk_token_equal(lhs, rhs);
}

/**
 * @brief JSON 字符串转义（含 " \ 与控制字符；审计 JSONL / 响应体拼接用）
 *
 * 用于**手工拼接** JSON 的场景（避免为此再引入 json_value 依赖）。
 * 非 ASCII 字节原样保留（UTF-8 直接合法）。
 */
inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    static const char* k_hex = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(k_hex[(c >> 4) & 0x0F]);
                    out.push_back(k_hex[c & 0x0F]);
                } else {
                    out.push_back(ch);
                }
                break;
        }
    }
    return out;
}

/// 小写化（ASCII；header 名大小写不敏感查找用）
inline std::string ascii_lower(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

/**
 * @brief 在 headers 里按大小写不敏感名取头值（库的 headers 是 std::map<less<>>）
 * @return 找到返回值；未找到返回空串
 */
inline std::string find_header(const network::http::headers_type& headers, const std::string& name) {
    auto it = headers.find(name);
    if (it != headers.end()) {
        return it->second;
    }
    const std::string lower = ascii_lower(name);
    for (const auto& kv : headers) {
        if (ascii_lower(kv.first) == lower) {
            return kv.second;
        }
    }
    return std::string();
}

/**
 * @brief 从 Cookie 头解析指定 cookie 值
 * @param cookie_header "Cookie: a=1; b=2" 的值部分
 * @param name 目标 cookie 名
 * @return 值；不存在返回空串
 */
inline std::string parse_cookie(const std::string& cookie_header, const std::string& name) {
    std::size_t i = 0;
    while (i < cookie_header.size()) {
        std::size_t end = cookie_header.find(';', i);
        if (end == std::string::npos) {
            end = cookie_header.size();
        }
        std::string pair = cookie_header.substr(i, end - i);
        // 去前导空格
        std::size_t begin = pair.find_first_not_of(" \t");
        if (begin != std::string::npos) {
            pair = pair.substr(begin);
        }
        const std::size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            std::string key = pair.substr(0, eq);
            std::string value = pair.substr(eq + 1);
            std::size_t key_end = key.find_last_not_of(" \t");
            if (key_end != std::string::npos) {
                key = key.substr(0, key_end + 1);
            }
            if (key == name) {
                return value;
            }
        }
        i = end + 1;
    }
    return std::string();
}

/**
 * @brief 客户端 IP（审计字段）
 *
 * 库的 http_server 未把对端地址放进 request，因此取 X-Forwarded-For 首个地址；
 * 缺失时记 "unknown"（不猜测、不伪造）。
 */
inline std::string client_ip(const network::http::request& req) {
    const std::string forwarded = find_header(req.headers, "X-Forwarded-For");
    if (!forwarded.empty()) {
        const std::size_t comma = forwarded.find(',');
        std::string first = comma == std::string::npos ? forwarded : forwarded.substr(0, comma);
        std::size_t begin = first.find_first_not_of(" \t");
        if (begin != std::string::npos) {
            first = first.substr(begin);
        }
        std::size_t end = first.find_last_not_of(" \t");
        if (end != std::string::npos) {
            first = first.substr(0, end + 1);
        }
        if (!first.empty()) {
            return first;
        }
    }
    const std::string real_ip = find_header(req.headers, "X-Real-IP");
    return real_ip.empty() ? std::string("unknown") : real_ip;
}

/// 请求 path（剥离 query/fragment，未解码原样）
inline std::string request_path_only(const network::http::request& req) {
    std::string raw = req.url_;
    const std::size_t cut = raw.find_first_of("?#");
    if (cut != std::string::npos) {
        raw.erase(cut);
    }
    return raw;
}

/**
 * @brief 百分号解码（URL 段用）
 *
 * ⚠ 必要性（T4 实测踩中）：token 的 32 位随机体取自 0x21-0x7E，**包含** `#` `&` `%`
 * `/` `?` 等 URL 保留字符。若把 token 直接拼进路径（如 DELETE /admin/tokens/<token>），
 * 客户端不做百分号编码时 `#` 会截断 URL、`&` 会串成新参数 —— 实测导致吊销请求失效。
 * 因此路径里的 token 段必须由客户端百分号编码，服务端在这里解码还原。
 * 非法 % 序列按字面量保留（不报错，交由后续「token 不在台账」判定）。
 */
inline std::string percent_decode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    auto hex = [](char h) -> int {
        if (h >= '0' && h <= '9') return h - '0';
        if (h >= 'a' && h <= 'f') return h - 'a' + 10;
        if (h >= 'A' && h <= 'F') return h - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            const int hi = hex(in[i + 1]);
            const int lo = hex(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

/**
 * @brief 百分号编码（仅保留 RFC 3986 unreserved：A-Z a-z 0-9 - . _ ~）
 *
 * 用于文档/测试示例构造 `/admin/tokens/<encoded>`；服务端不需要它。
 */
inline std::string percent_encode(const std::string& in) {
    static const char* k_hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() * 3);
    for (const char ch : in) {
        const unsigned char c = static_cast<unsigned char>(ch);
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
                                c == '~';
        if (unreserved) {
            out.push_back(ch);
        } else {
            out.push_back('%');
            out.push_back(k_hex[(c >> 4) & 0x0F]);
            out.push_back(k_hex[c & 0x0F]);
        }
    }
    return out;
}

/**
 * @brief 审计用路由：把路径里携带的 token 段替换为占位符
 *
 * ⚠ 必要性（T4 实测踩中）：管理接口形如 `/admin/tokens/<token>`，token 可能以百分号
 * 编码形式出现在 URL 里（编码后仍是可还原的 token）。审计若原样记录 route 字段，
 * 就等于把 token 明文写进审计日志 —— 违反「审计里 token 必须掩码」。
 * 故审计统一记 `/admin/tokens/{token}`，真实 token 只以 token_mask 形式出现。
 */
inline std::string audit_route(const network::http::request& req) {
    std::string path = request_path_only(req);
    const std::string prefix = "/admin/tokens/";
    if (path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0) {
        return prefix + "{token}";
    }
    return path;
}

} // namespace gateway
