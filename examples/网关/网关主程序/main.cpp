/**
 * @file main.cpp
 * @brief 网关主程序入口 —— 单 exe 双角色探活启动器（约束 C1/C2/C3/C12）
 *
 * 角色分发（C1）：
 *   无 --server = 探活启动器：按 CLI --port > gateway.json > 默认 8080 取端口，
 *     GET http://127.0.0.1:<port>/health；正确（200 + status=ok + service=gateway）
 *     ⇒ std::cout 打印含「网关服务正确」的一行并退出 0；
 *     无应答/不正确 ⇒ comm::ProcessPipe 拉起自身 file::get_executable_path()
 *     + {"--server","--port","<port>"}，轮询 /health 就绪后打印「网关后台已启动」
 *     退出 0；超时未就绪打印失败原因退出非 0。
 *   --server = 常驻网关后台：见 server.cpp（http_server + GET /health + 信号优雅关闭）。
 *   --stop   = 停机控制端（T8）：探活确认本机健康实例 → 读 gateway.ctl 校验 PID/端口
 *     → Bearer 调 POST /admin/shutdown → 打印结果退出。独立角色分支，不与启动器/
 *     后台语义冲突（C1）。
 *
 * C2：探活启动器即退出路径 —— 本文件启动器输出全部 std::cout，禁 MES::print/LOG_*；
 *     常驻角色运行期日志走 MES::print，退出期改回 std::cout（server.cpp）。
 *     --stop 控制端同为退出路径，全部输出 std::cout（C2 纪律与启动器一致）。
 * C3：防重复纯靠先探活后拉起，不引入锁文件/互斥量。
 * C12：本 TU 不包含任何 JSON 头；解析在 config.cpp / health.cpp（仅 json_value.h）。
 *
 * T3 崩溃修复（本轮）：Windows 上 std::filesystem::path 与窄字符串互转在目标多字节
 * 代码页缺字时会**抛** std::system_error(1113 ERROR_NO_UNICODE_TRANSLATION)。该异常
 * 一旦逃出 main 即 std::terminate → abort → 进程以 0xC0000409 退出（事件日志无 1000
 * 记录，表现为「启动几秒内静默消失」）。修复分三层：
 *   1) 所有 path→窄串收敛到 path_text.hpp 的不抛异常转换（gateway_config.cpp）；
 *   2) 所有运行期 path 构造/检查包 try/catch（run_launcher 的 C7 块、check_web_root）；
 *   3) main 顶层 try/catch 兜底，任何漏网异常只打印并返回 3，绝不崩溃。
 */

#include <chrono>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>
#include <thread>

#include "file/path.hpp"
#include "network/network.hpp"
#include "parser/argparse/argparse.hpp"

#include "gateway_config.hpp"
#include "health.hpp"
#include "local_control.hpp"
#include "path_text.hpp"
#include "process.hpp"
#include "server.hpp"

namespace fs = std::filesystem;

