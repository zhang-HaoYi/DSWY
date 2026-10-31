// ============================================================================
// 智能体陪伴 —— AI::agent 自流转轮转引擎的控制台接入示例
// ============================================================================
//
// 本示例做五件事：
//   1. 按仓内既有惯例加载主 / 外援 llm_config（AI/client 工厂通道：
//      res/llm_config.json + LLM_* 环境变量覆盖，见 include/AI/client/factory.h）；
//   2. 装载 <exe 目录>/config 三段预设（缺失时走内置兜底，仍可启动）；
//   3. 构造 AI::agent::agent_loop 并 start()（默认轮间无最小间隔）；
//   4. 独立 stdin 线程读用户输入 submit，主输出侧在回调里打印每轮的
//      工具调用 / 摘要 / 回答与硬错；
//   5. Ctrl+C 与 /quit 走同一条干净停机路径（stop() → 等轮次边界 → 汇总退出）。
//
// 运行（llm_config 走相对当前工作目录的 res/llm_config.json，预设走 exe 目录，
// 建议以 exe 目录为工作目录启动）：
//   build/bin/<配置>/智能体陪伴/agent_companion.exe
//
// 主 LLM 环境变量（factory.h 既有名字，本示例不新造）：
//   LLM_DEFAULT_BACKEND / LLM_DEFAULT_MODEL / LLM_API_KEY / LLM_BASE_URL / LLM_TIMEOUT
//   以及按后端的 LLM_OPENAI_* / LLM_ANTHROPIC_* / LLM_MIMO_* / LLM_LMSTUDIO_BASE_URL
// 外援环境变量（本示例命名沿用 LLM_* 族）：
//   LLM_HELPER_BACKEND  外援后端名；不设置即不配外援（引擎按设计只告警一次）
//   LLM_HELPER_MODEL    外援模型名（可选，覆盖配置文件里的 default_model）
// ============================================================================

#include "AI/agent/agent.hpp"
#include "AI/agent/preset.hpp"
#include "AI/client/factory.h"
#include "file/path.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

namespace {

    // 退出标志：Ctrl+C（SIGINT）与 /quit、stdin EOF 三处都只置位，
    // 由主线程 100ms 轮询发现后走统一停机流程
    std::atomic<bool> g_quit{false};

    // 回调在工作线程发出、stdin 线程也打印：用同一把锁串行化整行输出
    std::mutex g_io_mutex;

    void emit(const std::string& line) {
        std::lock_guard<std::mutex> lock(g_io_mutex);
        std::cout << line << std::endl;   // endl 即刷，交互与重定向都不丢
    }

    // 中文路径走 u8string() 中转（仓内 D7 口径：避免 ACP 窄转换打成乱码）
    std::string path_to_utf8(const std::filesystem::path& p) {
        const std::u8string u8 = p.u8string();
        return std::string(u8.begin(), u8.end());
    }

    std::string env_or_empty(const char* name) {
        const char* value = std::getenv(name);
        return value ? std::string(value) : std::string();
    }

    // 回调文本截断：工具结果可能极长，展示侧只留前缀
    std::string clip(const std::string& text, std::size_t limit) {
        if (text.empty()) return "(空)";
        if (text.size() <= limit) return text;
        std::string one_line = text.substr(0, limit);
        for (char& c : one_line) {
            if (c == '\n' || c == '\r') c = ' ';
        }
        return one_line + " …(全文 " + std::to_string(text.size()) + " 字符)";
    }

    std::string mask_key(const std::string& key) {
        if (key.empty()) return "<未设置>";
        if (key.size() <= 8) return std::string(key.size(), '*');
        return key.substr(0, 4) + "…" + std::to_string(key.size()) + " 字符";
    }

    // SIGINT 只置标志：不在信号处理器里做任何 I/O 或加锁
    void on_sigint(int /*signum*/) {
        g_quit.store(true);
    }

