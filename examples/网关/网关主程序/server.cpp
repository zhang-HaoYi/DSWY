/**
 * @file server.cpp
 * @brief 常驻网关后台实现（--server 角色）
 *
 * - http_server 启动前注册 GET /health（200 + {"status":"ok","service":"gateway"}），
 *   并预留 T3（静态托管）/T4（鉴权治理）/T5（插件查询与反代）路由注册扩展点；
 * - 运行期日志走 MES::print（LOG_*）；
 * - 信号/Ctrl+C → http_server.stop() 优雅关闭（等待在途请求）；
 * - 退出期（收到信号之后与启动失败分支）输出只用 std::cout —— 约束 C2。
 */

#include "server.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "auth.hpp"
#include "auth_util.hpp"   // request_path_only（/admin 段边界守卫，修复轮 4）
#include "file/path.hpp"
#include "health.hpp"
#include "local_control.hpp"    // T8 控制文件：启动写 / 退出清理 / shutdown 令牌轨
#include "message/print.hpp"
#include "network/api/http_server.hpp"
#include "plugin_proxy.hpp"     // T5 接管反代（C9）
#include "plugin_registry.hpp"  // T5 插件注册表（C8/C10）
#include "static_web.hpp"
#include "thread/pool.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>   // 网络头（platform.hpp）已先行包含时由包含守卫跳过；保证 winsock2 → windows.h 顺序
#include <windows.h>
#include <iphlpapi.h>   // GetExtendedTcpTable：C3 单实例兜底的只读观测
#include <tcpmib.h>
#include <io.h>         // _sopen_s/_dup2/_fileno：退出期静音标准输出（C2）
#include <share.h>      // _SH_DENYNO：_sopen_s 共享模式参数
#include <fcntl.h>
#include <sys/stat.h>
#else
#include <unistd.h>     // dup2/STDOUT_FILENO：退出期静音标准输出（C2）
#include <fcntl.h>
#endif

namespace gateway {
namespace {

/// 运行循环退出标志（信号处理线程只写它，主循环轮询）
std::atomic<bool> g_running{true};

/**
 * @brief T8 停机指令置位器（C3：优雅退出唯一入口仍走既有 g_running 链路）
 *
 * 为什么需要延迟置位（本任务最关键的时序点，实测约束）：
 *   shutdown handler 运行在库的**请求处理线程**上；主循环（100ms 轮询 g_running）
 *   运行在主线程。若 handler 直接 g_running=false，主循环可能在 0-100ms 内转入退出
 *   路径调 server.stop()，而库的 tcp_server_->stop() 会关闭监听并打断在途连接 ——
 *   handler 的 200 响应（send_response 在 handle_request 返回**之后**）可能来不及
 *   写回 socket，--stop 客户端拿不到 200（C3 质量门要求客户端确实收到 200）。
 *   解法：handler 先构造好 200 响应**返回**（响应由库线程 send_response 写回），
 *   同时起一个**分离线程** sleep 200ms 后再置位 g_running —— 200ms > 主循环轮询
 *   周期 100ms + 响应写回余量，客户端拿到 200 后主循环才转入既有优雅退出链路。
 *   信号路径（console_handler）不受影响：信号线程与主循环本就分离，行为不变。
 */
void request_graceful_shutdown_delayed() {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        g_running = false;
    }).detach();
}

#ifdef _WIN32

/// 控制台事件：Ctrl+C / Ctrl+Break / 关闭 / 关机 —— 置位后由主循环优雅关闭（C2）
BOOL WINAPI console_handler(DWORD signal) {
    if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT ||
        signal == CTRL_CLOSE_EVENT || signal == CTRL_SHUTDOWN_EVENT) {
        g_running = false;
        return TRUE;
    }
    return FALSE;
}

/// 列出本机 <port> 上全部 TCP 监听者 PID（AF_INET，只读观测；失败返回空）
std::vector<DWORD> listening_pids_on(uint16_t port) {
    std::vector<DWORD> pids;
    DWORD size = 0;
    DWORD ret = GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET,
                                    TCP_TABLE_OWNER_PID_LISTENER, 0);
    if (ret != ERROR_INSUFFICIENT_BUFFER && ret != NO_ERROR) {
        return pids;
    }
    std::vector<BYTE> buffer(size);
    auto* table = reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(buffer.data());
    ret = GetExtendedTcpTable(table, &size, FALSE, AF_INET,
                              TCP_TABLE_OWNER_PID_LISTENER, 0);
    if (ret != NO_ERROR) {
        return pids;
    }
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        if (ntohs(static_cast<u_short>(table->table[i].dwLocalPort)) == port) {
            pids.push_back(table->table[i].dwOwningPid);
        }
    }
    return pids;
}

