/**
 * @file role_run.cpp
 * @brief 本地运行会话角色实现（--run <模型名>，T7）
 *
 * 主流程（每一步失败都给明确中文原因 + 对应退出码；任何失败路径都回滚已做
 * 的副作用）：
 *   1. exe 目录 -> 2. config 就绪 -> 3. 定位模型目录（与后端同一口径）
 *   -> 4. 定位唯一权重 gguf -> 5. 读运行参数 -> 6. 资源闸门 try_acquire
 *   -> 7. 拉起 llama-server（置空 shutdown_path 走强杀兜底）-> 8. 登记
 *   run_registry（真实 PID）-> 9. wait_ready -> 10. 交互循环
 *   -> 11. 统一收尾：stop() -> 清注册表 -> release(req)。
 *
 * 传输口径：用 T1 交付的 comm::llama::StreamTransport（make_stream_socket_transport）
 * 直连 llama 监听端口读 SSE，逐 token 输出；结束判定只依据 SSE 事件边界
 * （done 事件 / stop 标志），绝不依赖 EOF（ProcessPipe::detach 的 stdout 无 EOF
 * 已知坑）。http_client 禁用于流式（chunked 4096 静默截断缺陷，C8）。
 *
 * 约束：
 *   C1 闸门与拉起都在本进程内用库接口完成，不反向调后端 /api/command 或
 *      /api/resource/*；不联网、不访问魔搭/GitHub。
 *   C3 退出码 0/1/2/3（业务失败 1、参数类 2、探测/拉起/就绪失败 3）。
 *   C4 中文路径只走 path_text.h 的 u8 通道；输出只用 std::cout/std::cerr。
 *   C5 llama-server 主线无 shutdown 端点 ⇒ shutdown_path 置空，stop() 强杀兜底；
 *      不碰 --server 的 g_running -> http_server.stop() 链。
 *   C6 绝不 bind/探测/杀 8765 上的用户自有实例（端口由 run_plan 侧拒绝）。
 */

#include "roles/role_run.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <map>
#include <string>
#include <system_error>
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
#include "communication/llama/llama_server.hpp"
#include "communication/llama/llama_stream_transport.hpp"
#include "communication/llama/llama_types.hpp"
#include "file/path.hpp"
#include "registry/run_registry.h"
#include "resource/resource_gate.h"
#include "roles/cleanup_guard.h"
#include "roles/interruptible_line_reader.h"
#include "roles/job_object_guard.h"
#include "roles/run_chat.h"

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

/// llama-server 就绪等待上限：模型加载慢，给足（方案 §6 T7「给足」）
constexpr int kReadyTimeoutMs = 120000;
constexpr int kReadyIntervalMs = 200;