    // -----------------------------------------------------------------------
    // 每轮回调（工作线程发出）：打印工具调用 / 摘要 / 回答 / 外援
    // -----------------------------------------------------------------------
    void print_turn(const AI::agent::agent_turn& turn) {
        std::ostringstream out;
        out << "━━ 第 " << turn.round << " 轮 ━━"
            << "  llm调用=" << turn.llm_calls
            << "  摘要重试=" << turn.summary_retries
            << (turn.silent ? "  [静默轮]" : "")
            << (turn.parse_failed ? "  [解析失败→按空输出继续]" : "")
            << (turn.aborted ? "  [被 stop 中断]" : "");

        out << "\n[输入] " << (turn.user_message.empty() ? "(静默，本轮无用户输入)"
                                                          : clip(turn.user_message, 200));

        if (turn.tools.empty()) {
            out << "\n[工具] (本轮无工具调用)";
        } else {
            for (const auto& tool : turn.tools) {
                out << "\n[工具] " << tool.name
                    << " " << clip(tool.args_json, 200)
                    << " → " << (tool.executed ? "已执行" : "已拒绝(本流转配额已满)")
                    << "\n        结果: " << clip(tool.result, 400);
            }
        }
        if (turn.tool_block_rejected) {
            out << "\n        (第三个工具块被拒：记入状态但不执行)";
        }

        if (!turn.helper_request.empty()) {
            out << "\n[外援请求] " << clip(turn.helper_request, 200);
        }
        out << "\n[摘要] " << (turn.summary.empty() ? "(空)" : clip(turn.summary, 400));
        out << "\n[回答] " << (turn.answer.empty() ? "(空)" : clip(turn.answer, 400));
        if (!turn.helper_reply.empty()) {
            out << "\n[外援回复] " << clip(turn.helper_reply, 200);
        }

        emit(out.str());
    }

    // 硬错回调（工作线程发出，只在故障停前调用一次）
    void print_error(const AI::agent::agent_error& error) {
        std::ostringstream out;
        out << "!! 模型侧硬错（轮 " << error.round << "）: "
            << (error.code == AI::agent::agent_error_code::llm_failed ? "llm_failed" : "summary_empty")
            << " — " << error.message
            << "\n   引擎已故障停；输入 /start 可重启，/quit 退出。";
        emit(out.str());
    }

    void print_help() {
        emit("命令：\n"
             "  /help            显示本帮助\n"
             "  /status          轮次 / 记忆 / 运行状态\n"
             "  /stop            请求停止（轮次边界生效）\n"
             "  /start           重启工作线程（轮次与记忆保留）\n"
             "  /quit 或 /exit   停止并退出（等价 Ctrl+C）\n"
             "  其他任意一行     作为用户输入 submit 进队列");
    }

} // namespace

