/**
 * @file role_server.cpp
 * @brief 后端常驻角色实现（方案 0.1 #2、0.2 本地控制协议，T4 填充）
 *
 * 职责（方案 0.3 后端 1/2/3 的本地部分）：
 *   - HTTP 服务绑 127.0.0.1 三端点：GET /health（握手契约 service=lingshu）、
 *     POST /api/command（Bearer 鉴权，业务路由到 commands/command_router）、
 *     POST /admin/shutdown（Bearer 鉴权，先回 200 再延迟 200ms 置退出位）；
 *   - T6 旁路端点：POST /api/resource/query（资源可满足性查询）、
 *     POST /api/resource/release（强制终止 --run 会话并清注册表）；
 *   - lingshu.ctl 独占创建 / PID 校验 / 退出清理；单实例只观测不杀；
 *   - 端口三档：--port > config.json port > 默认 8765；
 *   - 优雅停机唯一退出链：置退出位 -> http_server.stop() -> 正常退出。
 *
 * 约束 C2/C3：退出路径只用 std::cout/std::cerr，绝不走 MES（0xC0000409 规避）；
 * 运行期日志走 MES（exe 旁 log/，init_log_manager 默认目录）。
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 */

#include "roles/role_server.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

// 网络头先行：保证 winsock2 -> windows.h 的包含顺序（网关 server.cpp 同法）
#include "network/api/http_client.hpp"
#include "network/api/http_server.hpp"
#include "network/network.hpp"

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <fcntl.h>
  #include <io.h>
  #include <share.h>
  #include <sys/stat.h>
#else
  #include <csignal>
  #include <fcntl.h>
  #include <unistd.h>
#endif

#include "commands/command_router.h"
#include "commands/model_cache.h"
#include "config/lingshu_config.h"
#include "config/path_text.h"
#include "file/path.hpp"
#include "id/uid.hpp"
#include "message/print.hpp"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头
#include "resource/resource_api.h"  // T6：/api/resource/* 旁路端点
#include "resource/external_memory_client.h"  // T3：外部内存调控注册/acquire/release
#include "server/ctl_file.h"
#include "task/task_registry.h"  // T2：任务登记表 + GET /api/task
#include "thread/pool.hpp"
#include "v1/v1_api.h"       // T5：/lingshu/v1/* OpenAI 兼容端点
#include "v1/v1_runtime.h"   // T5：jit/ttl/缓存运行时

namespace fs = std::filesystem;

namespace lingshu {
namespace {

/// 运行循环退出标志（信号/停机端点只写它，主循环轮询；唯一退出链的置位端）
std::atomic<bool> g_running{true};

/// 模型清单缓存扫描周期（T9 定期增量扫描，后端内部常量：30 秒）
constexpr std::chrono::seconds k_model_scan_interval{30};

/**
 * @brief 模型清单定期增量扫描线程体（T9）
 *
 * 周期性对 models_dir 做快照比对：无变动不重扫（增量语义），有变动才重建缓存。
 * 不阻塞 HTTP 处理（独立线程）；g_running 置位后按扫描周期粒度及时收线，
 * 与优雅停机链兼容：stop 等待 join，不拦住退出。
 */
void model_scan_loop(ModelCache& cache, const std::atomic<bool>& running,
                     v1::V1Runtime* v1_runtime) {
    // 分片数 = 周期 / 100ms：每片检查一次退出位，避免 30s 粒度拖慢停机
    constexpr int k_slices =
        static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                             k_model_scan_interval)
                             .count() /
                         100);
    while (running.load()) {
        for (int slice = 0; slice < k_slices && running.load(); ++slice) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!running.load()) {
            break;
        }
        cache.refresh();
        // T5 model_ttl：空闲卸载挂在既有扫描链上（同一专用线程，不占线程池 worker）
        if (v1_runtime != nullptr) {
            v1_runtime->sweep_idle();
        }
    }
}

/// 本进程签发的一次性令牌（/api/command 与 /admin/shutdown 的鉴权基准）
std::string g_ctl_token;