#else

void signal_handler(int /*sig*/) {
    g_running = false;
}

/// Linux 下用 sigaction 注册 SIGINT/SIGTERM（docker-helper 先例）
void setup_posix_signals() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}

#endif

/**
 * @brief 路由注册（扩展点）
 *
 * 注册顺序敏感（find_handler 按注册顺序取首个命中）：
 *   1) T2 心跳 GET /health（恒定可用，勿动）；
 *   2) T4 鉴权治理 API（/api/register /api/login /api/logout /api/me + /admin/**）——
 *      必须注册在静态前缀之前，静态托管与兜底 404 不得绕过受保护 API（T3 质量门）；
 *   3) T5 插件查询 GET /api/plugins —— ⚠ **必须**在下面第 4 步的 /api/ 前缀兜底**之前**，
 *      否则被兜底吞掉、静默 404 且无编译错误（前几轮踩过的静默陷阱）；
 *   4) T4 /api/ 前缀兜底（未登记 API → 401 或 JSON 404）；
 *   5) T5 接管网址前缀（每个 manifest 的 takeover 一条，前缀匹配 → 反代透传）；
 *   6) T3 静态托管：精确 / 与 /index.html，前缀 /views/ /partials/ /css/ /js/ /plugins/；
 *   7) 兜底 404 HTML 页（注册在最后，仅命中以上未匹配路径）。
 * HEAD：本库 server.get 的 method::get 为任意方法通配，HEAD 请求会进入同一处理器
 * 并返回与 GET 相同的头与 Content-Length（库 send_response 恒按 body 计算长度、
 * 不剥离响应体 —— 头信息正确，curl -I 可用，已在 static_web.hpp 注明）。
 */