namespace {

/**
 * @brief 探活启动器角色（C1 默认角色）
 *
 * 本函数是退出路径，全部输出只用 std::cout（C2），不得调用 MES::print/LOG_*。
 */
int run_launcher(const gateway::gateway_config& cfg) {
    for (const std::string& warning : cfg.warnings) {
        std::cout << "[配置] " << warning << std::endl;
    }

    // ---- C7 缺页提示（启动器为退出路径，只用 std::cout —— 约束 C2）----
    // 常驻角色的 |WAR| 告警见 server.cpp::check_web_root；此处保证双击/命令行
    // 启动器场景下用户也能看到「网页不可用、其余功能正常」的明示。
    // ⚠ 全部文件系统调用都不允许异常逃逸：path 与窄字符串互转在代码页缺字时会抛
    //   std::system_error(1113)，逃出 main 即 0xC0000409（本轮实测根因）。
    try {
        std::error_code ec;
        const fs::path web_root_path = gateway::path_from_utf8(cfg.web_root);
        if (!fs::is_directory(web_root_path, ec) || ec) {
            std::cout << "[网页] web_root 目录缺失（" << cfg.web_root
                      << "），网页不可用，服务其余功能正常" << std::endl;
        } else {
            ec.clear();
            if (!fs::is_regular_file(web_root_path / "index.html", ec) || ec) {
                std::cout << "[网页] 主 html 缺失（" << cfg.web_root
                          << "/index.html），网页不可用，服务其余功能正常" << std::endl;
            }
        }
    } catch (const std::exception& e) {
        std::cout << "[网页] 网页根检查失败（" << e.what()
                  << "），网页不可用，服务其余功能正常" << std::endl;
    } catch (...) {
        std::cout << "[网页] 网页根检查失败（未知异常），网页不可用，服务其余功能正常"
                  << std::endl;
    }

    const uint16_t port = cfg.port;
    const gateway::probe_report probe = gateway::probe_health(port);

    if (probe.result == gateway::probe_result::healthy) {
        std::cout << "网关服务正确：127.0.0.1:" << port
                  << "/health 返回 200 且 status=ok、service=gateway" << std::endl;
        return 0;
    }

    std::cout << "网关未就绪（" << probe.detail << "），拉起后台：--server --port "
              << port << std::endl;

    std::string error;
    if (!gateway::spawn_self_server(port, error)) {
        std::cout << "网关后台启动失败：拉起自身进程失败 —— " << error << std::endl;
        return 1;
    }

    std::string detail;
    if (gateway::wait_until_ready(port, 50, 100, detail)) {
        std::cout << "网关后台已启动：127.0.0.1:" << port << "/health 就绪" << std::endl;
        return 0;
    }

    std::cout << "网关后台启动失败：" << detail << std::endl;
    return 1;
}

/**
 * @brief T8 停机控制端角色（--stop）
 *
 * 流程（方案 T8 实现清单第 3 条）：
 *   1) 探活 probe_health —— 失败报「本机 <port> 无健康实例」退出非 0（C2 全程 std::cout）；
 *   2) 读 gateway.ctl —— 成功则校验 PID 存活 + 端口匹配（C5：不匹配或 PID 死 → 明确
 *      报错提示可删过期控制文件，**绝不误停其它进程**，不发起停机请求）；
 *   3) 取停机凭据：优先控制文件令牌；缺文件/不可读回退 env GW_ADMIN_TOKEN；
 *      再无 → 明确报错退出 2（能跑控制台的人可用，属 C2 口径的运维自证）；
 *   4) http_client POST /admin/shutdown（Bearer；用便捷方法 client.post + set_default_header
 *      注入鉴权/UA，相对路径才会被库补成绝对 URL）；
 *      200 → 打印结果 → 轮询探活确认退出 → 退出 0；非 200 → 报错退出 1。
 */
int run_stop(const gateway::gateway_config& cfg) {
    for (const std::string& warning : cfg.warnings) {
        std::cout << "[配置] " << warning << std::endl;
    }

    const uint16_t port = cfg.port;
    const fs::path exe_dir = file::get_executable_path().parent_path();

    // ---- 1) 探活：确认本机健康实例 ----
    const gateway::probe_report probe = gateway::probe_health(port);
    if (probe.result != gateway::probe_result::healthy) {
        std::cout << "停机失败：本机 " << port << " 无健康实例（" << probe.detail << "）"
                  << std::endl;
        return 1;
    }

    // ---- 2) 控制文件：PID 存活 + 端口匹配校验（C5 防误杀）----
    gateway::local_control_info info;
    std::string ctl_error;
    const bool have_ctl = gateway::read_local_control_file(exe_dir, info, ctl_error);
    std::string credential;   // 停机凭据（Bearer token）
    std::string credential_source;

    if (have_ctl) {
        if (!gateway::pid_alive(info.pid)) {
            std::cout << "停机失败：控制文件过期 —— 记录的 PID " << info.pid
                      << " 已不存在（实例已退出或被强杀），未发起停机请求。" << std::endl;
            std::cout << "处理：确认无网关实例后可删除 " << gateway::to_utf8(exe_dir /
                      gateway::path_from_utf8(gateway::k_local_control_filename))
                      << "；若实例应存活，请检查端口是否为 " << port << "。" << std::endl;
            return 1;
        }
        if (info.port != port) {
            std::cout << "停机失败：控制文件端口 " << info.port << " 与目标端口 " << port
                      << " 不匹配（可能属另一实例），未发起停机请求。" << std::endl;
            std::cout << "处理：用 --port " << info.port << " 重试，或删除过期控制文件"
                      << " gateway.ctl。" << std::endl;
            return 1;
        }
        credential = info.token;
        credential_source = "控制文件 gateway.ctl（一次性令牌）";
    } else {
        // ---- 3) 回退：env GW_ADMIN_TOKEN → 无凭据明确退出 ----
        const char* env_token = std::getenv("GW_ADMIN_TOKEN");
        if (env_token != nullptr && env_token[0] != '\0') {
            credential = env_token;
            credential_source = "环境变量 GW_ADMIN_TOKEN";
        } else {
            std::cout << "停机失败：控制文件不可用（" << ctl_error
                      << "），且未设置 GW_ADMIN_TOKEN 环境变量。" << std::endl;
            std::cout << "可用凭据（任一）：① exe 目录 gateway.ctl（后台启动自动生成）；"
                      << "② 环境变量 GW_ADMIN_TOKEN=台账 admin token。" << std::endl;
            return 2;
        }
    }

    // ---- 4) POST /admin/shutdown（Bearer；便捷方法 client.post + set_default_header）----
    std::cout << "停机：向 127.0.0.1:" << port << "/admin/shutdown 发送停机指令（凭据："
              << credential_source << "）" << std::endl;

    int status_code = 0;
    std::string result_detail;
    try {
        network::api::http_client_config client_cfg;
        client_cfg.base_url = "http://127.0.0.1:" + std::to_string(port);
        client_cfg.connect_timeout_ms = 3000;
        client_cfg.read_timeout_ms = 5000;
        client_cfg.follow_redirects = false;
        client_cfg.keep_alive = false;
        network::api::http_client client(client_cfg);
        // 必须走便捷方法 client.post()：只有 build_request() 会调 build_full_url() 把相对
        // 路径补成绝对 URL，并应用 default_headers_（库 src/network/api/http_client.cpp:
        // 453-492）；直接 send(手工 request) 会透传相对路径，请求行成了空 path，服务端
        // 库层直接 404。鉴权/UA 因此经 set_default_header 注入而非 req.headers。
        client.set_default_header("Authorization", "Bearer " + credential);
        client.set_default_header("User-Agent", "Gateway/1.0 (stop-control)");
        // handler 不读 body，传空串即可（库对空 body 不设 Content-Type）
        const network::http::response resp = client.post("/admin/shutdown", "", "");
        status_code = resp.status_code;
        result_detail = resp.body;
        if (result_detail.empty() && !resp.body_binary.empty()) {
            result_detail.assign(resp.body_binary.begin(), resp.body_binary.end());
        }
    } catch (const std::exception& e) {
        std::cout << "停机失败：请求异常（" << e.what() << "）。" << std::endl;
        return 1;
    } catch (...) {
        std::cout << "停机失败：请求异常（未知）。" << std::endl;
        return 1;
    }

    if (status_code != 200) {
        std::cout << "停机失败：/admin/shutdown 返回 HTTP " << status_code << "（凭据无效或被拒绝；"
                  << "401 = 令牌不匹配，请核对 gateway.ctl 或 GW_ADMIN_TOKEN）。响应："
                  << result_detail << std::endl;
        return 1;
    }

    // ---- 5) 确认退出：轮询探活直至无响应（后台优雅退出约在数百 ms 内完成）----
    std::cout << "停机指令已被接受（HTTP 200），等待后台优雅退出..." << std::endl;
    bool stopped = false;
    for (int i = 0; i < 30; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const gateway::probe_report post = gateway::probe_health(port, 500);
        if (post.result != gateway::probe_result::healthy) {
            stopped = true;
            break;
        }
    }
    if (!stopped) {
        std::cout << "停机异常：指令已接受（200）但 6 秒后 /health 仍有响应 —— "
                  << "后台可能优雅退出卡住（方案明确不做强杀升级，挂账 §10）；"
                  << "可重试 --stop 或手动处理。" << std::endl;
        return 1;
    }
    std::cout << "停机完成：127.0.0.1:" << port << " 的网关实例已优雅退出。" << std::endl;
    return 0;
}

/**
 * @brief 真实主流程（main 顶层兜底之内的实现）
 */
int gateway_main(int argc, char* argv[]) {
    parser::argparse::ArgumentParser parser("gateway");
    parser.set_description(
        "单 exe 网关：默认探活启动器，--server 常驻网关后台（正常由启动器拉起）");

    parser.add_argument("--server", "-s")
        .set_boolean()
        .set_help("以常驻网关后台角色运行");
    parser.add_argument("--stop")
        .set_boolean()
        .set_help("停机控制端：优雅停止本机后台实例（探活→控制文件/admin token→POST /admin/shutdown）");
    parser.add_argument("--port", "-p")
        .set_type<int>()
        .set_help("HTTP 端口，覆盖 gateway.json（无配置默认 8080）");

    parser::argparse::Args args;
    try {
        args = parser.parse_args(argc, argv);
    } catch (const std::exception& e) {
        std::cout << "参数解析失败：" << e.what() << std::endl;
        return 2;
    }

    if (!args.positional().empty()) {
        std::cout << "[参数] 忽略未知位置参数";
        for (const std::string& extra : args.positional()) {
            std::cout << " " << extra;
        }
        std::cout << std::endl;
    }

    // 配置：程序所在目录即 exe 目录；gateway.json 存在则读，不存在全默认且不生成
    const fs::path exe_dir = file::get_executable_path().parent_path();
    gateway::gateway_config cfg = gateway::load_gateway_config(exe_dir);

    // CLI 覆盖文件：--port > gateway.json > 8080（默认值由 load 提供）
    if (args.has("--port")) {
        const int port = args.get_or("--port", 8080);
        if (port < 1 || port > 65535) {
            std::cout << "参数非法：--port 需在 1-65535 之间（收到 " << port << "）"
                      << std::endl;
            return 2;
        }
        cfg.port = static_cast<uint16_t>(port);
    }

    // 网络子系统初始化（探活 http_client 与常驻 http_server 共用，幂等）
    if (!network::init()) {
        std::cout << "网络子系统初始化失败" << std::endl;
        return 1;
    }

    // T8：--stop 是独立角色分支（C1）。--server 与 --stop 并存属参数矛盾，按 --stop
    // 之前先明确报错（不猜测优先级）。
    if (args.has("--stop")) {
        if (args.has("--server")) {
            std::cout << "参数矛盾：--server 与 --stop 不可同时使用" << std::endl;
            return 2;
        }
        return run_stop(cfg);  // 控制端：全程 cout（C2，与启动器一致）
    }

    if (args.has("--server")) {
        return gateway::run_server(cfg);   // 常驻：运行期 MES，退出期 cout（C2）
    }
    return run_launcher(cfg);              // 启动器：全程 cout（C2）
}

} // namespace