// 交互循环的流超时（kStreamTimeoutMs）、连续失败提示阈值（kErrorHintThreshold）
// 与请求体构造（build_stream_body）随循环一起搬到了 roles/run_chat.cpp。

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

    // ---- 2) 运行参数 ----
    std::vector<std::string> param_warnings;
    const std::map<std::string, std::string> params =
        load_runtime_params(exe_dir, param_warnings);

    // ---- 3) 启动计划（模型目录 + 权重 gguf + 端口 + argv 映射；纯只读）----
    int plan_exit = 0;
    std::string plan_error;
    const RunLaunchPlan plan = build_run_launch_plan(model_name, cfg.models_dir, params,
                                                     opts.port, plan_exit, plan_error);
    if (plan_exit != 0) {
        std::cerr << plan_error << std::endl;
        return plan_exit;
    }

    // ---- 4) llama-server 可执行文件（不存在只提示，绝不自动安装）----
    const fs::path server_exe = exe_dir / "bin" / "llama-server.exe";
    std::error_code ec;
    if (!fs::is_regular_file(server_exe, ec) || ec) {
        std::cerr << "未安装 llama-server，请先执行：ling_shu --install llama" << std::endl;
        std::cerr << "（期望路径：" << to_utf8(server_exe) << "）" << std::endl;
        return 1;
    }

    // ---- 5) 资源闸门：predict_requirement + try_acquire ----
    // 口径与后端 /api/resource/query 完全一致：传模型目录（resource_api.cpp:256-259）
    std::string predict_error;
    const ResourceRequirement requirement =
        predict_requirement(plan.model_dir, params, predict_error);
    if (!requirement.input_valid) {
        std::cerr << "资源闸门：模型路径无效（"
                  << (predict_error.empty() ? requirement.note : predict_error) << "）"
                  << std::endl;
        return gate_exit_code(GateStatus::invalid_input);  // 2
    }

    const GateDecision decision = try_acquire(requirement);
    if (decision.status != GateStatus::ok) {
        std::cerr << "资源闸门拒绝加载：" << decision.reason << std::endl;
        if (!decision.detail.empty()) {
            std::cerr << "  明细：" << decision.detail << std::endl;
        }
        if (!requirement.note.empty()) {
            std::cerr << "  预测说明：" << requirement.note << std::endl;
        }
        return gate_exit_code(decision.status);  // 1 / 2 / 3
    }
    const bool gate_acquired = true;
    if (decision.degraded) {
        std::cout << "[闸门] 降级放行：" << decision.reason << std::endl;
    }

    // ---- 6) 拉起 llama-server ----
    comm::llama::LlamaServer srv;
    comm::llama::ServerConfig sc;
    sc.executable_path = to_utf8(server_exe);
    sc.model_path = plan.gguf_path;
    sc.host = "127.0.0.1";
    sc.port = static_cast<std::uint16_t>(plan.llama_port);
    sc.extra_args = plan.extra_args;
    sc.shutdown_path = "";  // C5：主线无 shutdown 端点，stop() 走强杀兜底
    sc.ready_timeout_ms = kReadyTimeoutMs;
    sc.ready_interval_ms = kReadyIntervalMs;
    sc.stop_grace_ms = 3000;

    bool registry_registered = false;
    std::string run_token;
    RunRegistry reg(exe_dir / "run_registry.json");

    // 启动期清理历史死条目：外部强杀或崩溃的旧 --run 进程不会走 cleanup，
    // 注册表可能残留已退出进程的 token/PID。只删"确认已死"的条目、绝不 kill
    // 任何进程（C6）；注册本会话新条目之前做一次，避免新旧条目混淆。
    {
        std::string prune_error;
        const int pruned = reg.prune_dead_entries({}, &prune_error);
        if (pruned > 0) {
            std::cout << "[注册表] 已清理 " << pruned << " 条失效会话记录" << std::endl;
        }
        if (!prune_error.empty()) {
            std::cerr << "[注册表] 清理失效会话记录失败：" << prune_error << std::endl;
        }
    }

    // 统一收尾：停进程 -> 清注册表 -> 释放闸门记账（幂等，所有退出路径共用）
    bool cleaned_up = false;  // 幂等标志：显式 cleanup 与 RAII guard 只允许生效一次
    const auto cleanup = [&](const char* reason) {
        if (cleaned_up) return;
        cleaned_up = true;
        // 6a) 停 llama-server（未 start 时 stop() 返回 invalid_state，忽略）
        if (srv.state() != comm::llama::ServerState::idle) {
            const auto stopped = srv.stop();
            if (stopped.ok()) {
                std::cout << "[停机] llama-server 已停止（"
                          << (stopped.value().graceful ? "优雅" : "强制兜底")
                          << (stopped.value().was_running ? "" : "，进程已自行退出") << "）"
                          << std::endl;
            } else {
                std::cerr << "[停机] 停止 llama-server 失败：" << stopped.error_string()
                          << std::endl;
            }
        }
        // 6b) 清运行注册表（失败只提示，不影响退出码）
        if (registry_registered && !run_token.empty()) {
            std::string remove_error;
            if (!reg.remove_by_token(run_token, remove_error)) {
                std::cerr << "[注册表] 清理会话记录失败：" << remove_error << std::endl;
            }
        }
        // 6c) 释放闸门记账
        if (gate_acquired) {
            release(requirement);
        }
        if (reason != nullptr && reason[0] != '\0') {
            std::cout << reason << std::endl;
        }
    };

    // ---- 6) 拉起 + 登记 + 就绪（任何栈展开路径都必须走到 cleanup）----
    // RAII 守卫在 start() 之前武装：即便后续某处抛出非 std::exception 的异常、
    // 被 main.cpp 的 catch (...) 吞掉，本守卫的析构也会执行 cleanup()，
    // 保证 stop / remove_by_token / release 三条收尾都跑到（T7 遗留项③）。
    CleanupGuard cleanup_guard([&]() { cleanup(""); });

    // 强杀兜底（T11）：Windows Job Object 收管本次启动的 llama-server。正常退出
    // 走 cleanup()（srv.stop）；外部 Stop-Process -Force 或异常崩溃时栈不展开、
    // cleanup 不执行，OS 会在最后一个 Job 句柄关闭时按 KILL_ON_JOB_CLOSE 自动
    // 终止收管的子进程，避免留下孤儿 llama-server。只对本次 srv 亲自启动的
    // 进程 assign，绝不扫描/收管 8765/8081/8082 用户自有实例（C6）。
    // 创建/收管失败都只打日志，回退到原有 cleanup 强杀路径，不影响会话功能。
    JobObjectGuard job_guard;
    const bool job_created = job_guard.create();
    if (!job_created) {
        std::cerr << "[进程守护] 创建 Job Object 失败：" << job_guard.error()
                  << "；强杀场景回退到原 cleanup 兜底" << std::endl;
    }

    const auto started = srv.start(sc);
    if (!started.ok()) {
        std::cerr << "拉起 llama-server 失败：" << started.error_string() << std::endl;
        std::cerr << "  可执行文件：" << sc.executable_path << std::endl;
        cleanup("");
        return 3;
    }

    // start() 已返回成功，原生进程 HANDLE 在进程存续期有效：立即 assign，
    // 不经过 OpenProcess，既无 PID 复用竞态，也不会误收管外部进程（C6）。
    if (job_created) {
        std::string assign_error;
        if (!job_guard.assign(srv.native_process_handle(), &assign_error)) {
            std::cerr << "[进程守护] 收管 llama-server 失败：" << assign_error
                      << "；强杀场景回退到原 cleanup 兜底" << std::endl;
        }
    }

    // ---- 7) 登记运行注册表（拉起成功后一次性登记，PID 直接带上）----
    // 时机理由：PID 只有 spawn 之后才有；登记放在 wait_ready 之前，使模型加载
    // 期间（可能数十秒）外部 /api/resource/release 就能按 token/PID 定位并强制
    // 终止本会话（resource_api.cpp:289-375 的契约），不必等就绪。
    RunRegistryEntry entry;
    entry.run_token = RunRegistry::generate_run_token();
    entry.model = model_name;
    entry.params = params;
    entry.pid = static_cast<std::int64_t>(srv.process_id());
    entry.note = "run-session";
    if (entry.run_token.empty()) {
        std::cerr << "生成 run-token 失败，无法登记运行会话" << std::endl;
        cleanup("");
        return 1;
    }
    std::string register_error;
    if (!reg.register_entry(entry, register_error)) {
        std::cerr << "登记运行会话失败：" << register_error << std::endl;
        cleanup("");
        return 1;
    }
    registry_registered = true;
    run_token = entry.run_token;

    // ---- 8) 等待就绪 ----
    const auto ready = srv.wait_ready();
    if (!ready.ok()) {
        std::cerr << "llama-server 未就绪：" << ready.error_string() << std::endl;
        cleanup("");
        return 3;
    }

    // ---- 9) Ctrl+C handler（只置位，不打印不做业务）----
    // T8 修复（原 T7 遗留④）：handler 只把 g_run_interrupted 置位，而主线程此前
    // 阻塞在同步的 std::getline(std::cin, line) 上，标志变化不会让阻塞读返回，
    // 按 Ctrl+C 后必须**再敲一次回车**才退出会话。
    // 现在读路径换成 InterruptibleLineReader（见本文件顶部注释）：后台线程仍用
    // std::getline 读原始字节流，主线程以 50ms 粒度 wait_for 轮询标志，因此
    // Ctrl+C 后 ~50–100ms 内 read_line 即返回 false，循环补一条中断提示后退出，
    // 之后照常走 cleanup()（stop / remove_by_token / release 全部执行）。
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

    // ---- 10) 交互循环（仿 ollama；循环体抽在 roles/run_chat.cpp，依赖注入）----
    std::cout << "\n灵枢会话已就绪\n"
              << "  模型：" << model_name << "\n"
              << "  llama-server：http://127.0.0.1:" << plan.llama_port << "\n"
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
    chat_io.process_alive = [&srv]() { return srv.process_alive(); };
    chat_io.process_exit_code = [&srv]() { return srv.process_exit_code(); };
    chat_io.stream_transport = comm::llama::make_stream_socket_transport();
    // T10b：读 gguf 元数据上限，推导 history 字符预算（context_length 显式设置
    // 优先，否则兜底引用模型上下文，见 runtime_params.h 的 effective_context_tokens）。
    const ModelFixedParams fixed =
        inspect_model_fixed_params_in_dir(model_name, plan.model_dir);
    const int effective_tokens = effective_context_tokens(params, fixed.max_context_length);
    const std::size_t history_budget_chars = history_char_budget(effective_tokens);
    run_chat_loop(static_cast<uint16_t>(plan.llama_port), params, chat_io,
                  history_budget_chars);

#ifdef _WIN32
    if (ctrl_registered != FALSE) {
        SetConsoleCtrlHandler(on_console_ctrl, FALSE);
    }
#endif

    // ---- 11) 统一收尾 + 退出摘要 ----
    const unsigned long exit_code = srv.process_exit_code();
    cleanup("");
    std::cout << "[退出] 会话结束：模型 " << model_name << "，llama 端口 " << plan.llama_port
              << "，run-token 已清理，闸门记账已释放";
    if (exit_code != 0) {
        std::cout << "（llama-server exit_code=" << exit_code << "）";
    }
    std::cout << std::endl;
    return 0;
}

}  // namespace lingshu