void register_routes(network::api::http_server& server, const gateway_config& cfg,
                     auth_service& auth, plugin_registry& plugins) {
    // ---- 心跳：探活启动器与就绪轮询的约定状态字段 ----
    server.get("/health",
               [](const network::http::request&) -> network::http::response {
                   network::http::response resp;
                   resp.status_code = 200;
                   resp.reason_phrase = "OK";
                   resp.headers["Content-Type"] = network::http::mime::application_json;
                   resp.headers["Cache-Control"] = "no-cache";
                   resp.headers["Access-Control-Allow-Origin"] = "*";
                   resp.body = "{\"status\":\"ok\",\"service\":\"gateway\"}";
                   return resp;
               });

    // ---- T4 鉴权治理 API（注册/登录/登出/身份）----
    // ⚠ 必须在下方静态前缀与兜底 404 之前注册，否则被静态托管先行命中
    //    （T3 质量门：静态托管不绕过受保护 API；/api/* 未鉴权必须是 401 而不是 404）。
    //
    // 修复轮 5：/api/register 改用 server.get（= method::get = 任意方法通配）注册，
    // 由 handle_register 自己判 req.method_ 并回 405 + Allow: POST。
    // 原因：本库 find_handler 里 method::get 就是「任意方法」，用 server.post 注册则
    // 非 POST 请求根本命中不到该 handler，会漏到 /api/ 兜底变成 404（而非 405）。
    // 这是本库的既有约束（见 docs\开发手册\network\08_api_http_server.md）。
    server.get("/api/register",
               [&auth](const network::http::request& req) -> network::http::response {
                   return auth.handle_register(req);
               });
    server.post("/api/login",
                [&auth](const network::http::request& req) -> network::http::response {
                    return auth.handle_login(req);
                });
    server.post("/api/logout",
                [&auth](const network::http::request& req) -> network::http::response {
                    return auth.handle_logout(req);
                });
    server.get("/api/me",
               [&auth](const network::http::request& req) -> network::http::response {
                   return auth.handle_me(req);
               });

    // ---- T4 管理地址（C10：admin 角色门禁 + 显式管理路由表）----
    // 前缀注册：/admin 与 /admin/** 全部交给管理路由表分发（未登记路径 → 明确 404）。
    //
    // 修复轮 4：库的 prefix 匹配是**裸前缀**（path.find(pattern) == 0），不带段边界，
    // 于是 "/admin" 会吞掉 /administrator、/adminx（anon 401 / admin 404 的怪态）。
    // 这里在**路由层**加一道段边界守卫（而不是改 auth.cpp）：
    //   - 只认 path == "/admin" 或以 "/admin/" 开头；
    //   - 其余（/administrator、/adminx…）原样交给 T3 的兜底 404 页，
    //     即与任何未匹配路径完全同语义 —— 不新增响应形态、不产生「被管理面吞掉」的假象。
    //
    // 修复轮（A2）：这里**只需一条** server.get 注册。库 find_handler 对
    // method::get 条目匹配任意方法（http_server.cpp：「method 为 get 时匹配任意方法」），
    // 故 GET/POST/DELETE/PATCH 的 /admin 请求全部落到同一个 handler，方法分发在
    // auth_service::handle_admin → admin_route_table::dispatch 内按真实 req.method_ 进行
    // （方法不符回 405 + Allow，已实测 POST /admin/tokens=201、DELETE/PATCH=200）。
    // 原先并排的 post/del/route-patch 三条注册是**死代码**（永不命中），已删除；
    // 原注释「按 4 条注册（改 exact+prefix 要 8 条）」的理由建立在「库按方法区分」的
    // 错误前提上，一并更正。段边界守卫与 HTTP 方法正交，写在路由层一处即覆盖全部方法。
    const auto admin_handler = [&auth](const network::http::request& req)
        -> network::http::response {
        const std::string path = gateway::request_path_only(req);
        if (path != "/admin" && path.rfind("/admin/", 0) != 0) {
            return gateway::static_not_found(req);  // 交还兜底 404（与未匹配路径同语义）
        }
        return auth.handle_admin(req);
    };
    server.get("/admin", admin_handler, network::api::route_match_type::prefix);

    // ---- C10 扩充点：T5 在管理路由表追加「插件只读详版」----
    // 走 admin_route_table::add_route（方案要求的预留扩充接口），不改管理分发逻辑；
    // 路径必须满足 /admin 段边界（== /admin 或 /admin/ 前缀），故用 /admin/plugins。
    // 语义与 GET /api/plugins(admin) 相同，但**只对 admin 开放**（管理面统一门禁）。
    auth.admin_routes().add_route(
        "/admin/plugins", "GET", "插件注册表只读详版（admin；含 entry 存在性/来源目录/预留 auth）",
        [&plugins](const network::http::request&, const auth_identity&)
            -> network::http::response {
            network::http::response resp;
            resp.status_code = 200;
            resp.reason_phrase = "OK";
            resp.headers["Content-Type"] = "application/json; charset=utf-8";
            resp.headers["Cache-Control"] = "no-cache";
            resp.body = plugins.to_json(/*detailed=*/true);
            return resp;
        });

    // ---- T8 停机指令：POST /admin/shutdown（admin 双轨鉴权，见 auth.cpp handle_admin）----
    // 注册走 admin_route_table::add_route（C10 预留扩充接口），与 /admin/plugins 同法。
    // 鉴权在 handle_admin 完成（先台账 admin 双轨、失败再试 gateway.ctl 控制令牌轨），
    // 未持任一令牌 → 401（审计照记 admin.shutdown，C6）。
    //
    // ⚠ 置位时序（本任务最关键点，见 request_graceful_shutdown_delayed 注释）：
    //   handler **只构造响应并调度延迟置位**，不在本线程置位 g_running —— 若直接置位，
    //   主循环 100ms 内转入退出路径调 server.stop()，会打断本请求的响应写回，
    //   客户端拿不到 200。延迟 200ms（> 主循环轮询周期 + 响应写回余量）后置位，
    //   客户端确收 200，随后走既有 g_running=false → server.stop() 优雅退出（C3
    //   唯一路径，不新造退出逻辑）。
    auth.admin_routes().add_route(
        "/admin/shutdown", "POST", "停机指令（admin 或本机控制令牌；置位后走既有优雅退出）",
        [](const network::http::request&, const auth_identity& admin)
            -> network::http::response {
            network::http::response resp;
            resp.status_code = 200;
            resp.reason_phrase = "OK";
            resp.headers["Content-Type"] = "application/json; charset=utf-8";
            resp.headers["Cache-Control"] = "no-cache";
            resp.body = std::string("{\"ok\":true,\"action\":\"shutdown\",\"user\":\"") +
                        json_escape(admin.username) +
                        "\",\"message\":\"优雅停机已调度（约 200ms 后开始）\"}";
            // 调度延迟置位（在响应写回之后触发既有退出链路，C3）
            request_graceful_shutdown_delayed();
            return resp;
        });

    // ==================== T5 插件查询与接管反代 ====================
    //
    // ⚠⚠ 注册顺序守卫（静默陷阱，前几轮踩过）：
    //   GET /api/plugins 必须注册在**下面那条 /api/ 前缀兜底之前**。
    //   库 find_handler 按注册顺序取首个命中，注册在兜底之后 → 请求被 handle_api_fallback
    //   吞掉 → 已鉴权调用者拿到 404 api_not_found、未鉴权拿到 401，**没有编译错误**，
    //   只有实测才发现。质量门守卫断言：admin Bearer GET /api/plugins 必须 200 且含
    //   全量字段（name/entry/role/mount/takeover/callback）。
    //   改动本段前先读这一行，别把它挪到 server.get("/api/", ...) 后面。
    //
    // 方法门禁：server.get 的 method::get 在本库是「任意方法」通配（见
    // docs\开发手册\network\08_api_http_server.md），故 handler 内自己判 req.method_，
    // 非 GET/HEAD 回 405 + Allow。
    server.get(
        "/api/plugins",
        auth.make_protected_handler(
            [&plugins](const network::http::request& req,
                       const auth_identity& identity) -> network::http::response {
                // 方法门禁（库通配约束）：只接受 GET/HEAD
                if (req.method_ != network::http::method::get &&
                    req.method_ != network::http::method::head) {
                    network::http::response resp;
                    resp.status_code = 405;
                    resp.reason_phrase = network::http::default_reason_phrase(405);
                    resp.headers["Content-Type"] = "application/json; charset=utf-8";
                    resp.headers["Allow"] = "GET, HEAD";
                    resp.body = "{\"ok\":false,\"error\":\"method_not_allowed\","
                                "\"message\":\"该接口只接受 GET/HEAD 方法\"}";
                    return resp;
                }
                // C10 分层：admin = 全量字段 + 管理地址；user = 简版
                const bool detailed = identity.role == user_role::admin;
                network::http::response resp;
                resp.status_code = 200;
                resp.reason_phrase = "OK";
                resp.headers["Content-Type"] = "application/json; charset=utf-8";
                resp.headers["Cache-Control"] = "no-cache";
                resp.body = plugins.to_json(detailed);
                return resp;
            },
            /*require_admin=*/false,   // user 也允许查（简版）；admin 门禁由 detailed 分支体现
            "api.plugins"));

    // ---- T4 /api/ 前缀兜底（未登记 API）----
    // 位置关键：必须在具体 API 路由与 T5 扩展点之后、静态前缀与兜底 404 **之前**。
    // 作用有二：
    //   1) 未鉴权的 /api/*（如 /api/ 本身、未登记的 /api/xxx）返回 401 而非 404，
    //      证明 T4 路由确实先于静态托管与兜底（T3 质量门 / T4 质量门 14）；
    //   2) 已鉴权但端点未登记 → 明确 JSON 404，不会误落到静态托管。
    // server.get 的 method::get 在 find_handler 中是「任意方法」通配，故一次注册覆盖全方法。
    // ⚠ T5 的 GET /api/plugins 已在上方注册（本行之前）—— 顺序不可调换。
    server.get("/api/",
               [&auth](const network::http::request& req) -> network::http::response {
                   return auth.handle_api_fallback(req);
               },
               network::api::route_match_type::prefix);

    // ---- T5 接管网址前缀（C9）：每个配了 takeover 的插件一条前缀路由 ----
    //
    // 优先级裁定（方案要求 T5 定义并说明）：
    //   接管前缀注册在 **T3 静态前缀之前**，即接管优先于静态区。
    //   理由：manifest 的 takeover 是插件作者显式声明的「这段网址归我」，而 /plugins/
    //   静态区是网关自己的资源托管；显式声明的接管意图强于默认静态区，且两者由扫描期
    //   告警保证不重叠（overlap 见下）。若反过来（静态优先），插件声明的接管前缀一旦
    //   恰好落在 /plugins/ 下就会永远收不到请求，属静默失效。
    //   实测确认：本库 prefix 匹配是裸前缀（path.find(pattern)==0），故 takeover 一律
    //   规范化为「以 / 开头且以 / 结尾」（plugin_registry::normalize_prefix），
    //   形如 /tp/ 而非 /tp，避免 /tpxxx 被误吞。
    //   重叠守卫：若某个 takeover 与静态前缀（/views/ /partials/ /css/ /js/ /plugins/）
    //   或 /api/ /admin /health 重叠，扫描期告警并在注册期跳过该前缀（不让插件吞掉网关本体）。
    {
        const std::vector<std::string> reserved = {"/api/", "/admin", "/health",
                                                   "/views/", "/partials/", "/css/",
                                                   "/js/", "/plugins/"};
        const std::vector<plugin_manifest> all = plugins.snapshot();
        for (const plugin_manifest& m : all) {
            if (m.takeover.empty()) {
                continue;
            }
            bool conflict = false;
            for (const std::string& r : reserved) {
                // 双向重叠：接管前缀吞掉保留区，或保留区吞掉接管前缀
                if (m.takeover.compare(0, r.size(), r) == 0 ||
                    r.compare(0, m.takeover.size(), m.takeover) == 0) {
                    LOG_WARN("插件 {} 的接管前缀 {} 与网关保留路径 {} 重叠，已跳过该前缀",
                             m.name, m.takeover, r);
                    conflict = true;
                    break;
                }
            }
            if (conflict) {
                continue;
            }
            // 捕获 by value（插件条目扫描期只读、请求期稳定），不持有 registry 引用
            const plugin_manifest captured = m;
            server.get(
                captured.takeover,
                [captured](const network::http::request& req) -> network::http::response {
                    // 前缀匹配是裸前缀，这里再补一道段边界（与 /admin 守卫同理）
                    const std::string path = gateway::request_path_only(req);
                    if (path.compare(0, captured.takeover.size(), captured.takeover) != 0) {
                        return gateway::static_not_found(req);
                    }
                    return gateway::proxy_to_plugin(captured, req);
                },
                network::api::route_match_type::prefix);
        }
    }

    // ---- T3 静态托管（网页体系：index 唯一壳 + views 片段 + partials/css/js 本体 +
    //      plugins 插件自维护区；契约见 static_web.hpp 与 res/web/index.html 注释）----
    const std::string web_root = cfg.web_root;
    const auto static_handler = [web_root](const network::http::request& req)
        -> network::http::response {
        return gateway::serve_static(web_root, req);
    };
    server.get("/", static_handler, network::api::route_match_type::exact);
    server.get("/index.html", static_handler, network::api::route_match_type::exact);
    for (const char* prefix : {"/views/", "/partials/", "/css/", "/js/", "/plugins/"}) {
        server.get(prefix, static_handler, network::api::route_match_type::prefix);
    }

    // ---- 兜底 404（注册顺序最后：其余未匹配路径 → 明确 HTML 404 页）----
    server.get("/", [](const network::http::request& req) -> network::http::response {
                   return gateway::static_not_found(req);
               },
               network::api::route_match_type::prefix);
}

} // namespace

