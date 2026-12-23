/**
 * @file role_run.cpp
 * @brief 本地运行会话角色实现（--run <模型名>，T7 建立，T6 改为后端 v1 API 客户端）
 *
 * 主流程（每一步失败都给明确中文原因 + 对应退出码；任何失败路径都回滚已做
 * 的副作用）：
 *   1. exe 目录 -> 2. config 就绪 -> 3. 读运行参数 -> 4. 定位模型目录与权重
 *   gguf（与后端同一口径，前置校验）-> 5. 探活/复用灵枢后端（lingshu.ctl 优先），
 *   没有可用实例则重入自身 --server 拉起 -> 6. 取 ctl 会话令牌（v1_auth=true
 *   时必取，取不到明确报错、绝不绕过）-> 7. 交互循环：POST
 *   /lingshu/v1/chat/completions 真流式读 SSE -> 8. 统一收尾：本会话亲自拉起
 *   的后端才停（复用的实例不动）。
 *
 * 所有权（方案 4 关键决策「所有权」，T6 裁定，不得更改）：llama-server 进程、
 * RunRegistry、闸门 acquire/release、任务 token 全归常驻后端；--run 与外部
 * /v1/* 都只是 API 客户端。因此本文件不再拉起 LlamaServer、不再登记
 * RunRegistry、不再走资源闸门、不再安装外部调控钩子（这些全在后端完成）。
 *
 * 传输口径：用 T1 交付的 comm::llama::StreamTransport（make_stream_socket_transport）
 * 连后端 127.0.0.1:<后端端口> 读 SSE，逐 token 输出；结束判定只依据 SSE 事件
 * 边界（done 事件 / stop 标志），绝不依赖 EOF（ProcessPipe::detach 的 stdout 无
 * EOF 已知坑）。http_client 禁用于流式（chunked 4096 静默截断缺陷，C8）。
 *
 * 约束：
 *   C1 与后端只经 /lingshu/v1/* 会话端点通信，不反向调 /api/command 或
 *      /api/resource/*；不联网、不访问魔搭/GitHub。
 *   C3 退出码 0/1/2/3（业务失败 1、参数类 2、后端拉起/就绪失败 3）。
 *   C4 中文路径只走 path_text.h 的 u8 通道；输出只用 std::cout/std::cerr。
 *   C6 绝不 bind/探测/杀 8765 上的用户自有实例；停后端只走 POST
 *      /admin/shutdown（Bearer ctl 令牌），绝不按端口扫杀任何进程。
 *   C11 会话令牌只从 lingshu.ctl 取（ctl token），与任务 token 严格分离。
 */

#include "roles/role_run.h"
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <map>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "commands/run_plan.h"
#include "commands/runtime_params.h"
#include "config/lingshu_config.h"
#include "config/path_text.h"
#include "communication/llama/llama_stream_transport.hpp"
#include "file/path.hpp"
#include "registry/run_registry.h"
#include "roles/cleanup_guard.h"
#include "roles/frontend_protocol.h"
#include "roles/interruptible_line_reader.h"
#include "roles/run_chat.h"
#include "server/ctl_file.h"

namespace fs = std::filesystem;

