/**
 * @file auth.hpp
 * @brief T4 鉴权治理核心：注册/登录/双轨中间件/角色门禁/管理路由表/首启 admin
 *
 * 组成（方案 T4 + 第四节裁定）：
 *   - auth_service：持有台账 + 会话索引 + 限流器 + 审计器 + 配置，提供
 *     register / login / logout / authenticate（Cookie + Bearer 双轨）/ 管理操作；
 *   - admin_route_table：**显式管理路由表**（C10 要求的「预留扩充接口」），
 *     admin 子路径在表里登记 handler，后续扩字段/加接口只动表不改路由分发。
 *
 * C6：cookie 值是随机会话 id → 服务端内存映射 → 用户名 + token；
 *     最终鉴权一律以台账 token 为准（吊销/过期双轨同时失效）。
 * C12：本 TU 头文件不包含任何 JSON 头（实现里 ledger.cpp 单独持 json_value.h）。
 */
#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "auth_session.hpp"
#include "auth_types.hpp"
#include "gateway_config.hpp"
#include "ledger.hpp"
#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"

namespace gateway {

/// 管理路由处理函数签名（req + 已鉴权的 admin 身份 → response）
using admin_handler_fn =
    std::function<network::http::response(const network::http::request& req,
                                         const auth_identity& admin)>;

/// 管理路由条目（C10 预留扩展点：路径 + 方法 + 说明 + 处理函数）
struct admin_route_entry {
    std::string path;        ///< 路径（支持 {token} 占位，如 /admin/tokens/{token}）
    std::string method;      ///< "GET" / "POST" / "DELETE" / "PATCH"
    std::string summary;     ///< 说明（供 /admin 索引与后续文档生成）
    admin_handler_fn handler;
};

/**
 * @brief 管理路由表（显式注册点 —— C10「管理路由表存在预留扩展点」）
 *
 * 用法：register_default_routes() 装载 T4 内置管理接口；后续任务/插件可继续
 * add_route() 追加（例如 /admin/plugins 只读详版、/admin/audit 查询）。
 * 分发按「先精确、后 {param} 模板」顺序匹配，方法不符回 405。
 */
class admin_route_table {
public:
    void add_route(const std::string& path, const std::string& method,
                   const std::string& summary, admin_handler_fn handler);

    /// 全部登记条目（/admin 索引页与文档用）
    std::vector<admin_route_entry> entries() const;

    /**
     * @brief 分发
     * @param req 原始请求
     * @param admin 已鉴权的 admin 身份
     * @param params 输出：路径占位符取值（键名即占位名）
     * @return 命中的 handler 结果；未命中返回 status_code==0 的响应（调用方转 404）
     */
    network::http::response dispatch(const network::http::request& req,
                                     const auth_identity& admin,
                                     std::map<std::string, std::string>& params) const;

private:
    mutable std::mutex mutex_;
    std::vector<admin_route_entry> routes_;
};

/**
 * @brief 鉴权治理服务（进程内单例，由 server.cpp 持有并注入路由）
 *
 * 线程安全：内部状态由 ledger/session/rate_limiter/audit_log 各自加锁；
 * 本类的 config 只读，无需额外锁。
 */
class auth_service {
public:
    explicit auth_service(const gateway_config& cfg);

    /// 启动期初始化：加载台账、绑定审计路径、首启 admin bootstrap
    void initialize();

    /// 启动期告警（调用方按角色选择输出通道：运行期 LOG_WARN）
    std::vector<std::string> warnings() const;

    /// 首启 admin bootstrap 打印的明文 token（空表示未 bootstrap）
    std::string bootstrap_admin_token() const;

    // ---------- 对外 API 语义（返回已构造好的 response） ----------

    /// POST /api/register（allow_register=false → 403）
    network::http::response handle_register(const network::http::request& req);

    /// POST /api/login（成功 → Set-Cookie + 返回 token）
    network::http::response handle_login(const network::http::request& req);

    /// POST /api/logout（清除会话 cookie）
    network::http::response handle_logout(const network::http::request& req);

    /// GET /api/me（受保护：回显身份）
    network::http::response handle_me(const network::http::request& req);

    /**
     * @brief /api/ 前缀兜底（T4 质量门：未鉴权的 /api/* 必须 401，不能落到静态兜底 404）
     *
     * 语义：先鉴权 —— 未通过按 401/429/503 返回；通过但端点未登记 → 404（JSON 列出已知端点）。
     * 由 server.cpp 注册在「具体 API 路由之后、静态前缀与兜底 404 之前」，
     * 以此证明 T4 路由确实先于静态托管与兜底（注册顺序敏感）。
     */
    network::http::response handle_api_fallback(const network::http::request& req);

    /// 受保护路由的中间件式鉴权（Bearer 或 Cookie 双轨）
    auth_result authenticate(const network::http::request& req);

    /// 管理路由分发（内部先做 admin 门禁）
    network::http::response handle_admin(const network::http::request& req);

    /// 管理路由表（只读视图；供 T5 追加）
    const admin_route_table& admin_routes() const { return admin_routes_; }
    admin_route_table& admin_routes() { return admin_routes_; }

    /// 台账（T5 / 管理面只读用）
    const token_ledger& ledger() const { return ledger_; }
    token_ledger& ledger() { return ledger_; }

    /// 审计（管理面/T5 写审计用）
    audit_log& audit() { return audit_; }

    /// 配置
    const gateway_config& config() const { return cfg_; }

    /**
     * @brief 构造一个受保护 API 的包装器（双轨鉴权 + 角色门禁 + 限流 + 审计）
     * @param handler 业务处理函数（入参为已鉴权身份）
     * @param require_admin 是否要求 admin 角色
     * @param action 审计动作名（如 "api.plugins"）
     *
     * 返回类型与 network::api::http_handler_fn 完全一致（同一 std::function 签名），
     * 故可直接交给 server.get/post 注册，无需把 http_server.hpp 引入本头文件。
     */
    std::function<network::http::response(const network::http::request&)> make_protected_handler(
        std::function<network::http::response(const network::http::request&,
                                              const auth_identity&)> handler,
        bool require_admin, const std::string& action);

    /// 审计一条（供路由层记录受保护 API 访问）
    void audit_request(const auth_identity& identity, const std::string& action,
                       const std::string& result, const std::string& route,
                       const std::string& detail, const std::string& ip);

private:
    /// 装载 T4 内置管理路由（C10：显式注册点，后续任务在此追加）
    void register_default_admin_routes();

    /// 双轨提取：Bearer 优先，其次 Cookie 会话索引；返回 token 与来源
    bool extract_credential(const network::http::request& req, std::string& token,
                            std::string& username_hint, std::string& session_id,
                            auth_source& source);

    /// 台账 token 判定（状态/过期/配额）
    auth_result judge_token(const std::string& token, auth_source source,
                            const std::string& session_id, const std::string& ip,
                            const std::string& route);

    /// 首启无 admin → 生成并打印
    void bootstrap_admin_if_needed();

    gateway_config cfg_;
    token_ledger ledger_;
    session_store sessions_;
    rate_limiter limiter_;
    audit_log audit_;
    admin_route_table admin_routes_;
    std::string bootstrap_admin_token_;
    std::vector<std::string> warnings_;
    std::string last_error_;
};

} // namespace gateway
