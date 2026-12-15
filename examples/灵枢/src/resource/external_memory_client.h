/**
 * @file external_memory_client.h
 * @brief T3 外部内存调控客户端：注册信息进程内存存储 + acquire/release 上传
 *        + 任务 token 生成 + fail-closed 判定（灵枢侧）
 *
 * 设计口径（方案 §6 T3）：
 * - 外部启动时 POST /api/resource/external/register（Bearer ctl token）上报
 *   base_url 与回调 token；注册信息仅进程内存保存，重启失效，无持久化。
 * - 闸门 acquire（try_acquire）时打包显存/内存/上下文/KV 预算与任务 token，
 *   POST 到外部 {base_url}/acquire；外部返回 {allowed, task_token}。
 * - 外部不可达/拒绝/非法响应/超时一律 rejected（fail-closed），绝不拉起
 *   llama-server；闸门审计字段 task_token 只在 allow 时回显。
 * - release 时 POST {base_url}/release 撤回任务 token（忽略响应内容，失败只记日志）。
 * - 任务 token 由灵枢 uid::generate_sk_token 生成且为权威，外部只回显；
 *   任务 token 与 ctl token 是两个独立令牌，不能互换使用（C11）。
 * - 测试注入：可注入 transport（假外部 HTTP server），无需真网络。
 * - 异常纪律：所有导出 API 不抛异常，错误写入 error/reason 字符串；
 *   路径不写死、无外部依赖。
 */
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace network::http {
struct request;
struct response;
}

namespace network::api {
class http_server;
}

namespace lingshu {

struct ResourceRequirement;
struct GateDecision;

/// 外部注册信息（进程内存态，重启失效）
struct ExternalRegistration {
    std::string base_url;
    std::string callback_token;
    std::string registered_at;
};

/// 一次 HTTP POST 抽象（注入用）：返回 true 表示拿到响应，status_code/body 有效；
/// false 表示不可达/超时/异常（error 填原因）。
struct ExternalHttpResponse {
    int status_code = 0;
    std::string body;
};
using ExternalHttpPost = std::function<bool(const std::string& url,
                                            const std::string& body,
                                            const std::string& auth_token,
                                            int timeout_ms,
                                            ExternalHttpResponse& response,
                                            std::string& error)>;

/// 进程内存注册：幂等覆盖，返回是否成功（base_url 非空）
bool external_register(const std::string& base_url, const std::string& callback_token,
                       std::string& error);

/// Bearer ctl token 鉴权断言（注册端点用）：只认 "Bearer <token>" 且常量时间比对
bool external_ctl_authorized(const network::http::request& req, const std::string& ctl_token);

/// 注册端点处理器（T3）：POST /api/resource/external/register；
/// 401 Bearer 失败 / 405 非 POST / 400 非法 body / 200 注册成功。
/// 从角色服务器抽出以便自动化覆盖四态（不引入 role_server 的重量级依赖）。
network::http::response handle_external_register(const network::http::request& req,
                                                 const std::string& ctl_token);

/// 把注册端点挂到 server（exact 路由 + handler 内自判 POST，method::get 通配坑）
void register_external_memory_routes(network::api::http_server& server,
                                     const std::string& ctl_token);

/// 读取当前注册信息（未注册时返回 false；out 不清空，调用方按返回值使用）
bool external_registered(ExternalRegistration& out);

/// 清空注册信息（退出路径/单测收尾；不抛异常）
void external_clear_registration();

/// 生成任务 token（uid::generate_sk_token；无效/为空时返回空串）
std::string external_make_task_token();

/// 闸门 acquire 钩子实现：返回 true 表示外部已裁决（decision 填好），
/// false 表示未注册（调用方走内部预算）。不抛异常。
bool external_acquire(const ResourceRequirement& requirement, GateDecision& decision);

/// 闸门 release 钩子实现：上传撤销，失败只记日志不抛异常。
void external_release(const std::string& task_token);

/// 安装/卸载进程内钩子到 resource_gate（启动时调用一次；测试可用假 transport）
void install_external_gate_hooks();
void uninstall_external_gate_hooks();

/// 测试注入：替换/恢复 HTTP POST 实现（nullptr 恢复默认 real 客户端）
void set_external_http_post_for_test(ExternalHttpPost post);

/// 测试注入：从 config 键装载总开关/默认地址/超时（供 role_server 启动时调用；
/// 未注册时也可由 config 的 external_memory_base_url 预置注册信息，
/// callback_token 为空时沿用 config 的 external_callback_token）。
struct ExternalMemoryConfig {
    bool control = false;
    std::string base_url;
    int timeout_ms = 2000;
    std::string callback_token;
};
void configure_external_memory(const ExternalMemoryConfig& config);

} // namespace lingshu