namespace lingshu {
namespace {

/// Ctrl+C 中断标志：handler 内只置位，不做任何业务与打印（异步信号安全）
std::atomic<bool> g_run_interrupted{false};

#ifdef _WIN32
BOOL WINAPI on_console_ctrl(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT || event == CTRL_CLOSE_EVENT) {
        g_run_interrupted.store(true);
        // 返回 TRUE 表示已处理：不再走默认的强制终止路径（避免 0xC0000409 类崩溃）
        return TRUE;
    }
    return FALSE;
}
#endif

/**
 * 可中断的一行读：见 roles/interruptible_line_reader.h（T8 修掉 T7 遗留④）。
 * 生产实例在 run_session 里创建，source 仍是 std::getline(std::cin, line)——
 * 控制台编码口径不变，只是把「阻塞等待」换成可按 g_run_interrupted 打断的轮询。
 */

/// 后端就绪轮询：100 次 x 100ms（本机 loopback 拒连是即时的，正常 1~2 次命中）
constexpr int kBackendReadyAttempts = 100;
constexpr int kBackendReadyIntervalMs = 100;
/// 后端退出确认轮询：/health 消失 10s 上限；注册表 jit 条目清理 15s 上限
constexpr int kBackendStopHealthAttempts = 100;
constexpr int kBackendStopRegistryAttempts = 150;
constexpr int kPollIntervalMs = 100;

/// RunRegistry 里是否还有后端 jit 会话条目（条目在 llama 停止之后才被移除，
/// 故条目清空即证明后端退出链已把 llama 收掉；只读查询，绝不删除任何条目）
bool has_v1_jit_entries(const fs::path& exe_dir) {
    RunRegistry reg(exe_dir / "run_registry.json");
    for (const RunRegistryEntry& entry : reg.list_all()) {
        if (entry.note == "v1-jit-session") {
            return true;
        }
    }
    return false;
}

/**
 * 停掉本会话亲自拉起的后端（复用的实例绝不碰）。
 *
 * 只走 POST /admin/shutdown（Bearer ctl 令牌，与 --stop 同一端点），随后轮询
 * /health 确认退出，再等 RunRegistry 的 jit 条目清空（后端退出链在 http 停止
 * 之后才卸载 llama 并删条目）。任何一步失败只打印提示，绝不按端口扫杀进程（C6）。
 */
void stop_spawned_backend(uint16_t port, const std::string& token,
                          const fs::path& exe_dir) {
    if (port == 0) {
        return;
    }
    if (token.empty()) {
        std::cerr << "[停机] 取不到 ctl 令牌，本会话拉起的后端未停（可执行 ling_shu --stop）"
                  << std::endl;
        return;
    }
    int http_status = 0;
    std::string error;
    if (!request_shutdown(port, token, http_status, error)) {
        std::cerr << "[停机] 后端停机请求失败：" << error << std::endl;
        return;
    }
    if (http_status != 200) {
        std::cerr << "[停机] 后端停机请求被拒（HTTP " << http_status
                  << "），可执行 ling_shu --stop 重试" << std::endl;
        return;
    }

    bool health_gone = false;
    for (int i = 0; i < kBackendStopHealthAttempts; ++i) {
        if (probe_health(port, 300).result != health_probe_result::healthy) {
            health_gone = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kPollIntervalMs));
    }
    if (!health_gone) {
        std::cerr << "[停机] 后端仍在响应 /health，未确认退出（可执行 ling_shu --stop 重试）"
                  << std::endl;
        return;
    }

    bool registry_clean = false;
    for (int i = 0; i < kBackendStopRegistryAttempts; ++i) {
        if (!has_v1_jit_entries(exe_dir)) {
            registry_clean = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kPollIntervalMs));
    }
    if (!registry_clean) {
        std::cerr << "[停机] 后端已退出，但 run_registry.json 仍有 v1 会话条目"
                  << "（可检查注册表或执行 ling_shu --stop）" << std::endl;
        return;
    }
    std::cout << "[停机] 本会话拉起的灵枢后端已退出（llama 与注册表条目已清理）" << std::endl;
}

}  // namespace