int main() {
    std::signal(SIGINT, &on_sigint);

    const std::filesystem::path exe_dir = file::get_executable_path().parent_path();

    emit("智能体陪伴 —— AI::agent 控制台接入示例");
    emit("  exe 目录: " + path_to_utf8(exe_dir));

    // ------------------------------------------------------------------
    // 1) 主 LLM：res/llm_config.json（相对当前工作目录）+ LLM_* 环境变量
    // ------------------------------------------------------------------
    const AI::llm::llm_config main_cfg = AI::llm::llm_config::load();
    const std::string config_path = AI::llm::llm_config::get_config_path();
    {
        std::ostringstream out;
        out << "  配置文件: " << config_path
            << (std::filesystem::exists(config_path) ? "（已读取）"
                                                     : "（不存在 → 只用默认值与环境变量）")
            << "\n  主 LLM : 后端=" << main_cfg.backend_type
            << "  模型=" << (main_cfg.default_model.empty() ? "<未设置>" : main_cfg.default_model)
            << "\n           base_url=" << (main_cfg.base_url.empty() ? "<默认>" : main_cfg.base_url)
            << "  api_key=" << mask_key(main_cfg.api_key)
            << "  timeout=" << main_cfg.timeout << "s";
        emit(out.str());
    }

    std::shared_ptr<AI::llm::llm_client> main_client = AI::llm::create_llm_client(main_cfg);
    if (!main_client) {
        emit("!! 主 LLM 客户端创建失败：后端 " + main_cfg.backend_type +
             " 未注册（可注册后端见 AI/client/factory.cpp）");
        return 1;
    }

    // ------------------------------------------------------------------
    // 2) 外援（可选）：LLM_HELPER_BACKEND 不设即不配外援
    // ------------------------------------------------------------------
    std::shared_ptr<AI::llm::llm_client> helper_client;
    const std::string helper_backend = env_or_empty("LLM_HELPER_BACKEND");
    if (helper_backend.empty()) {
        emit("  外援   : 未配置（未设置 LLM_HELPER_BACKEND）—— 引擎照常轮转，外援字段留空");
    } else {
        const AI::llm::llm_config helper_cfg = [&] {
            AI::llm::llm_config c = AI::llm::llm_config::load(helper_backend);
            const std::string model = env_or_empty("LLM_HELPER_MODEL");
            if (!model.empty()) c.default_model = model;
            return c;
        }();
        helper_client = AI::llm::create_llm_client(helper_cfg);
        std::ostringstream out;
        out << "  外援   : 后端=" << helper_cfg.backend_type
            << "  模型=" << (helper_cfg.default_model.empty() ? "<未设置>" : helper_cfg.default_model)
            << "  base_url=" << (helper_cfg.base_url.empty() ? "<默认>" : helper_cfg.base_url)
            << (helper_client ? "" : "  → 创建失败，本次不配外援");
        emit(out.str());
    }

    // ------------------------------------------------------------------
    // 3) 预设：<exe 目录>/config 三段文本；三文件全缺时内置兜底
    // ------------------------------------------------------------------
    AI::agent::Preset preset = AI::agent::load_preset();
    {
        std::ostringstream out;
        out << "  预设   : 目录 " << path_to_utf8(preset.source_dir);
        for (const auto& p : preset.source_paths) {
            out << "\n           " << (std::filesystem::exists(p) ? "[有] " : "[无] ")
                << path_to_utf8(p.filename());
        }
        out << (preset.used_builtin_fallback
                    ? "\n           三段文件全缺 → 使用内置兜底预设（框架照常运行）"
                    : "\n           已装载 config 预设");
        emit(out.str());
    }

    // ------------------------------------------------------------------
    // 4) 引擎配置：默认即「轮间无最小间隔、摘要重试 3 次、每流转 2 块」
    //    模型自己用 sleep 内嵌工具控速（上限 sleep_cap_ms）
    // ------------------------------------------------------------------
    AI::agent::agent_config config;
    {
        std::ostringstream out;
        out << "  引擎   : 轮间最小间隔=" << config.min_interval_ms << "ms（0 = 无间隔）"
            << "  摘要重试=" << config.summary_retry
            << "  每流转工具块=" << config.max_tool_blocks
            << "  LLM重试=" << config.llm_retry
            << "  sleep上限=" << config.sleep_cap_ms << "ms";
        emit(out.str());
    }

    // ------------------------------------------------------------------
    // 5) 构造引擎 + 回调 + 启动
    //    故意 new 且不释放：stdin 线程可能永久阻塞在 getline 上无法 join，
    //    停机前已 stop() 并等到 running()==false，进程退出时一并回收。
    // ------------------------------------------------------------------
    auto* loop = new AI::agent::agent_loop(main_client, helper_client, preset, config);
    loop->set_on_turn(&print_turn);
    loop->set_on_error(&print_error);

    emit("已启动：工作线程自行轮转，用户静默时 [输入] 为空。输入 /help 看命令，Ctrl+C 或 /quit 退出。");
    loop->start();

    // ------------------------------------------------------------------
    // 6) stdin 线程：读一行 → 命令分流 / submit
    // ------------------------------------------------------------------
    std::thread input_thread([loop] {
        std::string line;
        while (true) {
            if (!std::getline(std::cin, line)) {
                g_quit.store(true);   // EOF（重定向输入读完）→ 与 /quit 同一路径
                break;
            }
            if (g_quit.load()) break;   // 已进入停机流程：不再提交

            if (line.empty()) continue;
            if (line == "/quit" || line == "/exit") {
                emit("收到 " + line + " → 停止引擎…");
                g_quit.store(true);
                break;
            }
            if (line == "/help") { print_help(); continue; }
            if (line == "/stop") { loop->stop(); emit("已请求 stop()：轮次边界生效"); continue; }
            if (line == "/start") { loop->start(); emit("已请求 start()：轮次与记忆保留"); continue; }
            if (line == "/status") {
                emit("运行中=" + std::string(loop->running() ? "是" : "否") +
                     "  轮次=" + std::to_string(loop->round_count()) +
                     "  记忆=" + (loop->memory().empty() ? "(空)" : clip(loop->memory(), 200)));
                continue;
            }
            loop->submit(line);
            emit("已入队: " + clip(line, 120));
        }
    });

    // ------------------------------------------------------------------
    // 7) 主线程：轮询退出标志 → stop() → 等轮次边界 → 汇总
    // ------------------------------------------------------------------
    while (!g_quit.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    loop->stop();
    // stop() 只置标志：进行中的 LLM 调用按原速跑完才跨轮次边界。
    // 本地推理单轮可能跑上一两分钟，这里最多等 120 秒；到期仍未越界就如实报告后退出。
    bool crossed = false;
    for (int i = 0; i < 1200 && !crossed; ++i) {
        if (!loop->running()) {
            crossed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    {
        std::ostringstream out;
        out << "—— 停机 —— "
            << (crossed ? "工作线程已跨过轮次边界退出"
                        : "等待 120 秒仍未跨过轮次边界（本轮仍在进行），进程退出")
            << "  总轮次=" << loop->round_count();
        const std::string memory = loop->memory();
        out << "\n记忆槽: " << (memory.empty() ? "(空，尚无非空摘要)" : clip(memory, 300));
        emit(out.str());
    }

    if (input_thread.joinable()) input_thread.detach();   // 可能仍阻塞在 getline
    return 0;
}