int main(int argc, char* argv[]) {
    // ---- 顶层兜底（T3 崩溃修复）：任何异常都不允许逃出 main ----
    // 实测根因：exe 目录含中文时 std::filesystem::path::string() 抛
    // std::system_error(1113 ERROR_NO_UNICODE_TRANSLATION)，异常逃出 main 触发
    // std::terminate → abort → 进程以 0xC0000409 退出（Windows 事件日志无 1000 记录）。
    // 该转换走系统 ACP（Win32 层），**不受 C++ locale / C 运行库本地化设置影响**，故
    // 曾经在 main 首行的「本地化 + 全局 locale 切换」既不解决崩溃、又引入千分位数字
    // 污染，已在 T3 修复轮整体移除。真正防线是 path_text.hpp 的 UTF-8 通道 + 各调用点
    // try/catch（gateway_config.cpp / static_web.cpp）+ 此处最后一道闸门：
    // 保证即使库内部或将来新增代码再抛异常，也只打印并返回非 0，不崩溃。
    try {
        return gateway_main(argc, argv);
    } catch (const std::exception& e) {
        std::cout << "网关异常终止：" << e.what() << std::endl;
        return 3;
    } catch (...) {
        std::cout << "网关异常终止：未知异常" << std::endl;
        return 3;
    }
}