int run_session(const CliOptions& opts) {
    // ---- 0) 前置：操作数与 socket 层 ----
    if (opts.operands.empty()) {
        // cli_parser 已保证恰好 1 个；此处是防御性兜底（不改退出码语义）
        std::cerr << "参数错误：--run 需要模型名" << std::endl;
        return 2;
    }
    const std::string model_name = opts.operands.front();
    ensure_socket_layer();

    const fs::path exe_dir = file::get_executable_path().parent_path();

    // ---- 1) config 就绪（失败不阻断，沿用既有范式）----
    std::string config_error;
    ensure_default_config(exe_dir, config_error);

    const LingshuConfig cfg = load_config(exe_dir);

    // ---- 2) 运行参数（T1：读 config/model/<模型>/params.json，未命中回内置默认）----
    std::vector<std::string> param_warnings;
    const std::map<std::string, std::string> params =
        load_runtime_params(exe_dir, model_name, param_warnings);

    // T1：上下文预算取该模型 params.json 的值（缺目录缺文件回内置默认 0），
    // 不再取 config.json 快照；键缺省由 load_model_params 保证存在
    int context_budget_tokens = 0;
    {
        const auto budget_it = params.find("context_budget_tokens");
        if (budget_it != params.end()) {
            try {
                std::size_t pos = 0;
                const long long value = std::stoll(budget_it->second, &pos, 10);
                if (pos == budget_it->second.size() && value >= 0 &&
                    value <= 1048576LL) {
                    context_budget_tokens = static_cast<int>(value);
                }
            } catch (...) {
                // 非法值按 0（不设限）处理，读侧本已告警
            }
        }
    }

    // ---- 3) 启动计划（只读前置校验：模型目录 + 权重 gguf + 固定内参）----
    // T6：llama 端口归后端分配，这里固定传 0，不在前端占用/选择任何 llama 端口；
    // 闸门判定也已移到后端 v1 侧（四参 predict_requirement + config 预算）。
    int plan_exit = 0;
    std::string plan_error;
    const RunLaunchPlan plan = build_run_launch_plan(model_name, cfg.models_dir, params,
                                                     0, plan_exit, plan_error,
                                                     context_budget_tokens);
    if (plan_exit != 0) {
        std::cerr << plan_error << std::endl;
        return plan_exit;
    }

    // ---- 收尾接线（在拉起后端之前武装：异常路径也要停掉自启实例）----
    uint16_t backend_port = 0;
    bool spawned_backend = false;  // 只有本进程亲自拉起的后端才由本会话停机
    std::string ctl_token;         // ctl 会话令牌（C11，与任务 token 分离）
    bool cleaned_up = false;       // 幂等标志：显式 cleanup 与 RAII guard 只生效一次
    const auto cleanup = [&](const char* reason) {
        if (cleaned_up) return;
        cleaned_up = true;
        if (spawned_backend) {
            stop_spawned_backend(backend_port, ctl_token, exe_dir);
        }
        if (reason != nullptr && reason[0] != '\0') {
            std::cout << reason << std::endl;
        }
    };
    // RAII 守卫：即便后续某处抛出非 std::exception 异常、被 main.cpp 的
    // catch (...) 吞掉，析构也会执行 cleanup() 停掉自启后端（T7 遗留项③同构）。
    CleanupGuard cleanup_guard([&]() { cleanup(""); });

    // ---- 4) 后端：复用 lingshu.ctl 记录的实例，否则重入自身 --server 拉起 ----
    CtlInfo ctl;
    std::string ctl_error;
    const bool ctl_ok = ctl_usable(exe_dir, 0, ctl, ctl_error);
    const bool explicit_port = opts.port >= 1 && opts.port <= 65535;

    if (ctl_ok && ctl.port > 0) {
        // 单实例只观测不杀（与 --stop / 启动器同口径）：已有活实例一律复用
        backend_port = ctl.port;
        if (explicit_port && opts.port != static_cast<int>(backend_port)) {
            std::cout << "[后端] 已有灵枢后端运行于 127.0.0.1:" << backend_port
                      << "，复用该实例（--port " << opts.port << " 被忽略）" << std::endl;
        }
        const health_probe_report existing = probe_health(backend_port, 800);
        if (existing.result != health_probe_result::healthy) {
            std::cerr << "灵枢后端未就绪（lingshu.ctl 记录 PID " << ctl.pid
                      << " 存活但 /health 无响应：" << existing.detail << "）" << std::endl;
            std::cerr << "可执行 ling_shu --stop 清理残留实例后重试" << std::endl;
            cleanup("");
            return 3;
        }
        std::cout << "[后端] 复用已在运行的灵枢后端：http://127.0.0.1:" << backend_port
                  << std::endl;
    } else {
        backend_port = explicit_port ? static_cast<uint16_t>(opts.port)
                                     : launcher_resolve_port(false, 0, cfg.port);
        const health_probe_report probe = probe_health(backend_port, 800);
        if (probe.result == health_probe_result::healthy) {
            // 端口上有健康后端但 ctl 不可用（并发实例或 ctl 被删）：复用且不接管
            std::cout << "[后端] 复用端口 " << backend_port
                      << " 上的灵枢后端（lingshu.ctl 不可用：" << ctl_error << "）"
                      << std::endl;
        } else {
            std::string spawn_error;
            if (!spawn_self_server(backend_port, spawn_error)) {
                std::cerr << "灵枢后端拉起失败：" << spawn_error << std::endl;
                cleanup("");
                return 3;
            }
            spawned_backend = true;
            std::string ready_detail;
            if (!wait_until_ready(backend_port, kBackendReadyAttempts,
                                  kBackendReadyIntervalMs, ready_detail)) {
                std::cerr << "灵枢后端就绪等待失败：" << ready_detail << std::endl;
                cleanup("");  // 自启实例未就绪也收掉，不留残进程
                return 3;
            }
            std::cout << "[后端] 灵枢后端已就绪（本会话拉起）：" << ready_detail << std::endl;
        }
    }

    // ---- 5) ctl 会话令牌（v1_auth=true 时必取；取不到就明确报错，绝不绕过）----
    CtlInfo session_ctl;
    std::string session_ctl_error;
    if (ctl_usable(exe_dir, backend_port, session_ctl, session_ctl_error)) {
        ctl_token = session_ctl.token;
    } else if (cfg.v1_auth) {
        std::cerr << "v1_auth 已开启，但取不到 ctl 会话令牌（" << session_ctl_error
                  << "），拒绝匿名访问 /lingshu/v1/*（鉴权不绕过）" << std::endl;
        cleanup("");
        return 3;
    } else {
        std::cout << "[提示] lingshu.ctl 不可用（" << session_ctl_error
                  << "），v1_auth=false 按匿名访问后端" << std::endl;
    }

    // ---- 6) Ctrl+C handler（只置位，不打印不做业务）----
    // T8 修复（原 T7 遗留④）：handler 只把 g_run_interrupted 置位，而主线程此前
    // 阻塞在同步的 std::getline(std::cin, line) 上，标志变化不会让阻塞读返回，
    // 按 Ctrl+C 后必须再敲一次回车才退出会话。
    // 现在读路径换成 InterruptibleLineReader（见本文件顶部注释）：后台线程仍用
    // std::getline 读原始字节流，主线程以 50ms 粒度 wait_for 轮询标志，因此
    // Ctrl+C 后 ~50-100ms 内 read_line 即返回 false，循环补一条中断提示后退出，
    // 之后照常走 cleanup()（停自启后端）。
    // 控制台编码口径不变：仍然只读字节流、不改成 ReadConsoleW 自读一行
    // （UTF-16→UTF-8、回显、提示串时序风险大），中文输入行为与 T7 一致。
    // 自动化侧：test_lingshu_run_e2e 的 interrupt_flag_exits_immediately 覆盖
    // 「标志已置位则不再读」，interrupt_during_read_line_notifies_and_exits 覆盖
    // 「阻塞读期间置位 → read_line 返回 false → 打中断提示 → 退 0」。
#ifdef _WIN32
    const BOOL ctrl_registered = SetConsoleCtrlHandler(on_console_ctrl, TRUE);
    if (ctrl_registered == FALSE) {
        std::cerr << "[提示] 注册 Ctrl+C 处理器失败，请用 exit 退出会话" << std::endl;
    }
#endif

    // ---- 7) 交互循环（仿 ollama；循环体抽在 roles/run_chat.cpp，依赖注入）----
    std::cout << "\n灵枢会话已就绪\n"
              << "  模型：" << model_name << "\n"
              << "  后端：http://127.0.0.1:" << backend_port
              << "（POST /lingshu/v1/chat/completions 真流式）\n"
              << "  llama-server 由后端持有，本进程只作 v1 API 客户端\n"
              << "  输入内容回车提交；exit / quit / /bye 退出（Ctrl+C 同样退出）\n"
              << std::endl;

    ChatIo chat_io;
    // 可中断读（T8）：后台线程独占 std::getline(std::cin)，主线程只轮询队列 + 中断标志。
    // 实现见 roles/interruptible_line_reader.h；detach 线程不 join，避免退出又卡住。
    InterruptibleLineReader line_reader(
        [](std::string& line) { return static_cast<bool>(std::getline(std::cin, line)); },
        &g_run_interrupted);
    chat_io.read_line = [&line_reader](std::string& line) { return line_reader.read_line(line); };
    chat_io.out = [](const std::string& text) { std::cout << text << std::flush; };
    chat_io.err = [](const std::string& text) { std::cerr << text << std::endl; };
    chat_io.interrupted = &g_run_interrupted;
    // 后端存活探活（T6）：流错误后据此判定「后端已死则结束会话」；后端退出码
    // 探活口径取不到，留空按 0 打印。
    chat_io.process_alive = [backend_port]() {
        return probe_health(backend_port, 400).result == health_probe_result::healthy;
    };
    chat_io.stream_transport = comm::llama::make_stream_socket_transport();
    // T10b：读 gguf 元数据上限，推导 history 字符预算（context_length 显式设置
    // 优先，否则兜底引用模型上下文，见 runtime_params.h 的 effective_context_tokens）。
    const ModelFixedParams fixed =
        inspect_model_fixed_params_in_dir(model_name, plan.model_dir);
    const int effective_tokens = effective_context_tokens(params, fixed.max_context_length);
    const std::size_t history_budget_chars = history_char_budget(effective_tokens);
    run_chat_loop(model_name, backend_port, params, chat_io, history_budget_chars,
                  ctl_token);

#ifdef _WIN32
    if (ctrl_registered != FALSE) {
        SetConsoleCtrlHandler(on_console_ctrl, FALSE);
    }
#endif

    // ---- 8) 统一收尾 + 退出摘要 ----
    cleanup("");
    std::cout << "[退出] 会话结束：模型 " << model_name << "，后端端口 " << backend_port
              << (spawned_backend ? "，本会话拉起的后端已停机"
                                  : "，复用的后端保持运行")
              << "，前端历史与会话状态已随进程释放" << std::endl;
    return 0;
}

}  // namespace lingshu
