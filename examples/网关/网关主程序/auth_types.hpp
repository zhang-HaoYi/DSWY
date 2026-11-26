/**
 * @file auth_types.hpp
 * @brief T4 鉴权与 token 治理的纯数据类型（无 JSON / 无网络头依赖）
 *
 * 设计要点（方案 C5/C6 + 第四节裁定）：
 *   - 台账条目**扁平化**：一个条目 = 一个 token，用户名/角色/密码哈希四元组随条目携带。
 *     同一用户可有多个 token（admin 追加签发），登录时取该用户的首个条目校验密码。
 *     这样「用户名/哈希四元组/token/签发时间/过期时间/状态/配额」全部落在同一条目里，
 *     台账字段完整性一目了然（T4 质量门第 10 项）。
 *   - 一切鉴权最终以**台账里的 token** 为准（C6）：cookie 只是「随机会话 id → 用户名 +
 *     token」的服务端内存索引，绝不把用户名当 cookie 值。
 *   - token 明文入台账（方案风险节已接受），但审计日志只出现掩码 token_mask()。
 * 本头文件为纯声明/内联，不含 JSON 头（C12 不适用于本文件，但保持干净）。
 */
#pragma once

#include <cstddef>
#include <string>

namespace gateway {

/// 会话 cookie 名（值是随机会话 id，不是用户名 —— C6）
constexpr const char* k_session_cookie = "gw_session";

/// PBKDF2-HMAC-SHA256 参数（落盘四元组：algo / iterations / salt / hash）
constexpr const char* k_password_algo = "pbkdf2-hmac-sha256";
constexpr int k_password_iterations = 120000;
constexpr std::size_t k_password_salt_bytes = 16;   ///< 16 字节随机盐
constexpr std::size_t k_password_hash_bytes = 32;   ///< SHA-256 输出 32 字节

/// 用户角色（C10：admin/user 分层）
enum class user_role {
    user = 0,
    admin = 1
};

/// token 状态（方案：active/revoked）
enum class token_status {
    active = 0,
    revoked = 1
};

/// 鉴权来源轨（C6 双轨）
enum class auth_source {
    none = 0,
    cookie = 1,
    bearer = 2
};

/// 鉴权判定
enum class auth_decision {
    ok = 0,          ///< 通过
    unauthorized = 1,///< 401（无凭证/格式非法/token 不在台账/已吊销/已过期）
    forbidden = 2,   ///< 403（角色不足）
    rate_limited = 3,///< 429（固定窗口超配额）
    unavailable = 4  ///< 503（台账损坏或不可读 —— C7 降级，绝不崩溃）
};

inline const char* role_to_string(user_role role) {
    return role == user_role::admin ? "admin" : "user";
}

inline const char* status_to_string(token_status status) {
    return status == token_status::active ? "active" : "revoked";
}

inline const char* source_to_string(auth_source source) {
    switch (source) {
        case auth_source::cookie: return "cookie";
        case auth_source::bearer: return "bearer";
        case auth_source::none:
        default: return "none";
    }
}

inline user_role role_from_string(const std::string& text) {
    return text == "admin" ? user_role::admin : user_role::user;
}

inline token_status status_from_string(const std::string& text) {
    return text == "revoked" ? token_status::revoked : token_status::active;
}

/// 台账条目（一个 token 一条；字段与方案「JSON 台账」清单一一对应）
struct ledger_entry {
    std::string username;                       ///< 用户名
    user_role role = user_role::user;           ///< 角色（默认 user）
    std::string password_algo = k_password_algo;///< 哈希算法（四元组 1）
    int password_iterations = k_password_iterations; ///< 迭代次数（四元组 2）
    std::string password_salt;                  ///< 盐（hex，四元组 3）
    std::string password_hash;                  ///< 哈希（hex，四元组 4）
    std::string token;                          ///< sk- + 32 位可打印字符（明文，方案已接受）
    long long issued_at = 0;                    ///< 签发时间（epoch 秒）
    long long expires_at = 0;                   ///< 过期时间（epoch 秒；<=0 表示不过期）
    token_status status = token_status::active; ///< 状态
    long long revoked_at = 0;                   ///< 吊销时间（0 = 未吊销）
    int quota_per_minute = 120;                 ///< 每 token 每分钟配额（固定窗口）
};

/// 鉴权通过后的身份（请求线程内使用）
struct auth_identity {
    std::string username;
    user_role role = user_role::user;
    std::string token;        ///< 台账中的权威 token
    std::string session_id;   ///< cookie 轨命中的会话 id（bearer 轨为空）
    auth_source source = auth_source::none;
    long long expires_at = 0;
    int quota_per_minute = 120;
};

/// 鉴权结果（decision 决定 HTTP 语义，detail 供审计/排障）
struct auth_result {
    auth_decision decision = auth_decision::unauthorized;
    auth_identity identity;
    std::string detail;
};

/**
 * @brief token 掩码：sk-abc…yz（前 5 + 省略号 + 后 2）
 *
 * 审计日志**必须**用它（方案：审计里 token 必须掩码）；台账里仍存明文。
 * 过短的串整体替换为 "***"，避免泄露。
 */
inline std::string token_mask(const std::string& token) {
    if (token.empty()) {
        return std::string("(none)");
    }
    if (token.size() <= 8) {
        return std::string("***");
    }
    return token.substr(0, 5) + "\xE2\x80\xA6" + token.substr(token.size() - 2);
}

} // namespace gateway
