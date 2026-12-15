/**
 * @file run_chat.h
 * @brief --run 交互循环的可注入实现（T8 从 role_run.cpp 抽出；T6 改为 v1 API 客户端）
 *
 * 为什么要抽出来：
 *   - T7 的循环体直接读 std::cin / 写 std::cout，且依赖真实的 llama-server 子进程，
 *     导致「流式逐 token、多轮对话、事件边界结束、退出指令不再发请求、流错误后继续」
 *     这些最关键的语义无法进自动化测试（本机 llama-server 因缺 DLL 无法运行）；
 *   - 抽出后，生产路径仍由 role_run.cpp 传入真实 stdin/stdout 与真实 transport，
 *     行为与 T7 逐字节一致；测试则注入内存 IO 与一个进程内假 SSE 服务器。
 *
 * T6 口径（所有权裁定，方案 §4 关键决策「所有权」）：
 *   - 本循环只作为灵枢后端的 v1 API 客户端：请求发往 127.0.0.1:api_port 的
 *     POST /lingshu/v1/chat/completions（stream:true），不再直连 llama 监听端口；
 *   - llama-server 进程、RunRegistry、闸门 acquire/release、任务 token 全归常驻
 *     后端持有，--run 与外部 /v1/* 都只是 API 客户端；
 *   - 对话历史仍在本循环体内维护（前端内存滑窗，C12），后端不常驻对话历史，
 *     每轮请求全量带上 history；
 *   - v1_auth=true 时经 bearer_token 附 Bearer ctl 会话令牌（C11：与任务 token
 *     严格分离），令牌由 role_run 从 lingshu.ctl 取得。
 *
 * 硬约束（不可放宽）：
 *   - C8：读 SSE 只用 comm::llama::make_stream_socket_transport()，禁 http_client
 *     （chunked 4096 静默截断缺陷）；
 *   - 结束判定只依据 SSE 事件边界（done 事件 / 传输层返回），绝不依赖 EOF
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
 * process_alive/process_exit_code = 灵枢后端的 /health 探活（后端已退出判定），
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
    /// 灵枢后端是否仍存活（T6：生产实现为 GET /health 探活）；留空 = 视为始终存活
    std::function<bool()> process_alive;
    /// 后端退出码（仅供错误分支打印，探活口径下取不到时为 0）；留空 = 0
    std::function<unsigned long()> process_exit_code;
    /// 流式传输实现；留空 = make_stream_socket_transport()（生产默认）
    std::shared_ptr<comm::llama::StreamTransport> stream_transport;
};

/**
 * @brief 跑完一轮完整交互循环（直到用户 exit/quit/EOF/Ctrl+C 或后端已死）
 *
 * 与 T7 的 role_run.cpp 循环体逐字节等价，仅目标端点从 llama 直连改为后端 v1：
 *   - 每轮先打印提示符（大于号三连加空格）并 flush，再 read_line；
 *   - read_line 返回 false 时：若 interrupted 已置位则补一条「[中断] 收到 Ctrl+C，
 *     正在退出会话」提示（阻塞读被 Ctrl+C 打断的路径），否则按 EOF 静默退出；
 *   - 空行（trim 后为空）不触发请求，直接回到提示符；
 *   - exit / quit / /bye（大小写不敏感）退出，不再发出任何请求；
 *   - 请求体 {"model":...,"messages":[{"role":"user"/"assistant",...}],
 *     "stream":true,"chat_template_kwargs":{"enable_thinking":false}}，
 *     POST /lingshu/v1/chat/completions（后端端口 api_port），读 SSE；
 *     bearer_token 非空时附 Authorization: Bearer <ctl 令牌>；
 *   - 会话历史在本循环体内自维护（前端内存，不进后端常驻进程，C12）：每轮成功
 *     回复后追加 user/assistant 一轮，按轮数与文本长度裁剪最旧轮次；
 *   - 每个 data 事件的 content 立即 out()（逐 token），reasoning_content 折叠不显示，
 *     done 只记录不打印；
 *   - 后端错误载荷（JSON 字符串 / 带 error 字段的对象 / 裸文本）按本轮失败报出，
 *     与流传输错误同一条 err 通道；
 *   - 每轮结束无条件输出一个换行（事件边界收口，不等 EOF）；
 *   - 流错误：err()「[本轮失败] …」，若后端已死则 err()「[会话] …」并结束，
 *     否则可继续下一轮；累计 ≥3 轮在错误后多打一条「[提示] …」。
 *
 * @param model_name 请求体 model 字段（--run 的模型名操作数；空串时回退 params
 *        的 model 键，再回退占位名）
 * @param api_port 灵枢后端监听端口（127.0.0.1）
 * @param params 运行时参数：context_length 推导 max_tokens（留余量），
 *               cil_max_history 决定历史轮数上限（缺省 8）
 * @param io 依赖注入
 * @param context_budget_chars history 字符（UTF-8 字节）预算；0 = 未提供 gguf
 *        上限，由有效上下文 token 自推导。正常由 role_run 传入
 * @param bearer_token v1_auth=true 时的 ctl 会话令牌；空串不附鉴权头
 * @return 0 = 用户正常退出（含 EOF / Ctrl+C / 后端已死）；
 *         与 T7 一致，循环结束本身不产生新的退出码，统一收尾由调用方负责。
 */
int run_chat_loop(const std::string& model_name,
                  uint16_t api_port,
                  const std::map<std::string, std::string>& params,
                  const ChatIo& io,
                  std::size_t context_budget_chars = 0,
                  const std::string& bearer_token = "");

}  // namespace lingshu
