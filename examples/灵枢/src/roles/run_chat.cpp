/**
 * @file run_chat.cpp
 * @brief --run 交互循环实现（T8 从 role_run.cpp 抽出；T6 改为后端 v1 API 客户端）
 *
 * 抽出契约见 run_chat.h：所有 IO 与后端探活、流式传输都从 ChatIo 注入，
 * 本文件不含任何 std::cin/std::cout 的硬编码，也不含进程拉起语义。
 *
 * T6 起请求目标是灵枢后端的 POST /lingshu/v1/chat/completions（stream:true），
 * 不再直连 llama 监听端口：llama-server 进程与闸门/注册表/任务 token 全归常驻
 * 后端，本循环只作 API 客户端（所有权裁定，方案 §4）。
 *
 * 会话历史由本循环体自维护（前端内存，不进后端常驻进程，C12）：每轮成功
 * 回复后把 user/assistant 一轮追加进 history，下一轮请求全量带上；按轮数
 * 上限与估算文本长度裁剪最旧轮次。轮数上限来自 cil_max_history（默认 8），
 * 字符预算由有效上下文 token 推导（默认兜底引用模型上下文）。
 *
 * C8：读 SSE 只用 make_stream_socket_transport()，禁 http_client。
 */

#include "roles/run_chat.h"

#include <exception>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "commands/run_plan.h"
#include "commands/runtime_params.h"
#include "parser/json/json_value.h"