namespace {

/**
 * @brief 退出期静音标准输出（约束 C2：退出期无 message 模块输出）
 *
 * http_server::stop() 与网络子系统静态清理会在**库内部**经 message 模块打印 |INF| 行；
 * 网关无权修改库（src/include 禁改），message 模块也没有静音 API，回调不拦控制台写。
 * 做法：把 stdout 的 fd 指向 NUL（dup2，fd 保持有效）—— 此后 std::cout 的一切写入
 * （含库内 |INF| 与进程退出时 CRT 对 stdout 的收尾 flush）都落到 NUL，不再出现在
 * 捕获流里；网关自己的收尾行改由 std::cerr 输出（同为标准流，退出期零 message 模块输出）。
 * 注意：不能用 _close(1) 直接关 fd —— CRT 退出时 fclose(stdout) 会对同一 fd 二次关闭，
 * MSVC 无效参数处理会 __fastfail 出 0xC0000409（本仓库历史崩溃码），实测踩中过。
 */
void silence_stdout_for_exit() {
#ifdef _WIN32
    int dev_null = -1;
    // _sopen_s：_open 的安全替代（C4996）；语义对齐：只写 + 建前截断 + 共享读写
    // （NUL 设备无实际共享竞争，DENYNO 仅保持与 _open 默认行为一致）
    errno_t open_err = _sopen_s(&dev_null, "NUL",
                                _O_WRONLY | _O_CREAT | _O_TRUNC,
                                _SH_DENYNO, _S_IREAD | _S_IWRITE);
    if (open_err == 0 && dev_null >= 0) {
        _dup2(dev_null, _fileno(stdout));
        _close(dev_null);  // fd1 已持有 NUL 句柄的独立引用，此处仅释放临时 fd
    }
#else
    const int dev_null = open("/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (dev_null >= 0) {
        dup2(dev_null, STDOUT_FILENO);
        close(dev_null);
    }
#endif
}

} // namespace

