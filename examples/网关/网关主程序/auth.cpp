/**
 * @file auth.cpp
 * @brief T4 鉴权治理实现：注册/登录/登出/双轨中间件/角色门禁/管理路由表/首启 admin
 *
 * 硬性落实（方案 C5/C6/C10 + T4 指令）：
 *   1) 注册：用户名 + 密码 → uid::generate_sk_token() 生成 sk-35 入台账，角色默认 user；
 *   2) 登录：校验密码（PBKDF2 四元组）→ 建随机会话 id（cookie 值，绝不用用户名）→
 *      同时把台账 token 回给客户端（Bearer 用）；
 *   3) 双轨：Authorization: Bearer <token> 优先，其次 Cookie 会话索引；
 *      两条轨最后都落到**台账 token** 判定（C6）；
 *   4) 过期（expires_at <= now）→ 401；吊销 → 401，且会话索引同步清理 ⇒ 双轨同时失效；
 *   5) 固定窗口限流 → 429；角色不足 → 403；台账降级 → 503（C7）；
 *   6) 审计 JSONL 每次动作一条（token 掩码）；
 *   7) 管理路由表 = 显式注册点（C10 预留扩充接口）；
 *   8) 首启无 admin 且 admin_bootstrap → 生成 admin token 并 std::cout 打印
 *      （运行期非退出路径，C2 不禁止；仍用 cout 以保证「双击运行也能看见」）。
 *
 * C12：本 TU 不含任何 JSON 头（台账 JSON 只在 ledger.cpp）。
 */

#include "auth.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "auth_util.hpp"        // now_epoch_seconds / find_header / parse_cookie / json_escape
#include "file/path.hpp"        // get_executable_path（T8 控制文件定位 = exe 目录）
#include "local_control.hpp"    // T8 控制令牌轨（gateway.ctl 本机凭据，C2/C4）
#include "message/print.hpp"    // 运行期日志（非退出路径）
#include "password_hash.hpp"    // PBKDF2 / random_secret