namespace lingshu {
namespace {

constexpr int kStreamTimeoutMs = 120000;
constexpr int kErrorHintThreshold = 3;

// 历史裁剪阈值（T10b 可配置化）：轮数上限来自 cil_max_history（默认 8）；
// 字符预算由有效上下文 token 动态推导（1.5 字节/token，UTF-8 中文保守估算），
// 由 role_run 传入；参数缺省时用内置默认 4096 自推导。
constexpr int kDefaultContextLength = kDefaultContextTokens;
constexpr int kMaxNewTokens = 1024;
constexpr int kMinNewTokens = 256;
constexpr const char* kPlaceholderModel = "ling-shu-local";

// T6：唯一出口是后端 v1 聊天端点；llama 直连端点从此不再由前端使用。
constexpr const char* kBackendChatPath = "/lingshu/v1/chat/completions";

struct ChatMessage {
    std::string role;
    std::string content;
};

using HistoryTurn = std::pair<std::string, std::string>;  // user, assistant

/// 构造 /lingshu/v1/chat/completions 请求体：模型名 + 全量 messages + 流开关 + 禁思考
std::string build_chat_body(const std::string& model,
                            const std::vector<ChatMessage>& messages,
                            int max_tokens) {
    using parser::json::json_value;
    json_value body;
    body["model"] = json_value(model);

    json_value::array_type message_array;
    message_array.reserve(messages.size());
    for (const ChatMessage& message : messages) {
        json_value item;
        item["role"] = json_value(message.role);
        item["content"] = json_value(message.content);
        message_array.push_back(std::move(item));
    }
    body["messages"] = json_value(std::move(message_array));
    body["stream"] = json_value(true);
    body["max_tokens"] = json_value(max_tokens);

    // llama.cpp 的 chat template 支持 enable_thinking=false 关闭思考；
    // /no_think 是另一个端点，这里不改用。若模板不识别该字段，思考仍可能
    // 占用生成预算，见检查点风险记录。
    json_value kwargs;
    kwargs["enable_thinking"] = json_value(false);
    body["chat_template_kwargs"] = std::move(kwargs);
    return body.serialize();
}

/// 把历史轮次与当前 user 行拼成 messages 数组（无 system 消息）
std::vector<ChatMessage> build_messages(const std::vector<HistoryTurn>& history,
                                        const std::string& current_user) {
    std::vector<ChatMessage> messages;
    messages.reserve(history.size() * 2 + 1);
    for (const HistoryTurn& turn : history) {
        messages.push_back(ChatMessage{"user", turn.first});
        messages.push_back(ChatMessage{"assistant", turn.second});
    }
    messages.push_back(ChatMessage{"user", current_user});
    return messages;
}

std::size_t history_chars(const std::vector<HistoryTurn>& history) {
    std::size_t total = 0;
    for (const HistoryTurn& turn : history) {
        total += turn.first.size() + turn.second.size();
    }
    return total;
}

/// 裁剪策略：先按轮数上限砍最旧轮，再按估算文本长度砍最旧轮，保留最近若干轮
void trim_history(std::vector<HistoryTurn>& history, std::size_t max_turns,
                  std::size_t budget_chars) {
    while (history.size() > max_turns) {
        history.erase(history.begin());
    }
    while (!history.empty() && history_chars(history) > budget_chars) {
        history.erase(history.begin());
    }
}

/// 请求体 model：优先调用方传入的模型名（--run 操作数），其次 params 的 model 键，
/// 都没有才用占位名（后端 jit 按 model 解析，占位名只在测试注入场景出现）
std::string resolve_model_name(const std::string& model_name,
                               const std::map<std::string, std::string>& params) {
    if (!model_name.empty()) {
        return model_name;
    }
    const auto it = params.find("model");
    if (it != params.end() && !it->second.empty()) {
        return it->second;
    }
    return kPlaceholderModel;
}

/// max_tokens 从 context_length 推导并留出余量，避免一次生成吃满上下文
int max_tokens_from_params(const std::map<std::string, std::string>& params) {
    int context_length = kDefaultContextLength;
    const auto it = params.find("context_length");
    if (it != params.end()) {
        try {
            const int parsed = std::stoi(it->second);
            if (parsed >= 512) {
                context_length = parsed;
            }
        } catch (...) {
            // 非法值回落默认
        }
    }
    int value = context_length / 2;
    if (value > kMaxNewTokens) value = kMaxNewTokens;
    if (value < kMinNewTokens) value = kMinNewTokens;
    return value;
}

void write_out(const ChatIo& io, const std::string& text) {
    if (io.out) {
        io.out(text);
    } else {
        std::cout << text << std::flush;
    }
}

void write_err(const ChatIo& io, const std::string& text) {
    if (io.err) {
        io.err(text);
    } else {
        std::cerr << text << std::endl;
    }
}

/// SSE data 载荷分类（T6）：正文增量 / 后端错误文本 / 可忽略载荷
enum class SsePayloadKind {
    delta,   ///< choices 增量（正常正文，走 extract_stream_delta）
    error,   ///< 后端错误文本（JSON 字符串、带 error 字段的对象或裸文本）
    ignore,  ///< [DONE] 结束标记、空载荷或无害的非正文对象
};

/// 去掉首尾 ASCII 空白（分类用，不动正文内容）
std::string trim_ascii(const std::string& text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    const auto is_space = [](char ch) {
        return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
    };
    while (begin < end && is_space(text[begin])) ++begin;
    while (end > begin && is_space(text[end - 1])) --end;
    return text.substr(begin, end - begin);
}

/**
 * 分类一个 data 事件载荷。
 *
 * 后端错误形态（v1_api.cpp）：JSON 字符串（如 "未授权"、闸门拒绝文案）、
 * 裸文本（invalid_request / method_not_allowed）、带 error 字段的对象
 * （中继失败）。正文形态：带 choices 数组的对象。[DONE] 是结束标记。
 * 解析异常一律不抛（C3：错误串走返回值）。
 */
SsePayloadKind classify_sse_payload(const std::string& raw, std::string& error_text) {
    error_text.clear();
    const std::string text = trim_ascii(raw);
    if (text.empty() || text == "[DONE]") {
        return SsePayloadKind::ignore;
    }
    try {
        const parser::json::json_value value = parser::json::json_value::parse(text);
        if (value.is_null()) {
            // json_value 对非 JSON 文本按 null 返回：按裸文本错误报出
            error_text = text;
            return SsePayloadKind::error;
        }
        if (value.is_string()) {
            error_text = value.as_string();
            return SsePayloadKind::error;
        }
        if (value.is_object()) {
            const parser::json::json_value& error = value["error"];
            if (error.is_string()) {
                error_text = error.as_string();
                return SsePayloadKind::error;
            }
            const parser::json::json_value& choices = value["choices"];
            if (choices.is_array()) {
                return SsePayloadKind::delta;
            }
            return SsePayloadKind::ignore;  // 其他对象形态（如 usage 统计）不进正文
        }
        return SsePayloadKind::ignore;  // 数字/布尔等无害载荷
    } catch (...) {
        // 非 JSON 裸文本：后端在方法/解析失败时直接回裸文本，按错误报出
        error_text = text;
        return SsePayloadKind::error;
    }
}

}  // namespace

int run_chat_loop(const std::string& model_name,
                  uint16_t api_port,
                  const std::map<std::string, std::string>& params,
                  const ChatIo& io,
                  std::size_t context_budget_chars,
                  const std::string& bearer_token) {
    std::shared_ptr<comm::llama::StreamTransport> transport = io.stream_transport;
    if (!transport) {
        transport = comm::llama::make_stream_socket_transport();
    }

    const std::string request_model = resolve_model_name(model_name, params);
    const int max_tokens = max_tokens_from_params(params);
    // T10b：轮数来自 cil_max_history；预算 0 表示外部未知 gguf，自推导兜底
    const std::size_t max_turns = max_history_turns_from_params(params);
    const std::size_t budget_chars = context_budget_chars > 0
        ? context_budget_chars
        : history_char_budget(effective_context_tokens(params, 0));
    std::vector<HistoryTurn> history;  // 前端内存滑窗，后端不保存对话历史（C12）

    int consecutive_errors = 0;
    bool quit = false;

    while (!quit) {
        if (io.interrupted != nullptr && io.interrupted->load()) {
            write_out(io, "\n[中断] 收到 Ctrl+C，正在退出会话\n");
            quit = true;
            break;
        }

        write_out(io, ">>> ");
        std::string line;
        if (!io.read_line) {
            // 未注入 read_line 视为 EOF（没有任何输入来源）
            quit = true;
            break;
        }
        if (!io.read_line(line)) {
            // 读取失败有两种来源（T8 区分开，便于用户看懂为什么退出）：
            //   a) 阻塞读被 Ctrl+C 打断 —— 生产实现的 InterruptibleLineReader 在
            //      标志置位时返回 false（role_run.cpp）；此时补一条中断提示，
            //      与循环顶部「标志已置位则不再读」那条提示文案一致。
            //   b) 真 EOF（stdin 关闭）—— 静默按用户退出处理，行为与 T7 一致。
            if (io.interrupted != nullptr && io.interrupted->load()) {
                write_out(io, "\n[中断] 收到 Ctrl+C，正在退出会话\n");
            }
            quit = true;
            break;
        }

        const UserLineKind kind = classify_user_line(line);
        if (kind == UserLineKind::ignore) {
            continue;
        }
        if (kind == UserLineKind::quit) {
            quit = true;
            break;
        }

        const std::vector<ChatMessage> messages = build_messages(history, line);
        comm::llama::HttpRequest request;
        request.host = "127.0.0.1";
        request.port = api_port;
        request.method = "POST";
        request.path = kBackendChatPath;
        request.body = build_chat_body(request_model, messages, max_tokens);
        request.content_type = "application/json";
        request.timeout_ms = kStreamTimeoutMs;
        if (!bearer_token.empty()) {
            // C11：附的是 ctl 会话令牌（lingshu.ctl），与任务 token 严格分离
            request.headers.emplace_back("Authorization", "Bearer " + bearer_token);
        }

        bool stream_error = false;
        std::string stream_error_text;
        bool saw_done = false;
        std::string assistant_reply;
        std::string turn_reasoning;  // 思考文字只在内存留存，默认折叠不写 stdout

        const auto sent = transport->send_stream(
            request, [&](const comm::llama::StreamEvent& event) {
                switch (event.type) {
                    case comm::llama::StreamEvent::Type::data: {
                        std::string payload_error;
                        const SsePayloadKind kind =
                            classify_sse_payload(event.data, payload_error);
                        if (kind == SsePayloadKind::error) {
                            // 后端错误载荷（闸门拒绝 / 未加载 / 鉴权失败 / 中继失败）
                            stream_error = true;
                            stream_error_text = payload_error;
                            break;
                        }
                        if (kind == SsePayloadKind::ignore) {
                            break;
                        }
                        const StreamDelta delta = extract_stream_delta(event.data);
                        if (!delta.content.empty()) {
                            write_out(io, delta.content);
                            assistant_reply += delta.content;
                        }
                        if (!delta.reasoning_content.empty()) {
                            turn_reasoning += delta.reasoning_content;
                        }
                        // finish_reason 只记录：结束由 done 事件统一收口
                        (void)delta.stop;
                        break;
                    }
                    case comm::llama::StreamEvent::Type::done:
                        saw_done = true;
                        break;
                    case comm::llama::StreamEvent::Type::error:
                        stream_error = true;
                        stream_error_text = event.data;
                        break;
                    default:
                        break;
                }
            });

        if (!sent.ok() && !stream_error) {
            stream_error = true;
            stream_error_text = sent.error_string();
        }
        // 事件边界收口：不管 done 是否到达，本轮到此结束（绝不依赖 EOF）
        write_out(io, "\n");

        if (stream_error) {
            ++consecutive_errors;
            write_err(io, "[本轮失败] "
                              + (stream_error_text.empty() ? std::string("流式请求失败")
                                                           : stream_error_text));
            const bool alive = io.process_alive ? io.process_alive() : true;
            if (!alive) {
                // 后端已死（例如被 /stop 或外部 /api/resource/unload 终止）：退出循环
                const unsigned long exit_code =
                    io.process_exit_code ? io.process_exit_code() : 0UL;
                write_err(io, "[会话] 灵枢后端进程已退出（exit_code="
                                  + std::to_string(exit_code) + "），结束会话");
                quit = true;
                break;
            }
            if (consecutive_errors >= kErrorHintThreshold) {
                write_err(io, "[提示] 已连续 " + std::to_string(consecutive_errors) +
                                  " 轮失败；可继续输入重试，或 exit 退出后检查灵枢后端");
            }
            continue;
        }
        (void)saw_done;  // done 只用于表达事件边界；成功与否由 sent/stream_error 判定
        (void)turn_reasoning;  // 折叠：不显示、不进历史消息
        consecutive_errors = 0;

        // 只在成功轮把完整 assistant 回复追加入历史；失败轮不污染上下文
        if (!assistant_reply.empty()) {
            history.push_back(HistoryTurn{line, assistant_reply});
            trim_history(history, max_turns, budget_chars);
        }
    }

    return 0;
}

}  // namespace lingshu