int run_server(const gateway_config& cfg) {
    // ---- C3 防重复（服务器侧兜底，先探活后拉起的延伸）：端口已有健康网关 ⇒ 合并退出 ----
    // 并发拉起的迟到实例在这里直接退出；本分支是退出路径，只用标准流（C2）。
    const probe_report probe = probe_health(cfg.port, 800);
    if (probe.result == probe_result::healthy) {
        std::cout << "网关后台: 端口 " << cfg.port
                  << " 已有健康网关实例，本实例退出（防重复 C3）" << std::endl;
        silence_stdout_for_exit();  // 吞掉返回路径上库静态清理的 |INF|
        return 0;
    }

    // ---- 运行期日志走 MES（约束 C2：退出期改回 std::cout） ----
    for (const std::string& warning : cfg.warnings) {
        LOG_WARN("配置: {}", warning);
    }

    // ---- C7 网页可插拔：启动期检查网页根与主 html，缺失只 |WAR| 告警不中断 ----
    gateway::check_web_root(cfg.web_root);

    // 线程池（http 底层 TCP 服务复用，docker-helper 先例）
    thread::get_pool().init(4, false, 8);

#ifdef _WIN32
    SetConsoleCtrlHandler(console_handler, TRUE);
#else
    setup_posix_signals();
#endif

    network::api::http_server_config srv_config;
    srv_config.host = "0.0.0.0";  // 与 docker-helper 同因：浏览器访问 localhost 无 v6 落差
    srv_config.port = cfg.port;
    srv_config.server_name = "Gateway/1.0";

    // ---- T4 鉴权治理服务：台账加载 + 审计绑定 + 首启 admin bootstrap ----
    // 生命周期覆盖整个 run_server（路由 lambda 以引用捕获它）；initialize() 内部
    // 只告警不中断（C7：台账损坏/不可读时进程照常启动，受保护路由回 503）。
    auth_service auth(cfg);
    auth.initialize();

    // ---- T5 插件注册表：双目录 manifest 扫描（C8：扫描不到只告警，正常运行）----
    // 扫描期在启动路径上、路由注册之前完成，故请求期 registry 只读（无热加载，方案明确不做）。
    plugin_registry plugins;
    const std::size_t plugin_warn_count = plugins.scan(cfg.plugin_scan_dirs);
    for (const std::string& warning : plugins.warnings()) {
        LOG_WARN("插件: {}", warning);
    }

    network::api::http_server server(srv_config);
    register_routes(server, cfg, auth, plugins);

    // ---- T8 本机控制文件：独占创建 gateway.ctl（C4；失败告警不阻断启动，C7 降级）----
    // 内容含一次性随机令牌 + PID + 端口 + 签发时间（README §2.3）；端口写入供
    // --stop 读取侧做端口比对（C5 防互踩）。退出时清理（下方退出路径），强杀残留
    // 由 --stop 读取侧 C5 覆盖。放在 start() 之前：绑定失败也要清（下方启动失败
    // 分支补删，避免留无主文件）。
    {
        std::string ctl_warning;
        if (!write_local_control_file(file::get_executable_path().parent_path(), cfg.port,
                                      ctl_warning) &&
            !ctl_warning.empty()) {
            LOG_WARN("控制文件: {}", ctl_warning);
        }
    }

    if (!server.start()) {
        // 启动失败即退出路径 —— 只用标准流（C2）
        std::cout << "网关后台启动失败：无法监听 0.0.0.0:" << cfg.port << std::endl;
        // T8：本实例没有提供服务，控制文件不应遗留（幂等删除，失败吞错）
        remove_local_control_file(file::get_executable_path().parent_path());
        silence_stdout_for_exit();  // 吞掉返回路径上库静态清理的 |INF|
        return 1;
    }

#ifdef _WIN32
    // ---- C3 Windows 兜底：库 tcp_server 绑定启用 SO_REUSEADDR，同一瞬间并发拉起的
    // 多个实例可同时 bind 成功（实测 3 实例共存监听）。绑定稳定后只读观测本端口
    // 全部监听者（GetExtendedTcpTable，非锁文件/非互斥量），仅保留 PID 最小者，
    // 其余实例 server.stop() 后以 std::cout 说明原因退出 0 —— 最终单实例。
    // Linux 下 SO_REUSEADDR 不允许同址端口双监听，天然单实例，无需此步。
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const std::vector<DWORD> listeners = listening_pids_on(cfg.port);
    if (listeners.size() > 1) {
        const DWORD mine = GetCurrentProcessId();
        const DWORD earliest = *std::min_element(listeners.begin(), listeners.end());
        if (mine != earliest) {
            // 本实例让位退出（C2 退出路径，只用标准流）
            std::cout << "网关后台: 端口 " << cfg.port << " 检测到 " << listeners.size()
                      << " 个监听实例，本实例 PID=" << mine << " 非最早（PID=" << earliest
                      << "），退出以保证单实例（C3）" << std::endl;
            // T8：本实例从未提供服务，其控制文件不应遗留（幂等删除，失败吞错；
            // 若既有实例已写过文件，独占创建本就失败，这里删的是残留，符合 C5 语义）
            remove_local_control_file(file::get_executable_path().parent_path());
            silence_stdout_for_exit();  // 吞掉 stop() 与静态清理的库内 |INF|
            server.stop();
            std::cerr << "网关后台已停止（重复实例让位），进程退出 0" << std::endl;
            return 0;
        }
        LOG_INFO("端口 {} 检测到 {} 个重复监听，保留本实例（PID={}，最早）",
                 cfg.port, listeners.size(), mine);
    }
#endif

    LOG_INFO("网关后台已启动: http://127.0.0.1:{}/health", cfg.port);
    LOG_INFO("配置快照: web_root={}, rate_limit={}次/分钟, token_ttl={}s, allow_register={}, admin_bootstrap={}",
             cfg.web_root, cfg.rate_limit_per_minute, cfg.token_ttl_seconds,
             cfg.allow_register, cfg.admin_bootstrap);
    LOG_INFO("配置快照: ledger_path={}, audit_path={}, 插件扫描目录 {} 个",
             cfg.ledger_path, cfg.audit_path, cfg.plugin_scan_dirs.size());
    LOG_INFO("鉴权: 受保护 API /api/me，管理地址 /admin（admin 角色），注册 {}",
             cfg.allow_register ? "开放" : "已关闭（403）");
    LOG_INFO("插件: 已登记 {} 个，扫描告警 {} 条；查询 GET /api/plugins（admin 详版/user 简版）",
             plugins.size(), plugin_warn_count);
    LOG_INFO("按 Ctrl+C 优雅退出");

    // ---- 运行循环：信号到来即转入退出路径 ----
    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // ===== 退出路径（C2）：以下只用标准流（std::cout/std::cerr），禁 MES::print/LOG_* =====
    std::cout << "网关后台: 收到退出信号，正在优雅关闭（等待在途请求）..." << std::endl;
    silence_stdout_for_exit();  // 此后库内 |INF|（stop/静态清理）不再落地
    server.stop();

    // ---- T8 退出清理控制文件（std::error_code 吞删除失败，仅告警；强杀残留由 C5 覆盖）----
    // 位置：server.stop() 之后、进程退出前（方案实现清单第 4 条）。
    // 注：silence_stdout_for_exit 后 LOG_WARN 落 stdout（已指向 NUL），残留场景
    // 用户可见的提示由 --stop 读取侧 C5 报错承载，此处静默尽力清理即可。
    remove_local_control_file(file::get_executable_path().parent_path());

    std::cerr << "网关后台已停止，进程退出 0" << std::endl;
    return 0;
}

} // namespace gateway