/**
 * @brief 停机延迟置位器（0.2 时序：先回 200，分离线程 200ms 后置位）
 *
 * shutdown handler 运行在库的请求处理线程上；主循环 100ms 轮询 g_running。
 * 若 handler 直接置位，主循环可能在响应写回前转入 server.stop() 打断在途连接，
 * 客户端拿不到 200。故 handler 只构造响应并调度延迟置位（网关同款时序）。
 */
void request_graceful_shutdown_delayed() {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        g_running = false;
    }).detach();
}

/// 大小写不敏感取请求头（库 headers 是精确键 map；两侧都小写后比较）
std::string find_header_ci(const network::http::headers_type& headers, const std::string& name) {
    auto lower = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    for (const auto& kv : headers) {
        if (kv.first.size() != name.size()) {
            continue;
        }
        bool same = true;
        for (std::size_t i = 0; i < name.size(); ++i) {
            if (lower(kv.first[i]) != lower(name[i])) {
                same = false;
                break;
            }
        }
        if (same) {
            return kv.second;
        }
    }
    return std::string();
}

/// Bearer 鉴权：Authorization: Bearer <ctl token>（常量时间比对）
bool authorized(const network::http::request& req) {
    const std::string auth = find_header_ci(req.headers, "Authorization");
    const std::string prefix = "Bearer ";
    if (auth.size() <= prefix.size() || auth.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    return uid::sk_token_equal(auth.substr(prefix.size()), g_ctl_token);
}

/// 构造 JSON 响应（status + 体；Content-Type application/json）
network::http::response json_response(int status, const std::string& body) {
    network::http::response resp;
    resp.status_code = status;
    resp.reason_phrase = network::http::default_reason_phrase(status);
    resp.headers["Content-Type"] = "application/json; charset=utf-8";
    resp.headers["Cache-Control"] = "no-cache";
    resp.body = body;
    return resp;
}

/// 鉴权失败响应（HTTP 401 + JSON 错误体）
network::http::response unauthorized_response() {
    return json_response(401, std::string("{\"code\":401,\"error\":") +
                                  parser::json::json_value("未授权（Bearer 令牌缺失或不匹配）")
                                      .serialize() +
                                  "}");
}

/**
 * @brief GET /health 探活实现（单实例观测与就绪判定共用）
 *
 * 契约（0.2）：200 + status=ok + service=lingshu；只增字段不改语义。
 */
network::http::response health_response() {
    return json_response(200, "{\"status\":\"ok\",\"service\":\"lingshu\"}");
}

/// 探测本机 <port> 的 /health 是否为约定契约（单实例只观测不杀的探活端）
bool probe_health(uint16_t port, int timeout_ms) {
    try {
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = static_cast<uint32_t>(timeout_ms);
        config.read_timeout_ms = static_cast<uint32_t>(timeout_ms);
        config.follow_redirects = false;
        network::api::http_client client(config);
        const network::http::response resp = client.get("/health");
        if (resp.status_code != 200) {
            return false;
        }
        std::string payload = resp.body;
        if (payload.empty() && !resp.body_binary.empty()) {
            payload.assign(resp.body_binary.begin(), resp.body_binary.end());
        }
        const parser::json::json_value body = parser::json::json_value::parse(payload);
        if (body.is_null() || !body.is_object()) {
            return false;
        }
        return body["status"].is_string() && body["status"].as_string() == "ok" &&
               body["service"].is_string() && body["service"].as_string() == "lingshu";
    } catch (...) {
        return false;
    }
}

#ifdef _WIN32

/// 控制台事件：Ctrl+C / 关闭 / 关机 -> 置位后由主循环优雅关闭（C2）
BOOL WINAPI console_handler(DWORD signal) {
    if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT ||
        signal == CTRL_CLOSE_EVENT || signal == CTRL_SHUTDOWN_EVENT) {
        g_running = false;
        return TRUE;
    }
    return FALSE;
}

/**
 * @brief 退出期静音标准输出（C2：退出期无 message 模块输出）
 *
 * http_server::stop() 与网络子系统静态清理会在库内部经 message 模块打印 |INF| 行，
 * 本目标无权改库、message 无静音 API。做法：把 stdout 的 fd 指向 NUL（dup2），
 * 此后库内 |INF| 与 CRT 收尾 flush 都落 NUL；本角色收尾行改由 std::cerr 输出。
 * 不能 _close(1)：CRT 退出 fclose(stdout) 会对同一 fd 二次关闭 -> 0xC0000409。
 */
