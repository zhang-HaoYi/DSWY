/**
 * @file run_chat.h
 * @brief --run 交互循环的可注入实现（T8：把 T7 的循环体从 role_run.cpp 抽出）
 *
 * 为什么要抽出来：
 *   - T7 的循环体直接读 std::cin / 写 std::cout，且依赖真实的 llama-server 子进程，
 *     导致「流式逐 token、多轮对话、事件边界结束、退出指令不再发请求、流错误后继续」
 *     这些最关键的语义**无法进自动化测试**（本机 llama-server 因缺 DLL 无法运行）；
 *   - 抽出后，生产路径仍由 role_run.cpp 传入真实 stdin/stdout 与真实 transport，
 *     行为与 T7 逐字节一致；测试则注入内存 IO 与一个进程内假 SSE 服务器。
 *
 * 硬约束（不可放宽）：
 *   - C1：本循环仍**只**直连 llama 监听端口读 SSE，不经后端 /api/command 或
 *     /api/resource/* 中转；
 *   - 结束判定**只依据 SSE 事件边界**（done 事件 / 传输层返回），绝不依赖 EOF
 *     （ProcessPipe::detach 的 stdout 无 EOF 是已知坑）；
 *   - 输出仍只走 std::cout/std::cerr（生产实现在 role_run.cpp 里注入）；
 *   - 不引入任何「用环境变量替换可执行文件路径」之类的生产测试钩子：本头只做
 *     依赖注入，production 默认值（真实 transport、真实进程探活）完全不变。
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "communication/llama/llama_stream_transport.hpp"

namespace lingshu {

/**
 * @brief 交互循环的外部依赖（测试注入点）
 *
 * 生产实现见 role_run.cpp：read_line = std::getline(std::cin, ...)，
 * out/err = std::cout/std::cerr + flush，interrupted = &g_run_interrupted，
 * process_alive/process_exit_code = comm::llama::LlamaServer 的同名方法，
 * stream_transport = make_stream_socket_transport()。
 *
 * 每个成员都可留空（表示为「无此依赖」），留空时的语义见 run_chat_loop 注释。
 */
struct ChatIo {
    /// 读一行；返回 false 表示 EOF（或读取被中断），循环按「用户退出」处理。
    /// 生产实现是可中断读（role_run.cpp 的 InterruptibleLineReader）：Ctrl+C 置位
    /// interrupted 后它会在 ~50ms 内返回 false，循环随即打印中断提示并退出。
    std::function<bool(std::string& line)> read_line;
    /// 正常输出：写入后应立刻 flush（逐 token 的实时性依赖它）
    std::function<void(const std::string& text)> out;
    /// 错误输出：同样应立刻 flush（诊断信息先于后续输出到达）
    std::function<void(const std::string& text)> err;
    /// Ctrl+C 中断标志；nullptr = 不支持中断（测试默认）
    std::atomic<bool>* interrupted = nullptr;
    /// llama-server 是否仍存活；留空 = 视为始终存活（测试默认）
    std::function<bool()> process_alive;
    /// llama-server 退出码（仅供错误分支打印）；留空 = 0
    std::function<unsigned long()> process_exit_code;
    /// 流式传输实现；留空 = make_stream_socket_transport()（生产默认）
    std::shared_ptr<comm::llama::StreamTransport> stream_transport;
};

/**
 * @brief 跑完一轮完整交互循环（直到用户 exit/quit/EOF/Ctrl+C 或进程已死）
 *
 * 与 T7 的 role_run.cpp 循环体逐字节等价：
 *   - 每轮先打印 `>>> ` 并 flush，再 read_line；
 *   - read_line 返回 false 时：若 interrupted 已置位则补一条「[中断] 收到 Ctrl+C，
 *     正在退出会话」提示（阻塞读被 Ctrl+C 打断的路径），否则按 EOF 静默退出；
 *   - 空行（trim 后为空）不触发请求，直接回到提示符；
 *   - exit / quit / /bye（大小写不敏感）退出，不再发出 /v1/chat/completions 请求；
 *   - 请求体 {"model":...,"messages":[{"role":"user"/"assistant",...}],
 *     "stream":true,"chat_template_kwargs":{"enable_thinking":false}}，
 *     POST /v1/chat/completions，读 SSE；
 *   - 会话历史在本循环体内自维护（前端内存，不进后端常驻进程）：每轮成功回复
 *     后追加 user/assistant 一轮，按轮数与文本长度裁剪最旧轮次；
 *   - 每个 data 事件的 content 立即 out()（逐 token），reasoning_content 折叠不显示，
 *     done 只记录不打印；
 *   - 每轮结束无条件输出一个换行（事件边界收口，不等 EOF）；
 *   - 流错误：err()「[本轮失败] …」，若进程已死则 err()「[会话] …」并结束，
 *     否则可继续下一轮；累计 ≥3 轮在错误后多打一条「[提示] …」。
 *
 * @param llama_port 已拉起的 llama-server 监听端口（127.0.0.1）
 * @param params 运行时参数：model 用作请求体 model（缺省用占位名），
 *               context_length 推导 max_tokens（留余量），
 *               cil_max_history 决定历史轮数上限（缺省 8）
 * @param io 依赖注入
 * @param context_budget_chars history 字符（UTF-8 字节）预算；0 = 未提供 gguf
 *        上限，由有效上下文 token 自推导。正常由 role_run 传入
 * @return 0 = 用户正常退出（含 EOF / Ctrl+C / 进程已死）；
 *         与 T7 一致，循环结束本身不产生新的退出码，统一收尾由调用方负责。
 */
int run_chat_loop(uint16_t llama_port,
                  const std::map<std::string, std::string>& params,
                  const ChatIo& io,
                  std::size_t context_budget_chars = 0);

}  // namespace lingshu