namespace gateway {
namespace {

// ==================== 响应构造小工具 ====================

network::http::response json_response(int status, const std::string& body) {
    network::http::response resp;
    resp.status_code = status;
    resp.reason_phrase = network::http::default_reason_phrase(status);
    resp.headers["Content-Type"] = "application/json; charset=utf-8";
    resp.headers["Cache-Control"] = "no-cache";
    resp.body = body;
    return resp;
}

/// 统一错误响应：{"ok":false,"error":"..."}
network::http::response error_response(int status, const std::string& code,
                                       const std::string& message) {
    return json_response(status, "{\"ok\":false,\"error\":\"" + json_escape(code) +
                                     "\",\"message\":\"" + json_escape(message) + "\"}");
}

/// 401 附带 WWW-Authenticate（HTTP 语义完整）
network::http::response unauthorized_response(const std::string& message) {
    network::http::response resp = error_response(401, "unauthorized", message);
    resp.headers["WWW-Authenticate"] = "Bearer realm=\"gateway\"";
    return resp;
}

/// 429 附带 Retry-After（固定窗口，最多等 60 秒）
network::http::response rate_limited_response(int quota) {
    network::http::response resp =
        error_response(429, "rate_limited",
                       "超过每 token 每分钟配额（" + std::to_string(quota) + " 次），请稍后重试");
    resp.headers["Retry-After"] = "60";
    return resp;
}

/// 503（台账降级，C7：明确 5xx 而非崩溃）
network::http::response unavailable_response(const std::string& reason) {
    return error_response(503, "ledger_unavailable",
                          "鉴权台账不可用（" + reason + "），请检查台账文件后重试");
}

// ==================== 请求体 JSON 字段提取（手工解析，不引入 JSON 头） ====================

/**
 * @brief 从 JSON 文本里取顶层字符串字段（极简解析，专供注册/登录这类扁平请求体）
 *
 * 为什么不用 json_value：C12 只限制「json_value.h 与 json_parser.h 不得同 TU」，
 * 技术上 auth.cpp 可以包含 json_value.h；但这里只需 2-3 个扁平字段，且要同时支持
 * application/json 与 application/x-www-form-urlencoded 两种提交方式（登录页表单），
 * 用统一的轻量提取更省事，也让本 TU 完全无 JSON 依赖（C12 零风险）。
 *
 * 支持的输入形态：
 *   - JSON 对象：{"username":"a","password":"b"}
 *   - 表单：username=a&password=b（登录页 <form> 默认提交方式）
 * @return 找到返回值；未找到返回空串（字段存在但值为空串时返回空串，由调用方判空）
 */
std::string extract_field(const std::string& body, const std::string& key) {
    if (body.empty() || key.empty()) {
        return std::string();
    }

    // ---- 形态 1：JSON 对象 ----
    const std::size_t body_start = body.find_first_not_of(" \t\r\n");
    if (body_start != std::string::npos && body[body_start] == '{') {
        const std::string needle = "\"" + key + "\"";
        std::size_t pos = body.find(needle);
        while (pos != std::string::npos) {
            std::size_t cursor = pos + needle.size();
            cursor = body.find_first_not_of(" \t\r\n", cursor);
            if (cursor == std::string::npos || body[cursor] != ':') {
                pos = body.find(needle, pos + needle.size());
                continue;
            }
            ++cursor;
            cursor = body.find_first_not_of(" \t\r\n", cursor);
            if (cursor == std::string::npos) {
                return std::string();
            }
            if (body[cursor] == '"') {
                // 字符串值：按 JSON 转义规则解到闭合引号
                std::string value;
                for (std::size_t i = cursor + 1; i < body.size(); ++i) {
                    const char c = body[i];
                    if (c == '"') {
                        return value;
                    }
                    if (c == '\\' && i + 1 < body.size()) {
                        const char next = body[i + 1];
                        switch (next) {
                            case 'n': value.push_back('\n'); break;
                            case 'r': value.push_back('\r'); break;
                            case 't': value.push_back('\t'); break;
                            case 'b': value.push_back('\b'); break;
                            case 'f': value.push_back('\f'); break;
                            case '"': value.push_back('"');  break;
                            case '\\': value.push_back('\\'); break;
                            case '/': value.push_back('/');  break;
                            case 'u': {
                                // \uXXXX → 单码点 UTF-8（与库 json_value 同策略：不合并代理对）
                                if (i + 5 >= body.size()) {
                                    return value;
                                }
                                auto hex = [](char h) -> int {
                                    if (h >= '0' && h <= '9') return h - '0';
                                    if (h >= 'a' && h <= 'f') return h - 'a' + 10;
                                    if (h >= 'A' && h <= 'F') return h - 'A' + 10;
                                    return -1;
                                };
                                int code = 0;
                                bool ok_hex = true;
                                for (std::size_t k = 0; k < 4; ++k) {
                                    const int nib = hex(body[i + 2 + k]);
                                    if (nib < 0) { ok_hex = false; break; }
                                    code = (code << 4) | nib;
                                }
                                if (ok_hex) {
                                    if (code < 0x80) {
                                        value.push_back(static_cast<char>(code));
                                    } else if (code < 0x800) {
                                        value.push_back(static_cast<char>(0xC0 | (code >> 6)));
                                        value.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                                    } else {
                                        value.push_back(static_cast<char>(0xE0 | (code >> 12)));
                                        value.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                                        value.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                                    }
                                }
                                i += 4;
                                break;
                            }
                            default: value.push_back(next); break;
                        }
                        ++i;  // 跳过被转义的字符
                        continue;
                    }
                    value.push_back(c);
                }
                return value;  // 未闭合：返回已收内容
            }
            // 非字符串（数字/布尔）：取到 , } 空白 为止
            std::size_t end = cursor;
            while (end < body.size() && body[end] != ',' && body[end] != '}' &&
                   body[end] != ' ' && body[end] != '\r' && body[end] != '\n' &&
                   body[end] != '\t') {
                ++end;
            }
            return body.substr(cursor, end - cursor);
        }
        return std::string();
    }

    // ---- 形态 2：application/x-www-form-urlencoded ----
    const std::string needle = key + "=";
    std::size_t i = 0;
    while (i < body.size()) {
        std::size_t end = body.find('&', i);
        if (end == std::string::npos) {
            end = body.size();
        }
        const std::string pair = body.substr(i, end - i);
        if (pair.compare(0, needle.size(), needle) == 0) {
            std::string value = pair.substr(needle.size());
            // 百分号解码 + '+' → 空格
            std::string decoded;
            decoded.reserve(value.size());
            for (std::size_t k = 0; k < value.size(); ++k) {
                if (value[k] == '+') {
                    decoded.push_back(' ');
                } else if (value[k] == '%' && k + 2 < value.size()) {
                    auto hex = [](char h) -> int {
                        if (h >= '0' && h <= '9') return h - '0';
                        if (h >= 'a' && h <= 'f') return h - 'a' + 10;
                        if (h >= 'A' && h <= 'F') return h - 'A' + 10;
                        return -1;
                    };
                    const int hi = hex(value[k + 1]);
                    const int lo = hex(value[k + 2]);
                    if (hi >= 0 && lo >= 0) {
                        decoded.push_back(static_cast<char>((hi << 4) | lo));
                        k += 2;
                    } else {
                        decoded.push_back(value[k]);
                    }
                } else {
                    decoded.push_back(value[k]);
                }
            }
            return decoded;
        }
        i = end + 1;
    }
    return std::string();
}

/// 用户名合法性：1-32 字符，仅 ASCII 字母数字与 _ - .
bool valid_username(const std::string& name) {
    if (name.empty() || name.size() > 32) {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// 密码强度下限：>= 6 字符（方案未定强度，取最小可用值，避免空密码）
bool valid_password(const std::string& password) {
    return password.size() >= 6 && password.size() <= 256;
}

/// 从 Cookie 头提取会话 id（cookie 值 = 随机会话 id，C6）
std::string session_from_request(const network::http::request& req) {
    const std::string cookie_header = find_header(req.headers, "Cookie");
    if (cookie_header.empty()) {
        return std::string();
    }
    return parse_cookie(cookie_header, k_session_cookie);
}

/// 从 Authorization 头提取 Bearer token
std::string bearer_from_request(const network::http::request& req) {
    const std::string auth = find_header(req.headers, "Authorization");
    if (auth.size() <= 7) {
        return std::string();
    }
    const std::string scheme = ascii_lower(auth.substr(0, 7));
    if (scheme != "bearer ") {
        return std::string();
    }
    std::size_t begin = auth.find_first_not_of(" \t", 7);
    if (begin == std::string::npos) {
        return std::string();
    }
    std::size_t end = auth.find_last_not_of(" \t");
    return auth.substr(begin, end - begin + 1);
}

/// 会话 cookie 的浏览器侧有效期（秒），同时作为服务端会话 TTL 的上限（修复轮 5）
constexpr long long k_session_max_age_seconds = 86400;

/// Set-Cookie 值（HttpOnly + SameSite=Lax + Path=/；本期 HTTP 不加 Secure）
std::string session_cookie_header(const std::string& session_id) {
    return std::string(k_session_cookie) + "=" + session_id +
           "; Path=/; HttpOnly; SameSite=Lax; Max-Age=" +
           std::to_string(k_session_max_age_seconds);
}

/// 清除 cookie（登出）
std::string clear_cookie_header() {
    return std::string(k_session_cookie) + "=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0";
}

} // namespace

// ==================== admin_route_table ====================

void admin_route_table::add_route(const std::string& path, const std::string& method,
                                 const std::string& summary, admin_handler_fn handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    admin_route_entry entry;
    entry.path = path;
    entry.method = method;
    entry.summary = summary;
    entry.handler = std::move(handler);
    routes_.push_back(std::move(entry));
}

std::vector<admin_route_entry> admin_route_table::entries() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return routes_;
}

namespace {

/// 模板匹配：pattern 中 {name} 段匹配任意非 '/' 段
bool match_pattern(const std::string& pattern, const std::string& path,
                   std::map<std::string, std::string>& params) {
    params.clear();
    std::size_t pi = 0;
    std::size_t si = 0;
    while (pi < pattern.size()) {
        const std::size_t open = pattern.find('{', pi);
        if (open == std::string::npos) {
            // 剩余部分必须完全相同
            if (pattern.compare(pi, std::string::npos, path, si, std::string::npos) != 0) {
                return false;
            }
            return pattern.size() - pi == path.size() - si;
        }
        const std::size_t close = pattern.find('}', open);
        if (close == std::string::npos) {
            return false;
        }
        const std::string literal = pattern.substr(pi, open - pi);
        if (path.compare(si, literal.size(), literal) != 0) {
            return false;
        }
        si += literal.size();
        const std::size_t slash = path.find('/', si);
        const std::string value =
            slash == std::string::npos ? path.substr(si) : path.substr(si, slash - si);
        if (value.empty()) {
            return false;
        }
        params[pattern.substr(open + 1, close - open - 1)] = value;
        si += value.size();
        pi = close + 1;
    }
    return si == path.size();
}

} // namespace

network::http::response admin_route_table::dispatch(const network::http::request& req,
                                                    const auth_identity& admin,
                                                    std::map<std::string, std::string>& params) const {
    params.clear();
    const std::string path = request_path_only(req);
    const std::string want = ascii_lower(network::http::method_to_string(req.method_));

    std::vector<admin_route_entry> snapshot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot = routes_;
    }

    bool path_matched = false;
    for (const admin_route_entry& entry : snapshot) {
        std::map<std::string, std::string> captured;
        if (!match_pattern(entry.path, path, captured)) {
            continue;
        }
        path_matched = true;
        if (ascii_lower(entry.method) != want) {
            continue;
        }
        params = std::move(captured);
        if (!entry.handler) {
            continue;
        }
        return entry.handler(req, admin);
    }