void silence_stdout_for_exit() {
    int dev_null = -1;
    const errno_t open_err = _sopen_s(&dev_null, "NUL",
                                      _O_WRONLY | _O_CREAT | _O_TRUNC,
                                      _SH_DENYNO, _S_IREAD | _S_IWRITE);
    if (open_err == 0 && dev_null >= 0) {
        _dup2(dev_null, _fileno(stdout));
        _close(dev_null);
    }
}

#else

void signal_handler(int /*sig*/) {
    g_running = false;
}

void setup_posix_signals() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}

void silence_stdout_for_exit() {
    const int dev_null = open("/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (dev_null >= 0) {
        dup2(dev_null, STDOUT_FILENO);
        close(dev_null);
    }
}

#endif

/// 注册端点（0.2 端点表逐字实现 + T6 /api/resource/* 旁路端点 + T5 /lingshu/v1/*）
void register_routes(network::api::http_server& server, const fs::path& exe_dir,
                     ModelCache* model_cache, v1::V1Runtime* v1_runtime,
                     task::TaskRegistry* task_registry, const LingshuConfig& cfg) {
    // ---- GET /health：无鉴权，service 字段是握手契约 ----
    // 库的 method::get 为任意方法通配，handler 内自行判方法（非 GET/HEAD 回 405）
    server.get("/health",
               [](const network::http::request& req) -> network::http::response {
                   if (req.method_ != network::http::method::get &&
                       req.method_ != network::http::method::head) {
                       network::http::response resp = json_response(
                           405, "{\"code\":405,\"error\":\"method_not_allowed\"}");
                       resp.headers["Allow"] = "GET, HEAD";
                       return resp;
                   }
                   return health_response();
               });

    // ---- POST /api/command：Bearer 鉴权 + 业务路由（0.2 数据边界）----
    server.post("/api/command",
                [exe_dir, model_cache, task_registry](const network::http::request& req) -> network::http::response {
                    if (!authorized(req)) {
                        return unauthorized_response();
                    }
                    parser::json::json_value body;
                    try {
                        body = parser::json::json_value::parse(req.body);
                    } catch (const std::exception& e) {
                        return json_response(400, std::string("{\"code\":400,\"error\":") +
                                                      parser::json::json_value(
                                                          std::string("请求体不是合法 JSON：") +
                                                          e.what())
                                                          .serialize() +
                                                      "}");
                    } catch (...) {
                        return json_response(400,
                                             "{\"code\":400,\"error\":\"请求体不是合法 JSON\"}");
                    }
                    if (body.is_null() || !body.is_object()) {
                        return json_response(400,
                                             "{\"code\":400,\"error\":\"请求体须为 JSON 对象\"}");
                    }
                    const auto& cmd_v = body["cmd"];
                    if (!cmd_v.is_string() || cmd_v.as_string().empty()) {
                        return json_response(400, "{\"code\":400,\"error\":\"缺少 cmd 字段\"}");
                    }
                    std::vector<std::string> args;
                    const auto& args_v = body["args"];
                    if (!args_v.is_null()) {
                        if (!args_v.is_array()) {
                            return json_response(400,
                                                 "{\"code\":400,\"error\":\"args 须为字符串数组\"}");
                        }
                        for (std::size_t i = 0; i < args_v.size(); ++i) {
                            const auto& item = args_v[i];
                            if (!item.is_string()) {
                                return json_response(
                                    400, "{\"code\":400,\"error\":\"args 元素须为字符串\"}");
                            }
                            args.push_back(item.as_string());
                        }
                    }

                    // T2：install 以任务方式投递，立即回 task_id；其它命令保持同步
                    if (cmd_v.as_string() == "install") {
                        task::TaskRunner runner =
                            [exe_dir, model_cache, args](const task::TaskJobPtr& job,
                                                         const std::atomic<bool>& cancel) {
                                if (cancel.load()) {
                                    job->mark_canceled();
                                    return;
                                }
                                task::TaskProgressFn progress = [job](const task::TaskProgress& update) {
                                    if (update.has_build) {
                                        job->set_build(update.build);
                                    }
                                    if (update.has_download) {
                                        job->set_download(update.download);
                                    }
                                };
                                const CommandResult result = route_command(
                                    "install", args, exe_dir, model_cache, progress);
                                if (result.code == 0) {
                                    job->mark_succeeded(result.data);
                                } else {
                                    job->mark_failed(result.error);
                                }
                            };
                        const task::SubmitResult submitted =
                            task_registry->submit(cmd_v.as_string(), args, runner);
                        return json_response(200, "{\"code\":0,\"data\":{\"task_id\":" +
                                                      parser::json::json_value(submitted.task_id)
                                                          .serialize() +
                                                      "}}");
                    }

                    const CommandResult result =
                        route_command(cmd_v.as_string(), args, exe_dir, model_cache);
                    if (result.code == 0) {
                        return json_response(200, "{\"code\":0,\"data\":" + result.data + "}");
                    }
                    return json_response(200,
                                         "{\"code\":" + std::to_string(result.code) +
                                             ",\"error\":" +
                                             parser::json::json_value(result.error).serialize() +
                                             "}");
                });

    // ---- POST /admin/shutdown：Bearer 鉴权，先回 200 再延迟 200ms 置退出位 ----
    server.post("/admin/shutdown",
                [](const network::http::request& req) -> network::http::response {
                    if (!authorized(req)) {
                        return unauthorized_response();
                    }
                    network::http::response resp = json_response(
                        200, "{\"code\":0,\"data\":\"shutdown scheduled\"}");
                    request_graceful_shutdown_delayed();
                    return resp;
                });

    // ---- T6 /api/resource/*：查询可满足性 + 强制释放任意持有人 ----
    // 端点内部负责 Bearer ctl token 鉴权与 run-token 双通道核验；
    // method::get 通配坑与 prefix 吞段由端点 handler 内自判规避。
    register_resource_routes(server, exe_dir, g_ctl_token);

    // ---- T3 POST /api/resource/external/register：外部启动注册（Bearer ctl token）----
    // 端点实现与 401/405/400/200 四态判定在 external_memory_client 模块，
    // 便于自动化直接覆盖；method::get 通配坑由模块内 exact 路由 + handler 自判规避。
    register_external_memory_routes(server, g_ctl_token);

    // ---- T5 /lingshu/v1/*：OpenAI 兼容端点（v1_auth 可选 ctl token 鉴权）----
    // 只读追加路由，既有 /health /api/command /admin/shutdown /api/resource/* 零修改（C13）
    v1::register_v1_routes(server, exe_dir, v1_runtime, cfg, g_ctl_token);

    // ---- T2 GET /api/task：Bearer 鉴权 + 只读任务快照（读不删、实时）----
    // 库的 method::get 为任意方法通配，handler 内用纯函数自判 GET/HEAD 与精确路径；
    // 401/405/前缀守卫的纯函数在 task_registry 模块，单测直接覆盖。
    server.get("/api/task",
               [v1_runtime, task_registry](const network::http::request& req) -> network::http::response {
                   if (!task::task_api_method_allowed(
                           network::http::method_to_string(req.method_))) {
                       network::http::response resp = json_response(
                           405, "{\"code\":405,\"error\":\"method_not_allowed\"}");
                       resp.headers["Allow"] = "GET, HEAD";
                       return resp;
                   }
                   if (!task::task_api_path_allowed(req.url_)) {
                       return json_response(404, "{\"code\":404,\"error\":\"not_found\"}");
                   }
                   if (!authorized(req)) {
                       return unauthorized_response();
                   }
                   task::TaskSnapshot snapshot;
                   snapshot.generated_at =
                       task::format_epoch_iso8601(std::chrono::system_clock::now());
                   for (const v1::LiveModel& live : v1_runtime->list_live_models()) {
                       task::LiveModelView view;
                       view.model = live.model_name;
                       view.state = live.state;
                       view.port = live.port;
                       view.pid = live.pid;
                       view.run_token = live.run_token;
                       view.last_access_at = live.last_access_at;
                       view.idle_seconds = live.idle_seconds;
                       snapshot.running_models.push_back(std::move(view));
                   }
                   snapshot.tasks = task_registry->task_views();
                   return json_response(200, task::serialize_task_snapshot(snapshot));
               });
}

} // namespace

int run_server(const CliOptions& opts) {
    // ==================== 启动前置：端口三档 + 单实例观测 ====================
    const fs::path exe_dir = file::get_executable_path().parent_path();

    if (opts.port < 0 || opts.port > 65535) {
        // 退出路径（启动失败前），只用标准流
        std::cout << "参数非法：--port 需在 1-65535 之间（收到 " << opts.port << "）"
                  << std::endl;
        return 2;
    }

    const LingshuConfig cfg = load_config(exe_dir);

    // T3 外部内存调控：config 预置 + 安装闸门钩子（进程内存态，重启失效）
    {
        ExternalMemoryConfig external_cfg;
        external_cfg.control = cfg.external_memory_control;
        external_cfg.base_url = cfg.external_memory_base_url;
        external_cfg.timeout_ms = cfg.external_memory_timeout_ms;
        external_cfg.callback_token = cfg.external_callback_token;
        configure_external_memory(external_cfg);
        install_external_gate_hooks();
    }

    const int port = resolve_port(opts.port, cfg);
    if (port < 1 || port > 65535) {  // config.json 越界已在 load 侧回默认，此为兜底
        std::cout << "端口非法：" << port << "（需 1-65535）" << std::endl;
        return 2;
    }

    // 模型清单缓存（T9 定期增量扫描）：先声明再挂扫描线程，list 命令读缓存
    ModelCache model_cache;

    // --server 启动路径属落盘点（T9）：首次运行自动生成默认 config.json；
    // 已有文件（哪怕损坏）不自动重写；生成失败不阻断启动（继续用默认值）。
    {
        std::string gen_error;
        if (!ensure_default_config(exe_dir, gen_error)) {
            std::cout << "默认 config.json 生成失败（继续用默认值运行）：" << gen_error
                      << std::endl;
        }
    }

    if (!network::init()) {
        std::cout << "灵枢后端启动失败：网络子系统初始化失败" << std::endl;
        return 3;
    }

    // ---- 单实例只观测不杀（0.3 后端 2）：ctl 存活校验 -> 端口探活，均不终止进程 ----
    CtlInfo existing;
    std::string ctl_error;
    if (read_ctl(exe_dir, existing, ctl_error)) {
        if (pid_alive(existing.pid)) {
            std::cout << "灵枢后端已在运行（PID=" << existing.pid << "，端口 " << existing.port
                      << "），本实例退出（单实例只观测不杀）" << std::endl;
            return 0;
        }
        remove_ctl(exe_dir);  // 过期残留（PID 已死）：删除文件，不涉及任何进程终止
    }
    if (probe_health(static_cast<uint16_t>(port), 800)) {
        std::cout << "灵枢后端已在运行（127.0.0.1:" << port
                  << "/health 健康），本实例退出（单实例只观测不杀）" << std::endl;
        return 0;
    }

    // ==================== 运行期日志走 MES（exe 旁 log/，C2 后端职责 5）====================
    MES::init_log_manager();   // 默认 log_dir = "log" -> exe 旁 log/
    MES::set_log_enable(true); // INF/WAR/ERR 一并落盘
    for (const std::string& warning : cfg.warnings) {
        LOG_WARN("配置: {}", warning);
    }

    // 线程池（http 底层 TCP 服务复用，网关先例）
    thread::get_pool().init(4, false, 8);

#ifdef _WIN32
    SetConsoleCtrlHandler(console_handler, TRUE);
#else
    setup_posix_signals();
#endif

    // ==================== 令牌与控制文件（独占创建，先于 start：启动失败也要清）====================
    const std::string token = uid::generate_sk_token();
    if (!uid::is_valid_sk_token(token)) {
        std::cout << "灵枢后端启动失败：一次性令牌生成失败（熵源不可用）" << std::endl;
        return 3;
    }
    g_ctl_token = token;

    network::api::http_server_config srv_config;
    srv_config.host = "127.0.0.1";  // 本机工具，不对外（0.2；网关 0.0.0.0 是其公网定位）
    srv_config.port = static_cast<uint16_t>(port);
    srv_config.server_name = "Lingshu/1.0";

    // T5：v1 运行时（jit 拉起 / model_ttl 卸载 / cache_ttl 缓存；任务 token 与 ctl token 分离）
    v1::V1Config v1_cfg;
    v1_cfg.jit = cfg.jit;
    v1_cfg.model_ttl = cfg.model_ttl;
    v1_cfg.cache_ttl = cfg.cache_ttl;
    v1_cfg.models_dir_utf8 = cfg.models_dir;
    // T1 预算分目录：后端启动时无模型上下文，这里只是全局兜底（config.json 读入）；
    // v1 jit 拉起命中 config/model/<模型>/params.json 时优先模型侧预算
    v1_cfg.kv_cache_budget_bytes = cfg.kv_cache_budget_bytes;
    v1_cfg.context_budget_tokens = cfg.context_budget_tokens;
    v1::V1Runtime v1_runtime(exe_dir, &model_cache, v1_cfg);

    // T2：任务登记表（常驻实例；install 异步任务线程在这里登记与收口）
    task::TaskRegistry task_registry;

    network::api::http_server server(srv_config);
    register_routes(server, exe_dir, &model_cache, &v1_runtime, &task_registry, cfg);

    {
        std::string write_error;
        if (!write_ctl_exclusive(exe_dir, token, static_cast<uint16_t>(port), write_error)) {
            // 独占失败常见于并发拉起：复探端口，健康即视为已有实例（只观测不杀）
            if (probe_health(static_cast<uint16_t>(port), 800)) {
                std::cout << "灵枢后端已在运行（lingshu.ctl 已被并发实例持有且端口健康），"
                          << "本实例退出（单实例只观测不杀）" << std::endl;
                return 0;
            }
            std::cout << "灵枢后端启动失败：" << write_error << std::endl;
            return 3;
        }
    }

    if (!server.start()) {
        // 启动失败即退出路径 —— 只用标准流（C2）
        std::cout << "灵枢后端启动失败：无法监听 127.0.0.1:" << port
                  << "（端口被占用或权限不足）" << std::endl;
        remove_ctl(exe_dir);  // 本实例没有提供服务，控制文件不应遗留
        silence_stdout_for_exit();
        return 3;
    }

    // ==================== 模型清单定期增量扫描线程（T9）====================
    model_cache.start(cfg.models_dir);
    std::thread scan_thread(model_scan_loop, std::ref(model_cache), std::cref(g_running),
                            &v1_runtime);

    LOG_INFO("灵枢后端已启动: http://127.0.0.1:{}/health", port);
    LOG_INFO("控制文件: {}（token/pid/port/issued）", to_utf8(ctl_path(exe_dir)));
    LOG_INFO("配置: port={}, models={}", port, cfg.models_dir);
    LOG_INFO("模型清单增量扫描周期: {} 秒",
             static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(
                                        k_model_scan_interval)
                                        .count()));
    LOG_INFO("按 Ctrl+C 或 POST /admin/shutdown 优雅退出");

    // ==================== 运行循环：置位即转入唯一退出链 ====================
    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // ===== 退出路径（C2）：以下只用标准流，禁 MES::print/LOG_* =====
    std::cout << "灵枢后端: 收到退出信号，正在优雅关闭（等待在途请求）..." << std::endl;
    silence_stdout_for_exit();  // 此后库内 |INF|（stop/静态清理）不再落地
    server.stop();
    task_registry.shutdown();  // T2：置取消位并 join 在途任务线程（先于 model_cache 析构）
    uninstall_external_gate_hooks();  // T3：卸载外部钩子 + 清注册信息（重启失效）
    external_clear_registration();
    scan_thread.join();      // 扫描线程干净收线（分片等待，不拦住退出）
    model_cache.shutdown();  // 缓存清空（退出后不留残余状态）
    remove_ctl(exe_dir);  // 退出清理（幂等；强杀残留由读取侧 PID 校验兜底）
    std::cerr << "灵枢后端已停止，进程退出 0" << std::endl;
    return 0;
}

} // namespace lingshu