    network::http::response resp;
    if (path_matched) {
        // 路径存在但方法不符：405 + Allow（把该路径允许的方法全列出来）
        std::string allow;
        for (const admin_route_entry& entry : snapshot) {
            std::map<std::string, std::string> ignored;
            if (match_pattern(entry.path, path, ignored)) {
                if (!allow.empty()) {
                    allow += ", ";
                }
                allow += entry.method;
            }
        }
        resp = error_response(405, "method_not_allowed", "管理接口不支持该 HTTP 方法");
        if (!allow.empty()) {
            resp.headers["Allow"] = allow;
        }
        return resp;
    }
    // status_code == 0 表示未命中（调用方转 404）
    resp.status_code = 0;
    return resp;
}

// ==================== auth_service ====================

auth_service::auth_service(const gateway_config& cfg) : cfg_(cfg) {}

void auth_service::initialize() {
    warnings_.clear();

    // ---- 台账加载（C7：损坏/不可读只告警，进程照常启动）----
    std::string ledger_warning;
    const ledger_load_status status = ledger_.load(cfg_.ledger_path, ledger_warning);
    if (!ledger_warning.empty()) {
        warnings_.push_back(ledger_warning);
        LOG_WARN("鉴权: {}", ledger_warning);
    }
    if (status == ledger_load_status::missing) {
        LOG_INFO("鉴权: 台账不存在（{}），按全新台账启动", cfg_.ledger_path);
    } else if (status == ledger_load_status::ok) {
        LOG_INFO("鉴权: 台账已加载（{}），条目 {} 条", cfg_.ledger_path,
                 ledger_.snapshot().size());
    }

    // ---- 审计路径 ----
    audit_.set_path(cfg_.audit_path);

    // ---- 密码哈希可用性（构建未启用 OpenSSL 时明确告警，不静默降级）----
    if (!password_hash_available()) {
        const std::string reason = password_hash_unavailable_reason();
        warnings_.push_back(reason + "；注册/登录将返回 503（不降级为加盐 SHA-256）");
        LOG_ERROR("鉴权: {}；注册/登录将返回 503", reason);
    }

    // ---- 管理路由表装载（C10 预留扩充接口）----
    register_default_admin_routes();

    // ---- 首启 admin bootstrap ----
    bootstrap_admin_if_needed();
}

std::vector<std::string> auth_service::warnings() const {
    return warnings_;
}

std::string auth_service::bootstrap_admin_token() const {
    return bootstrap_admin_token_;
}

// ==================== 首启 admin bootstrap ====================

void auth_service::bootstrap_admin_if_needed() {
    bootstrap_admin_token_.clear();
    if (!cfg_.admin_bootstrap) {
        return;
    }
    if (ledger_.degraded()) {
        LOG_WARN("鉴权: 台账降级中，跳过首启 admin 自动签发（避免覆盖原始文件）");
        return;
    }
    if (ledger_.has_active_admin()) {
        return;  // 已有可用 admin，不重复签发
    }
    if (!password_hash_available()) {
        LOG_WARN("鉴权: 密码哈希不可用，跳过首启 admin 自动签发");
        return;
    }

    // 首启 admin 的用户名固定 admin；密码随机生成后**不落盘明文**（只存四元组），
    // 控制台打印 token（不是密码）—— 用户后续可用该 token 走 Bearer 管理接口。
    const std::string username = "admin";
    ledger_entry entry;
    entry.username = username;
    entry.role = user_role::admin;
    entry.quota_per_minute = cfg_.rate_limit_per_minute;

    const std::string initial_password = random_secret(24);
    if (initial_password.size() != 24) {
        LOG_WARN("鉴权: 首启 admin 随机密码派生失败（熵源不可用），跳过自动签发");
        return;
    }
    std::string err;
    if (!make_password_material(initial_password, entry, err)) {
        LOG_WARN("鉴权: 首启 admin 密码哈希失败（{}），跳过自动签发", err);
        return;
    }

    entry.token = uid::generate_sk_token();
    if (!uid::is_valid_sk_token(entry.token)) {
        LOG_WARN("鉴权: 首启 admin token 生成失败（熵源不可用），跳过自动签发");
        return;
    }

    const long long now = now_epoch_seconds();
    entry.issued_at = now;
    entry.expires_at = cfg_.token_ttl_seconds > 0 ? now + cfg_.token_ttl_seconds : 0;
    entry.status = token_status::active;

    if (ledger_.username_exists(username)) {
        // 台账里已有 admin 用户但全是 revoked/过期：追加一条新 token（同一用户多 token）
        LOG_WARN("鉴权: 台账已有用户名 admin 但无 active admin 条目，追加签发新 admin token");
    }
    if (!ledger_.add_entry(entry, err)) {
        LOG_WARN("鉴权: 首启 admin 台账写入失败（{}），未签发", err);
        return;
    }

    bootstrap_admin_token_ = entry.token;

    // C2：这是**运行期**（启动成功后、收到信号之前），不是退出路径，
    // 方案 C2 不禁止运行期 cout。用 std::cout 是为了「双击 exe / 无人读日志管道」时
    // 用户仍能在控制台直接看到首启 admin token（挂账 9：MES 的 |INF| 只到 stdout
    // 且文件日志只落 |LOG| 级，若走 LOG_INFO 用户可能完全看不到）。
    std::cout << "================================================================" << std::endl;
    std::cout << "首启 admin 已签发（台账无 admin，admin_bootstrap=true）" << std::endl;
    std::cout << "  用户名: admin" << std::endl;
    std::cout << "  token : " << entry.token << std::endl;
    std::cout << "  有效期: " << cfg_.token_ttl_seconds << " 秒" << std::endl;
    std::cout << "  用法  : Authorization: Bearer " << entry.token << std::endl;
    std::cout << "  台账  : " << cfg_.ledger_path << "（token 明文，密码仅存四元组）"
              << std::endl;
    std::cout << "  请立即保存该 token；它不会再次打印（台账里可查，但请勿泄露）"
              << std::endl;
    std::cout << "================================================================" << std::endl;
    // 同时落一条运行期日志，便于事后从日志文件追溯「何时签发过 admin」
    LOG_INFO("鉴权: 首启 admin 已签发（token 已打印到控制台，审计只记掩码）");

    audit_.append(username, entry.token, "local", "admin.bootstrap", "ok", "/admin",
                  "首启自动签发 admin token");
}

// ==================== 双轨凭据提取 ====================

bool auth_service::extract_credential(const network::http::request& req, std::string& token,
                                      std::string& username_hint, std::string& session_id,
                                      auth_source& source) {
    token.clear();
    username_hint.clear();
    session_id.clear();
    source = auth_source::none;

    // ---- 轨 1：Authorization: Bearer <token>（优先，无状态）----
    const std::string bearer = bearer_from_request(req);
    if (!bearer.empty()) {
        token = bearer;
        source = auth_source::bearer;
        return true;
    }

    // ---- 轨 2：Cookie 会话索引（会话 id → 用户名 + token）----
    // ⚠ cookie 值是随机会话 id，不是用户名；伪造用户名当 cookie 一定查不到会话（C6）
    const std::string sid = session_from_request(req);
    if (!sid.empty()) {
        std::string username;
        std::string session_token;
        if (sessions_.lookup(sid, username, session_token)) {
            token = session_token;
            username_hint = username;
            session_id = sid;
            source = auth_source::cookie;
            return true;
        }
        // 会话 id 不在索引里（过期/伪造）→ 仍记为 cookie 轨，token 留空 → 401
        session_id = sid;
        source = auth_source::cookie;
        return false;
    }

    return false;
}

// ==================== 台账 token 判定（过期/吊销/配额） ====================

auth_result auth_service::judge_token(const std::string& token, auth_source source,
                                      const std::string& session_id, const std::string& ip,
                                      const std::string& route) {
    auth_result result;
    result.identity.source = source;
    result.identity.session_id = session_id;

    // ---- 台账降级 → 503（C7：明确 5xx，不崩溃、不误判 401）----
    if (ledger_.degraded()) {
        result.decision = auth_decision::unavailable;
        result.detail = "台账不可用：" + ledger_.degraded_reason();
        audit_.append(std::string(), token, ip, "auth.check", "503", route, result.detail);
        return result;
    }

    // ---- token 格式先校验（uid::is_valid_sk_token，C13）----
    if (!uid::is_valid_sk_token(token)) {
        result.decision = auth_decision::unauthorized;
        result.detail = "token 格式非法";
        audit_.append(std::string(), token, ip, "auth.check", "401", route, result.detail);
        return result;
    }

    // ---- 台账查找（常量时间比较）----
    ledger_entry entry;
    if (!ledger_.find_by_token(token, entry)) {
        result.decision = auth_decision::unauthorized;
        result.detail = "token 不在台账（未签发或已删除）";
        audit_.append(std::string(), token, ip, "auth.check", "401", route, result.detail);
        return result;
    }

    result.identity.username = entry.username;
    result.identity.role = entry.role;
    result.identity.token = entry.token;
    result.identity.expires_at = entry.expires_at;
    result.identity.quota_per_minute =
        entry.quota_per_minute > 0 ? entry.quota_per_minute : cfg_.rate_limit_per_minute;

    // ---- 吊销判定（吊销后两条轨同时失效：会话轨最终也走这里）----
    if (entry.status == token_status::revoked) {
        result.decision = auth_decision::unauthorized;
        result.detail = "token 已吊销";
        // 顺手清理该用户会话，确保 cookie 轨也立刻不可用（C6 双轨同时失效）
        sessions_.erase_user(entry.username);
        audit_.append(entry.username, token, ip, "auth.check", "401", route, result.detail);
        return result;
    }

    // ---- 过期判定 ----
    const long long now = now_epoch_seconds();
    if (entry.expires_at > 0 && now >= entry.expires_at) {
        result.decision = auth_decision::unauthorized;
        result.detail = "token 已过期（" + format_epoch(entry.expires_at) + "）";
        sessions_.erase_user(entry.username);
        audit_.append(entry.username, token, ip, "auth.check", "401", route, result.detail);
        return result;
    }

    // ---- 固定窗口限流（超配额 → 429）----
    int used = 0;
    if (!limiter_.allow(entry.token, result.identity.quota_per_minute, used)) {
        result.decision = auth_decision::rate_limited;
        result.detail = "超配额（" + std::to_string(used) + "/" +
                        std::to_string(result.identity.quota_per_minute) + " 次每分钟）";
        audit_.append(entry.username, token, ip, "auth.check", "429", route, result.detail);
        return result;
    }

    result.decision = auth_decision::ok;
    result.detail = "通过（" + std::string(source_to_string(source)) + " 轨，用量 " +
                    std::to_string(used) + "/" +
                    std::to_string(result.identity.quota_per_minute) + "）";
    return result;
}

auth_result auth_service::authenticate(const network::http::request& req) {
    const std::string ip = client_ip(req);
    const std::string route = audit_route(req);

    std::string token;
    std::string username_hint;
    std::string session_id;
    auth_source source = auth_source::none;
    const bool extracted = extract_credential(req, token, username_hint, session_id, source);

    if (!extracted || token.empty()) {
        auth_result result;
        result.decision = auth_decision::unauthorized;
        result.identity.source = source;
        result.identity.session_id = session_id;
        result.detail = session_id.empty() ? "缺少凭据（Bearer 或会话 Cookie）"
                                           : "会话 id 无效或已失效（伪造/过期）";
        audit_.append(std::string(), token, ip, "auth.check", "401", route, result.detail);
        return result;
    }

    auth_result result = judge_token(token, source, session_id, ip, route);
    // cookie 轨额外核对「会话用户名」与「台账用户名」一致（防索引被篡改/串号）
    if (result.decision == auth_decision::ok && source == auth_source::cookie &&
        !username_hint.empty() && username_hint != result.identity.username) {
        result.decision = auth_decision::unauthorized;
        result.detail = "会话索引与台账用户名不一致";
        sessions_.erase(session_id);
        audit_.append(username_hint, token, ip, "auth.check", "401", route, result.detail);
    }
    return result;
}

// ==================== 审计辅助 ====================

void auth_service::audit_request(const auth_identity& identity, const std::string& action,
                                 const std::string& result, const std::string& route,
                                 const std::string& detail, const std::string& ip) {
    audit_.append(identity.username, identity.token, ip, action, result, route, detail);
}

// ==================== 受保护 handler 包装器 ====================

std::function<network::http::response(const network::http::request&)>
auth_service::make_protected_handler(
    std::function<network::http::response(const network::http::request&,
                                          const auth_identity&)> handler,
    bool require_admin, const std::string& action) {
    // 捕获 this（auth_service 由 server.cpp 以静态生命周期持有，注册期已完成，
    // 请求期只读访问；内部各组件自带锁）
    return [this, handler = std::move(handler), require_admin,
            action](const network::http::request& req) -> network::http::response {
        const std::string ip = client_ip(req);
        const std::string route = audit_route(req);
        const auth_result auth = authenticate(req);
        switch (auth.decision) {
            case auth_decision::unavailable:
                return unavailable_response(auth.detail);
            case auth_decision::unauthorized:
                audit_.append(std::string(), std::string(), ip, action, "401", route,
                              auth.detail);
                return unauthorized_response(auth.detail);
            case auth_decision::rate_limited:
                audit_.append(auth.identity.username, auth.identity.token, ip, action, "429",
                              route, auth.detail);
                return rate_limited_response(auth.identity.quota_per_minute);
            case auth_decision::forbidden:
                audit_.append(auth.identity.username, auth.identity.token, ip, action, "403",
                              route, auth.detail);
                return error_response(403, "forbidden", auth.detail);
            case auth_decision::ok:
            default:
                break;
        }

        if (require_admin && auth.identity.role != user_role::admin) {
            audit_.append(auth.identity.username, auth.identity.token, ip, action, "403", route,
                          "需要 admin 角色（当前 user）");
            return error_response(403, "forbidden", "需要 admin 角色");
        }

        network::http::response resp;
        try {
            resp = handler ? handler(req, auth.identity)
                           : error_response(500, "internal_error", "处理器未注册");
        } catch (const std::exception& e) {
            audit_.append(auth.identity.username, auth.identity.token, ip, action, "500", route,
                          std::string("处理器异常：") + e.what());
            return error_response(500, "internal_error",
                                  std::string("处理器异常：") + e.what());
        } catch (...) {
            audit_.append(auth.identity.username, auth.identity.token, ip, action, "500", route,
                          "处理器异常（未知）");
            return error_response(500, "internal_error", "处理器异常（未知）");
        }

        audit_.append(auth.identity.username, auth.identity.token, ip, action,
                      std::to_string(resp.status_code), route, "受保护路由访问");
        return resp;
    };
}

// ==================== 注册 ====================

network::http::response auth_service::handle_register(const network::http::request& req) {
    const std::string ip = client_ip(req);
    const std::string route = audit_route(req);

    // 修复轮 5：方法门禁。本库 server.get 的 method::get 是「任意方法」通配，
    // 故注册层无法表达「只允许 POST」；server.cpp 因此用 route(..., method::get) 注册
    // /api/register，由这里自己判 req.method_ 并回 405 + Allow（库既有约束，见
    // docs\开发手册\network\08_api_http_server.md）。此前非 POST 会落到 /api/ 兜底 404。
    if (req.method_ != network::http::method::post) {
        network::http::response resp =
            error_response(405, "method_not_allowed", "该接口只接受 POST 方法");
        resp.headers["Allow"] = "POST";
        audit_.append(std::string(), std::string(), ip, "auth.register", "405", route,
                      "方法不允许（仅 POST）");
        return resp;
    }

    // allow_register 开关（T4 质量门 12）
    if (!cfg_.allow_register) {
        audit_.append(std::string(), std::string(), ip, "auth.register", "403", route,
                      "allow_register=false，注册已关闭");
        return error_response(403, "register_disabled", "注册已关闭（allow_register=false）");
    }
    if (ledger_.degraded()) {
        audit_.append(std::string(), std::string(), ip, "auth.register", "503", route,
                      ledger_.degraded_reason());
        return unavailable_response(ledger_.degraded_reason());
    }
    if (!password_hash_available()) {
        return error_response(503, "hash_unavailable", password_hash_unavailable_reason());
    }

    const std::string username = extract_field(req.body, "username");
    const std::string password = extract_field(req.body, "password");
    if (!valid_username(username)) {
        audit_.append(username, std::string(), ip, "auth.register", "400", route,
                      "用户名非法（1-32 位 ASCII 字母数字 _ - .）");
        return error_response(400, "invalid_username",
                              "用户名需为 1-32 位 ASCII 字母、数字、下划线、连字符或点");
    }
    if (!valid_password(password)) {
        audit_.append(username, std::string(), ip, "auth.register", "400", route,
                      "密码长度非法（6-256）");
        return error_response(400, "invalid_password", "密码长度需为 6-256 字符");
    }
    if (ledger_.username_exists(username)) {
        audit_.append(username, std::string(), ip, "auth.register", "409", route,
                      "用户名已存在");
        return error_response(409, "username_exists", "用户名已存在");
    }

    ledger_entry entry;
    entry.username = username;
    entry.role = user_role::user;  // 注册默认 user（admin 只能由 admin 签发）
    entry.quota_per_minute = cfg_.rate_limit_per_minute;

    std::string err;
    if (!make_password_material(password, entry, err)) {
        audit_.append(username, std::string(), ip, "auth.register", "500", route, err);
        return error_response(500, "hash_failed", "密码哈希失败：" + err);
    }

    // token 只由 uid 库生成（C13：网关侧不自研随机）
    entry.token = uid::generate_sk_token();
    if (!uid::is_valid_sk_token(entry.token)) {
        audit_.append(username, std::string(), ip, "auth.register", "503", route,
                      "sk token 生成失败（熵源不可用）");
        return error_response(503, "token_generation_failed",
                              "token 生成失败（安全随机熵源不可用）");
    }

    const long long now = now_epoch_seconds();
    entry.issued_at = now;
    entry.expires_at = cfg_.token_ttl_seconds > 0 ? now + cfg_.token_ttl_seconds : 0;
    entry.status = token_status::active;

    if (!ledger_.add_entry(entry, err)) {
        audit_.append(username, std::string(), ip, "auth.register", "500", route, err);
        return error_response(500, "ledger_write_failed", "台账写入失败：" + err);
    }

    audit_.append(username, entry.token, ip, "auth.register", "201", route,
                  "注册成功并签发 token（角色 user）");
    LOG_INFO("鉴权: 新用户注册 {}（角色 user，token 已入台账）", username);

    std::string body = "{\"ok\":true,\"username\":\"" + json_escape(entry.username) +
                       "\",\"role\":\"" + role_to_string(entry.role) + "\",\"token\":\"" +
                       json_escape(entry.token) + "\",\"issued_at\":\"" +
                       json_escape(format_epoch(entry.issued_at)) + "\",\"expires_at\":\"" +
                       json_escape(format_epoch(entry.expires_at)) + "\",\"quota_per_minute\":" +
                       std::to_string(entry.quota_per_minute) + "}";
    return json_response(201, body);
}

// ==================== 登录 ====================

network::http::response auth_service::handle_login(const network::http::request& req) {
    const std::string ip = client_ip(req);
    const std::string route = audit_route(req);

    if (ledger_.degraded()) {
        audit_.append(std::string(), std::string(), ip, "auth.login", "503", route,
                      ledger_.degraded_reason());
        return unavailable_response(ledger_.degraded_reason());
    }
    if (!password_hash_available()) {
        return error_response(503, "hash_unavailable", password_hash_unavailable_reason());
    }

    const std::string username = extract_field(req.body, "username");
    const std::string password = extract_field(req.body, "password");
    if (username.empty() || password.empty()) {
        audit_.append(username, std::string(), ip, "auth.login", "400", route,
                      "缺少 username 或 password");
        return error_response(400, "missing_credentials", "需要 username 与 password");
    }

    // 修复轮（A1）：同名可以有多条条目（admin 追加签发、吊销后重签），密码各不同。
    // 原实现只取 find_by_username 返回的**单条**（第一条 active），导致「后签发的那条
    // 密码永远登录不了」。现改为：遍历全部同名条目，逐个 verify_password，命中
    // **active 且未过期**者即登录（PBKDF2 逐条校验，条目数由台账规模约束）。
    // 判定优先级保持原语义，不泄露存在性：能登录 → 200；同名条目里存在 active 但密码
    // 不匹配 → 「用户名或密码不正确」；全部已吊销/已过期 → 各自的明确提示；无同名 → 通用 401。
    const std::vector<ledger_entry> candidates = ledger_.find_all_by_username(username);
    if (candidates.empty()) {
        audit_.append(username, std::string(), ip, "auth.login", "401", route,
                      "用户名不存在");
        return unauthorized_response("用户名或密码不正确");
    }

    const long long now_for_login = now_epoch_seconds();
    ledger_entry entry;
    bool have_active = false;     // 同名条目里有 active 且未过期的（密码可能不对）
    bool have_revoked = false;    // 有已吊销的
    bool have_expired = false;    // 有已过期的
    bool matched = false;
    for (const ledger_entry& candidate : candidates) {
        if (candidate.status == token_status::revoked) {
            have_revoked = true;
            continue;
        }
        if (candidate.expires_at > 0 && now_for_login >= candidate.expires_at) {
            have_expired = true;
            continue;
        }
        have_active = true;
        if (!matched && verify_password(password, candidate)) {
            entry = candidate;
            matched = true;
            // 不 break：继续校验没有意义，但保持循环代价可控 —— 直接跳出
            break;
        }
    }
    if (!matched) {
        if (have_active) {
            audit_.append(username, std::string(), ip, "auth.login", "401", route,
                          "密码不正确（同名条目 " + std::to_string(candidates.size()) +
                              " 条，均不匹配）");
            return unauthorized_response("用户名或密码不正确");
        }
        if (have_revoked) {
            audit_.append(username, std::string(), ip, "auth.login", "401", route,
                          "该用户 token 已吊销");
            return unauthorized_response("该账号的 token 已被吊销，请联系管理员");
        }
        if (have_expired) {
            audit_.append(username, std::string(), ip, "auth.login", "401", route,
                          "该用户 token 已过期");
            return unauthorized_response("该账号的 token 已过期，请联系管理员");
        }
        // 兜底（理论上不可达：非 revoked 且无 expires_at 的条目已归入 have_active）
        audit_.append(username, std::string(), ip, "auth.login", "401", route,
                      "该用户无可用 token");
        return unauthorized_response("用户名或密码不正确");
    }

    // 建会话：cookie 值是随机会话 id（C6），索引里映射到用户名 + 台账 token
    // 修复轮 5：服务端会话 TTL = min(该 token 的剩余有效期, 浏览器 Max-Age)。
    // 会话本不该比它索引的 token 活得更久：取 token 的 expires_at 剩余量（admin 用
    // ttl_seconds 短签的 token 也照样得到短会话）；token 无有效期时退回 86400。
    // ⚠ 剩余量 <=0 时不能把 0 传给 create（0 = 永不过期），退化为 1 秒即过期。
    long long session_ttl = k_session_max_age_seconds;
    if (entry.expires_at > 0) {
        session_ttl = std::min(entry.expires_at - now_epoch_seconds(), k_session_max_age_seconds);
        if (session_ttl <= 0) {
            session_ttl = 1;
        }
    }
    const std::string session_id = sessions_.create(entry.username, entry.token, session_ttl);
    if (session_id.empty()) {
        audit_.append(username, std::string(), ip, "auth.login", "503", route,
                      "会话 id 派生失败（熵源不可用）");
        return error_response(503, "session_failed", "会话创建失败（安全随机熵源不可用）");
    }

    audit_.append(entry.username, entry.token, ip, "auth.login", "200", route,
                  "登录成功并建立会话（cookie 值为随机会话 id）");
    LOG_INFO("鉴权: 用户 {} 登录成功（角色 {}）", entry.username, role_to_string(entry.role));

    std::string body = "{\"ok\":true,\"username\":\"" + json_escape(entry.username) +
                       "\",\"role\":\"" + role_to_string(entry.role) + "\",\"token\":\"" +
                       json_escape(entry.token) + "\",\"expires_at\":\"" +
                       json_escape(format_epoch(entry.expires_at)) + "\"}";
    network::http::response resp = json_response(200, body);
    resp.headers["Set-Cookie"] = session_cookie_header(session_id);
    return resp;
}

// ==================== 登出 ====================

network::http::response auth_service::handle_logout(const network::http::request& req) {
    const std::string ip = client_ip(req);
    const std::string route = audit_route(req);
    const std::string sid = session_from_request(req);

    std::string username;
    std::string token;
    bool erased = false;
    if (!sid.empty() && sessions_.lookup(sid, username, token)) {
        erased = sessions_.erase(sid);
    }
    audit_.append(username, token, ip, "auth.logout", erased ? "200" : "401", route,
                  erased ? "会话已销毁（token 仍有效，可继续用 Bearer）"
                         : "无有效会话可销毁");

    network::http::response resp = json_response(
        200, std::string("{\"ok\":true,\"logged_out\":") + (erased ? "true" : "false") + "}");
    resp.headers["Set-Cookie"] = clear_cookie_header();
    return resp;
}

// ==================== /api/me ====================

network::http::response auth_service::handle_me(const network::http::request& req) {
    // 方法门禁（本库 method::get 是任意方法通配，注册层表达不了「只允许 GET」）。
    // 修复轮（A3）：门禁**必须在 authenticate() 之后** —— 口径统一为「未鉴权先 401」。
    // 原实现门禁在前，anon POST /api/me 得到 405（而非 401），与 /api/ 兜底、
    // /admin、受保护 handler 的「无凭据一律 401」不一致。现顺序：
    //   1) 鉴权：anon 任意方法 → 401/429/503（与其它受保护路由完全同语义）；
    //   2) 已鉴权但方法不是 GET/HEAD → 405 + Allow: GET, HEAD。
    const auth_result auth = authenticate(req);
    switch (auth.decision) {
        case auth_decision::unavailable:
            return unavailable_response(auth.detail);
        case auth_decision::unauthorized:
            return unauthorized_response(auth.detail);
        case auth_decision::rate_limited:
            return rate_limited_response(auth.identity.quota_per_minute);
        default:
            break;
    }

    if (req.method_ != network::http::method::get && req.method_ != network::http::method::head) {
        network::http::response resp =
            error_response(405, "method_not_allowed", "该接口只接受 GET/HEAD 方法");
        resp.headers["Allow"] = "GET, HEAD";
        audit_.append(auth.identity.username, auth.identity.token, client_ip(req), "api.me", "405",
                      audit_route(req), "方法不允许（仅 GET/HEAD）");
        return resp;
    }

    std::string body = "{\"ok\":true,\"username\":\"" +
                       json_escape(auth.identity.username) + "\",\"role\":\"" +
                       role_to_string(auth.identity.role) + "\",\"source\":\"" +
                       source_to_string(auth.identity.source) + "\",\"token_masked\":\"" +
                       json_escape(token_mask(auth.identity.token)) + "\",\"expires_at\":\"" +
                       json_escape(format_epoch(auth.identity.expires_at)) +
                       "\",\"quota_per_minute\":" +
                       std::to_string(auth.identity.quota_per_minute) + "}";
    return json_response(200, body);
}

// ==================== /api/ 前缀兜底 ====================

network::http::response auth_service::handle_api_fallback(const network::http::request& req) {
    const std::string ip = client_ip(req);
    const std::string route = audit_route(req);

    // 先鉴权：未鉴权的 /api/* 必须是 401/429/503，绝不能落到静态托管的兜底 404
    // （T4 质量门：/api/ 未鉴权返 401 而非 404，证明 T4 路由注册在静态与兜底之前）。
    const auth_result auth = authenticate(req);
    switch (auth.decision) {
        case auth_decision::unavailable:
            return unavailable_response(auth.detail);
        case auth_decision::unauthorized:
            audit_.append(std::string(), std::string(), ip, "api.unknown", "401", route,
                          auth.detail);
            return unauthorized_response(auth.detail);
        case auth_decision::rate_limited:
            audit_.append(auth.identity.username, auth.identity.token, ip, "api.unknown", "429",
                          route, auth.detail);
            return rate_limited_response(auth.identity.quota_per_minute);
        case auth_decision::forbidden:
        case auth_decision::ok:
        default:
            break;
    }

    // 已鉴权但端点未登记 → 明确 404（JSON，含已知端点清单；T5 的 /api/plugins 会先命中自己的路由）
    audit_.append(auth.identity.username, auth.identity.token, ip, "api.unknown", "404", route,
                  "API 端点未登记");
    return error_response(404, "api_not_found",
                          "API 端点未登记：" + route +
                              "（已知：GET /api/me、POST /api/register、POST /api/login、"
                              "POST /api/logout）");
}

// ==================== 管理路由（C10：显式表 + 预留扩展点） ====================

namespace {

/// 从管理请求里取 JSON/表单字段（复用同一提取器）
std::string admin_field(const network::http::request& req, const std::string& key) {
    return extract_field(req.body, key);
}

/**
 * @brief 从管理请求里取「目标 token」
 *
 * 两种来源（缺一不可，理由见下）：
 *   1) 路径段 `/admin/tokens/<token>` —— 必须**百分号解码**：token 随机体含 `#` `&` `%`
 *      等 URL 保留字符，客户端不编码时 `#` 会截断 URL（T4 实测踩中，吊销请求失效）；
 *   2) 请求体字段 `token` —— 路径不适合携带时的兜底（也便于脚本用 JSON 传）。
 *
 * @return 目标 token；都缺则空串
 */
std::string admin_target_token(const network::http::request& req) {
    const std::string path = request_path_only(req);
    const std::string prefix = "/admin/tokens/";
    if (path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0) {
        const std::string raw = path.substr(prefix.size());
        if (!raw.empty()) {
            return percent_decode(raw);
        }
    }
    return admin_field(req, "token");
}

} // namespace

void auth_service::register_default_admin_routes() {
    // ---- GET /admin：管理索引（列出全部登记的管理接口 + 台账摘要）----
    admin_routes_.add_route(
        "/admin", "GET", "管理索引：列出已登记管理接口与台账摘要",
        [this](const network::http::request&, const auth_identity& admin)
            -> network::http::response {
            const std::vector<admin_route_entry> entries = admin_routes_.entries();
            std::string body = "{\"ok\":true,\"user\":\"" + json_escape(admin.username) +
                               "\",\"routes\":[";
            for (std::size_t i = 0; i < entries.size(); ++i) {
                if (i != 0) {
                    body += ",";
                }
                body += "{\"path\":\"" + json_escape(entries[i].path) + "\",\"method\":\"" +
                        json_escape(entries[i].method) + "\",\"summary\":\"" +
                        json_escape(entries[i].summary) + "\"}";
            }
            body += "],\"ledger_entries\":" + std::to_string(ledger_.snapshot().size()) +
                    ",\"sessions\":" + std::to_string(sessions_.size()) + "}";
            return json_response(200, body);
        });

    // ---- GET /admin/tokens：台账列表（token 掩码）----
    admin_routes_.add_route(
        "/admin/tokens", "GET", "token 台账列表（token 掩码，含角色/状态/过期/配额）",
        [this](const network::http::request&, const auth_identity&) -> network::http::response {
            const std::vector<ledger_entry> all = ledger_.snapshot();
            std::string body = "{\"ok\":true,\"count\":" + std::to_string(all.size()) +
                               ",\"tokens\":[";
            for (std::size_t i = 0; i < all.size(); ++i) {
                const ledger_entry& e = all[i];
                if (i != 0) {
                    body += ",";
                }
                body += "{\"username\":\"" + json_escape(e.username) + "\",\"role\":\"" +
                        role_to_string(e.role) + "\",\"token\":\"" +
                        json_escape(token_mask(e.token)) + "\",\"status\":\"" +
                        status_to_string(e.status) + "\",\"issued_at\":\"" +
                        json_escape(format_epoch(e.issued_at)) + "\",\"expires_at\":\"" +
                        json_escape(format_epoch(e.expires_at)) + "\",\"quota_per_minute\":" +
                        std::to_string(e.quota_per_minute) + "}";
            }
            body += "]}";
            return json_response(200, body);
        });

    // ---- POST /admin/tokens：签发（用户名 + 角色 + 可选密码/TTL）----
    admin_routes_.add_route(
        "/admin/tokens", "POST", "签发 token（username/role/password/ttl_seconds 可选）",
        [this](const network::http::request& req, const auth_identity& admin)
            -> network::http::response {
            const std::string ip = client_ip(req);
            if (!password_hash_available()) {
                return error_response(503, "hash_unavailable", password_hash_unavailable_reason());
            }
            std::string username = admin_field(req, "username");
            const std::string role_text = admin_field(req, "role");
            std::string password = admin_field(req, "password");
            const std::string ttl_text = admin_field(req, "ttl_seconds");

            if (username.empty()) {
                username = admin_field(req, "name");  // 兼容「备注名」字段
            }
            if (!valid_username(username)) {
                return error_response(400, "invalid_username",
                                      "用户名需为 1-32 位 ASCII 字母、数字、下划线、连字符或点");
            }
            const user_role role = role_from_string(role_text);
            if (password.empty()) {
                password = random_secret(16);  // 未指定密码则随机（不回显明文）
                if (password.size() != 16) {
                    return error_response(503, "session_failed",
                                          "随机密码派生失败（熵源不可用）");
                }
            } else if (!valid_password(password)) {
                return error_response(400, "invalid_password", "密码长度需为 6-256 字符");
            }

            int ttl = cfg_.token_ttl_seconds;
            if (!ttl_text.empty()) {
                try {
                    ttl = std::stoi(ttl_text);
                } catch (...) {
                    ttl = cfg_.token_ttl_seconds;
                }
            }

            ledger_entry entry;
            entry.username = username;
            entry.role = role;
            entry.quota_per_minute = cfg_.rate_limit_per_minute;
            std::string err;
            if (!make_password_material(password, entry, err)) {
                return error_response(500, "hash_failed", "密码哈希失败：" + err);
            }
            entry.token = uid::generate_sk_token();
            if (!uid::is_valid_sk_token(entry.token)) {
                return error_response(503, "token_generation_failed",
                                      "token 生成失败（安全随机熵源不可用）");
            }
            const long long now = now_epoch_seconds();
            entry.issued_at = now;
            entry.expires_at = ttl > 0 ? now + ttl : 0;
            entry.status = token_status::active;

            if (!ledger_.add_entry(entry, err)) {
                return error_response(500, "ledger_write_failed", "台账写入失败：" + err);
            }
            audit_.append(admin.username, admin.token, ip, "admin.tokens.issue", "201",
                          audit_route(req),
                          "为 " + username + " 签发 " + role_to_string(role) + " token");
            LOG_INFO("鉴权: admin {} 为 {} 签发 {} token", admin.username, username,
                     role_to_string(role));

            const std::string body =
                "{\"ok\":true,\"username\":\"" + json_escape(entry.username) +
                "\",\"role\":\"" + role_to_string(entry.role) + "\",\"token\":\"" +
                json_escape(entry.token) + "\",\"expires_at\":\"" +
                json_escape(format_epoch(entry.expires_at)) + "\",\"quota_per_minute\":" +
                std::to_string(entry.quota_per_minute) + "}";
            return json_response(201, body);
        });

    // ---- DELETE /admin/tokens/{token}：吊销（双轨同时失效）----
    // 目标 token 来源：路径段（百分号解码）或请求体 token 字段，见 admin_target_token。
    admin_routes_.add_route(
        "/admin/tokens/{token}", "DELETE", "吊销指定 token（会话轨同步失效）",
        [this](const network::http::request& req, const auth_identity& admin)
            -> network::http::response {
            const std::string ip = client_ip(req);
            const std::string target = admin_target_token(req);
            if (target.empty()) {
                return error_response(400, "missing_token", "路径缺少 token（或请求体 token 字段）");
            }
            ledger_entry victim;
            if (!ledger_.find_by_token(target, victim)) {
                return error_response(404, "token_not_found", "台账中不存在该 token");
            }
            std::string err;
            if (!ledger_.revoke_token(target, err)) {
                return error_response(409, "revoke_failed", err);
            }
            // 双轨同时失效：清掉该用户全部会话（cookie 轨立刻不可用）
            sessions_.erase_user(victim.username);
            audit_.append(admin.username, admin.token, ip, "admin.tokens.revoke", "200",
                          audit_route(req),
                          "吊销 " + victim.username + " 的 token（" +
                              token_mask(victim.token) + "），会话轨已同步失效");
            LOG_INFO("鉴权: admin {} 吊销 {} 的 token（{}）", admin.username, victim.username,
                     token_mask(victim.token));
            return json_response(200, "{\"ok\":true,\"revoked\":\"" +
                                          json_escape(token_mask(victim.token)) +
                                          "\",\"username\":\"" +
                                          json_escape(victim.username) + "\"}");
        });

    // ---- PATCH /admin/tokens/{token}：改配额（quota_per_minute）----
    admin_routes_.add_route(
        "/admin/tokens/{token}", "PATCH", "调整指定 token 的每分钟配额",
        [this](const network::http::request& req, const auth_identity& admin)
            -> network::http::response {
            const std::string ip = client_ip(req);
            const std::string target = admin_target_token(req);
            if (target.empty()) {
                return error_response(400, "missing_token", "路径缺少 token（或请求体 token 字段）");
            }
            const std::string quota_text = admin_field(req, "quota_per_minute");
            int quota = 0;
            try {
                quota = std::stoi(quota_text);
            } catch (...) {
                quota = 0;
            }
            if (quota <= 0) {
                return error_response(400, "invalid_quota", "quota_per_minute 需为正整数");
            }
            std::string err;
            if (!ledger_.set_quota(target, quota, err)) {
                return error_response(409, "quota_failed", err);
            }
            audit_.append(admin.username, admin.token, ip, "admin.tokens.quota", "200",
                          audit_route(req),
                          "配额改为 " + std::to_string(quota) + " 次/分钟");
            return json_response(200, "{\"ok\":true,\"token\":\"" +
                                          json_escape(token_mask(target)) +
                                          "\",\"quota_per_minute\":" +
                                          std::to_string(quota) + "}");
        });

    // ---- GET /admin/sessions：会话索引只读视图（诊断）----
    admin_routes_.add_route(
        "/admin/sessions", "GET", "cookie 会话索引只读视图（会话 id 掩码）",
        [this](const network::http::request&, const auth_identity&) -> network::http::response {
            return json_response(200, "{\"ok\":true,\"sessions\":" +
                                          std::to_string(sessions_.size()) +
                                          ",\"note\":\"cookie 值为随机会话 id，服务端仅内存映射\"}");
        });

    // ---- 预留扩展点（C10）：T5 插件管理 / 审计查询等后续在此 add_route ----
    // 例：admin_routes_.add_route("/admin/plugins", "GET", "插件只读详版", ...);
    //     admin_routes_.add_route("/admin/audit", "GET", "审计查询", ...);
}

namespace {

/**
 * @brief T8：请求是否携带本机控制令牌轨凭据（Bearer == gateway.ctl 令牌）
 *
 * 方案 C2 双轨细节：控制令牌**不在台账**里，直接走既有 judge_token 会 401。
 * 口径：控制文件令牌是**独立校验路径** —— 后台读本 exe 目录 gateway.ctl 中的令牌
 * 与请求 Bearer 比对（uid::sk_token_equal 常量时间），匹配即视为本机运维指令；
 * 台账 admin token 仍走既有校验。两条路径都在 handle_admin 内：先试台账校验，
 * 失败再试控制令牌比对。
 *
 * 127.0.0.1 来源校验（C4）：库未把对端地址放进 request（audit 挂账 #13/#29 同源
 * 先例「可伪造」），如实记限制挂账 §10，不在代码里伪造来源判定 —— 控制面仅本机
 * 端口可达性由部署形态保证（0.0.0.0 监听属既有面，README 挂账写明）。
 *
 * ⚠ 仅对 /admin/shutdown 生效：控制令牌只授权停机这一个动作（最小权限），
 * 不解锁其它 /admin/**（台账列表/签发/吊销仍需台账 admin token）。
 */
/// T8：控制文件所在目录 = exe 目录（与 main.cpp / server.cpp 同一定位，唯一真源）
std::filesystem::path local_control_dir() {
    try {
        return file::get_executable_path().parent_path();
    } catch (...) {
        return std::filesystem::path();
    }
}

bool request_has_local_control_token(const network::http::request& req) {
    const std::string bearer = bearer_from_request(req);
    if (bearer.empty()) {
        return false;
    }
    return verify_local_control_token(local_control_dir(), bearer);
}

} // namespace

network::http::response auth_service::handle_admin(const network::http::request& req) {
    const std::string ip = client_ip(req);
    const std::string route = audit_route(req);

    // 管理面整体要求 admin 角色（user 访问 → 403，质量门 8）。
    // T8：先走既有台账双轨 authenticate；失败且是 /admin/shutdown 时再试本机控制
    // 令牌轨（方案 C2 口径：先试台账校验、失败再试控制令牌比对，两条路径都在
    // 本 handler 内）。控制令牌轨只授权 shutdown 单点，不解锁其它 /admin/**。
    const bool is_shutdown_route = request_path_only(req) == "/admin/shutdown";
    // T8/C6：停机请求的审计动作名统一记 admin.shutdown（每条 shutdown 请求恰好一条
    // 管理侧审计记录，不双重记录）；其它 /admin/** 路由照旧记 admin.access。
    const std::string access_action = is_shutdown_route ? "admin.shutdown" : "admin.access";
    auth_result auth = authenticate(req);
    if (auth.decision != auth_decision::ok && is_shutdown_route &&
        request_has_local_control_token(req)) {
        // 台账轨失败但控制令牌匹配 → 放行（身份记 local_control；token 置空，
        // 审计按 token_mask((none)) 掩码记录，不出现令牌明文 —— C4/C6）
        auth = auth_result();
        auth.decision = auth_decision::ok;
        auth.identity.username = "local_control";
        auth.identity.role = user_role::admin;
        auth.identity.source = auth_source::bearer;
        auth.identity.token.clear();
        auth.identity.quota_per_minute = cfg_.rate_limit_per_minute;
        auth.detail = "本机控制令牌轨放行（gateway.ctl）";
    }
    switch (auth.decision) {
        case auth_decision::unavailable:
            // T8/C6：503 也要留一条审计（shutdown 请求记 admin.shutdown），
            // 保证每条 shutdown 请求恰好一条终态记录。
            if (is_shutdown_route) {
                audit_.append(std::string(), std::string(), ip, access_action, "503", route,
                              auth.detail);
            }
            return unavailable_response(auth.detail);
        case auth_decision::unauthorized:
            audit_.append(std::string(), std::string(), ip, access_action, "401", route,
                          auth.detail);
            return unauthorized_response(auth.detail);
        case auth_decision::rate_limited:
            audit_.append(auth.identity.username, auth.identity.token, ip, access_action,
                          "429", route, auth.detail);
            return rate_limited_response(auth.identity.quota_per_minute);
        case auth_decision::forbidden:
        case auth_decision::ok:
        default:
            break;
    }
    if (auth.identity.role != user_role::admin) {
        audit_.append(auth.identity.username, auth.identity.token, ip, access_action, "403",
                      route, "user 角色访问管理地址");
        return error_response(403, "forbidden", "管理地址需要 admin 角色");
    }

    std::map<std::string, std::string> params;
    network::http::response resp;
    try {
        resp = admin_routes_.dispatch(req, auth.identity, params);
    } catch (const std::exception& e) {
        audit_.append(auth.identity.username, auth.identity.token, ip, access_action, "500",
                      route, std::string("管理分发异常：") + e.what());
        return error_response(500, "internal_error", std::string("管理分发异常：") + e.what());
    } catch (...) {
        if (is_shutdown_route) {
            audit_.append(auth.identity.username, auth.identity.token, ip, access_action, "500",
                          route, "管理分发异常（未知）");
        }
        return error_response(500, "internal_error", "管理分发异常（未知）");
    }

    if (resp.status_code == 0) {
        audit_.append(auth.identity.username, auth.identity.token, ip, access_action, "404",
                      route, "管理路由未登记");
        return error_response(404, "admin_route_not_found",
                              "管理路由未登记：" + route +
                                  "（已登记接口见 GET /admin）");
    }
    // T8/C6：shutdown 的 dispatch 成功（200）也要一条审计 —— 动作名同上，token 走
    // auth.identity.token 的既有掩码机制（local_control 身份 token 为空 → (none)），
    // 绝不出现令牌明文（C4）。非 shutdown 路由成功侧保持既有行为（由各 handler 自记
    // 具体动作，这里不再补记，避免双重记录）。
    if (is_shutdown_route) {
        audit_.append(auth.identity.username, auth.identity.token, ip, access_action,
                      std::to_string(resp.status_code), route,
                      "停机指令已受理（走既有优雅退出链路）");
    }
    return resp;
}

} // namespace gateway
