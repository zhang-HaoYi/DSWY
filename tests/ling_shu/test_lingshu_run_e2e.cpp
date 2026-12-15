/**
 * @file test_lingshu_run_e2e.cpp
 * @brief --run 交互循环的端到端自动化测试（T8 建立；T6 改为后端 v1 客户端口径）
 *
 * 被测对象是生产代码本身：lingshu::run_chat_loop（role_run.cpp 在真实运行时
 * 调用的同一个函数）+ T1 交付的真实 comm::llama::make_stream_socket_transport()。
 * 只把「输入来源 / 输出去向 / 后端探活」换成内存实现（ChatIo 依赖注入），
 * SSE 对端换成 tests/ling_shu/fake_llama_server.h 的进程内假服务端。
 *
 * T6 口径：请求路径为后端端点 POST /lingshu/v1/chat/completions（不再直连
 * llama 的 /v1/chat/completions），请求体带调用方传入的 model 名，可附
 * Bearer ctl 令牌；假服务端据此计数与留存请求头。
 *
 * 覆盖 T7 质量轮无法真机验证的部分（本机 llama-server 缺 ggml/llama/mtmd DLL，
 * 一启动即 0xC0000135）：
 *   1. 多轮对话：两轮不同 SSE 内容、顺序正确、第二轮发生在 >>> 提示之后；
 *   2. 逐 token：按事件顺序拼接 == 预期全文，收到 stop:true 即结束本轮；
 *   3. 退出指令：exit 后循环返回，且不再发出任何 v1 请求（服务器计数为 0）；
 *   4. 空行：不触发请求、循环继续；
 *   5. 流错误：非 2xx → err 通道有内容、不崩、下一轮仍能正常；
 *   6. 后端已死：err 报「进程已退出」并结束循环，不再发后续请求；
 *   7. 事件边界结束、不依赖 EOF：服务器发完 stop:true 但保持连接不关，
 *      客户端仍须在毫秒级返回（对照：单轮超时是 120000ms）。
 *      两种定界形态（chunked 终止块 / Content-Length 定长）各验一遍。
 *
 * 端口纪律（C6）：假服务端 bind 127.0.0.1:0 由系统分配端口，绝不触碰 8765。
 */

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <debug/test.hpp>

#include "commands/run_plan.h"   // extract_stream_delta / StreamDelta
#include "fake_llama_server.h"
#include "roles/interruptible_line_reader.h"
#include "roles/run_chat.h"

namespace {

/// 假 stdin：可被测试推进的**阻塞**行源（模拟「用户还没敲回车」的悬挂状态）。
/// InterruptibleLineReader 的后台线程会阻塞在 Read 上，直到测试 Push 一行或 Close。
/// 用 shared_ptr 持有：后台线程的 lambda 里保存一份强引用，因此即使测试函数已返回、
/// 栈上的句柄已析构，阻塞中的线程也不会踩到野对象（这是副本挂在 detach 线程上的
/// 本质代价，必须由测试侧自己兜住）。
class BlockingFakeStdin {
public:
    void Push(std::string line) {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            lines_.push_back(std::move(line));
        }
        cv_.notify_all();
    }

    void Close() {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            closed_ = true;
        }
        cv_.notify_all();
    }

    bool Read(std::string& line) {
        std::unique_lock<std::mutex> lock(mtx_);
        cv_.wait(lock, [this]() { return !lines_.empty() || closed_; });
        if (!lines_.empty()) {
            line = std::move(lines_.front());
            lines_.pop_front();
            return true;
        }
        return false;  // EOF
    }

private:
    std::mutex mtx_;
    std::condition_variable cv_;
    std::deque<std::string> lines_;
    bool closed_ = false;
};

/// 收集式 ChatIo：把 out/err 累积到字符串，read_line 从脚本队列取行
struct ScriptedChat {
    std::vector<std::string> lines;
    std::size_t next_line = 0;
    std::string out;
    std::string err;
    bool process_alive_value = true;
    unsigned long process_exit_code_value = 0;
    lingshu::ChatIo io;

    void arm() {
        io.read_line = [this](std::string& line) {
            if (next_line >= lines.size()) return false;  // EOF
            line = lines[next_line++];
            return true;
        };
        io.out = [this](const std::string& text) { out += text; };
        io.err = [this](const std::string& text) { err += text + "\n"; };
        io.interrupted = nullptr;
        io.process_alive = [this]() { return process_alive_value; };
        io.process_exit_code = [this]() { return process_exit_code_value; };
    }
};

std::map<std::string, std::string> empty_params() { return {}; }

lingshu::test::FakeReply MakeReply(std::vector<std::string> contents,
                                  lingshu::test::FakeReply::Mode mode =
                                      lingshu::test::FakeReply::Mode::chunked) {
    lingshu::test::FakeReply reply;
    reply.contents = std::move(contents);
    reply.mode = mode;
    return reply;
}

}  // namespace

// ── 1) 多轮对话：两轮分别返回不同 SSE，顺序与提示符位置都要对 ──
DEBUG_TEST(lingshu_run_e2e, multi_turn_streaming) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"你", "好"}), MakeReply({"第", "二轮"})});

    ScriptedChat chat;
    chat.lines = {"第一轮", "第二轮", "exit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);

    DEBUG_EXPECT_EQ(rc, 0);
    // 逐字节断言：提示符 → 逐 token → 本轮换行 → 下一轮提示符 → … → exit 后收尾提示符
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> 你好\n>>> 第二轮\n>>> ");
    DEBUG_EXPECT_EQ(server.chat_requests(), 2);
    DEBUG_EXPECT_TRUE(chat.err.empty());

    // 请求体必须是 chat/completions 形态：model + messages + stream + no-think
    const std::vector<std::string> bodies = server.request_bodies();
    DEBUG_EXPECT_EQ(bodies.size(), static_cast<std::size_t>(2));
    if (bodies.size() == 2) {
        DEBUG_EXPECT_TRUE(bodies[0].find("\"model\"") != std::string::npos);
        // T6：model 来自调用方传入的模型名（--run 操作数），不再用占位名
        DEBUG_EXPECT_TRUE(bodies[0].find("\"model\":\"e2e-model\"") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[0].find("\"messages\"") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[0].find("\"role\":\"user\"") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[0].find("\"stream\":true") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[0].find("\"enable_thinking\":false") != std::string::npos);
        // 第一轮请求体只含第一轮内容
        DEBUG_EXPECT_TRUE(bodies[0].find("第一轮") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[0].find("第二轮") == std::string::npos);
        // 第二轮请求体必须同时含第一轮与第二轮内容（指代有上下文）
        DEBUG_EXPECT_TRUE(bodies[1].find("第二轮") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[1].find("第一轮") != std::string::npos);
        // 第一轮成功回复 "你好" 必须以 assistant 消息进入第二轮 history
        DEBUG_EXPECT_TRUE(bodies[1].find("\"role\":\"assistant\"") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[1].find("你好") != std::string::npos);
    }
    // T6：请求打的是后端 v1 端点，而不是 llama 直连端点
    const std::vector<std::string> paths = server.chat_paths();
    DEBUG_EXPECT_EQ(paths.size(), static_cast<std::size_t>(2));
    if (paths.size() == 2) {
        DEBUG_EXPECT_STREQ(paths[0].c_str(), "/lingshu/v1/chat/completions");
    }
    server.Stop();
}

// ── 1b) reasoning_content 折叠：不污染 stdout，但结构里可取到供断言 ──
DEBUG_TEST(lingshu_run_e2e, reasoning_content_folded_but_accessible) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    lingshu::test::FakeReply first = MakeReply({"答案"});
    first.reasoning_contents = {"思考过程"};
    // 第一轮供 run_chat_loop 验证折叠；第二轮供 probe 直连验证结构可取到。
    // 假服务器按 FIFO 消费 replies，故预备两份。
    server.SetReplies({first, first});

    ScriptedChat chat;
    chat.lines = {"问题", "exit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    // 思考文字默认折叠：stdout 只有正文，不含 reasoning_content
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> 答案\n>>> ");
    DEBUG_EXPECT_TRUE(chat.out.find("思考过程") == std::string::npos);

    // 结构里可取到 reasoning_content：用同一假服务器直发一次 probe（消费第二份回复）
    auto transport = comm::llama::make_stream_socket_transport();
    comm::llama::HttpRequest request;
    request.host = "127.0.0.1";
    request.port = server.port();
    request.method = "POST";
    request.path = "/v1/chat/completions";
    request.body = "{\"model\":\"probe\",\"messages\":[{\"role\":\"user\","
                   "\"content\":\"probe\"}],\"stream\":true}";
    request.content_type = "application/json";
    request.timeout_ms = 1500;
    std::string seen_reasoning;
    std::string seen_content;
    bool saw_finish = false;
    transport->send_stream(request, [&](const comm::llama::StreamEvent& event) {
        if (event.type == comm::llama::StreamEvent::Type::data) {
            const lingshu::StreamDelta delta = lingshu::extract_stream_delta(event.data);
            seen_content += delta.content;
            seen_reasoning += delta.reasoning_content;
            if (delta.stop) saw_finish = true;
        }
    });
    DEBUG_EXPECT_STREQ(seen_content.c_str(), "答案");
    DEBUG_EXPECT_STREQ(seen_reasoning.c_str(), "思考过程");
    DEBUG_EXPECT_TRUE(saw_finish);
    server.Stop();
}

// ── 2) 逐 token + 事件边界：chunked 终止块后立即返回，对端连接一直不关 ──
//
// 这一条直接对应方案 §5 的风险：「不得依赖 EOF」。假服务器发完 `0\r\n\r\n` 与
// `stop:true` 之后**保持连接不关**，若循环或传输层靠 EOF 判结束，就会等满
// kStreamTimeoutMs=120000；这里断言毫秒级返回。
// 逐字节断言同时钉住循环的三处可见行为：提示符 → 逐 token 拼接 → 本轮换行。
DEBUG_TEST(lingshu_run_e2e, token_order_and_event_boundary_without_eof) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    lingshu::test::FakeReply reply = MakeReply({"灵", "枢", "可", "用"});
    reply.keep_connection_open = true;  // 发完 stop:true 但不断开连接
    server.SetReplies({reply});

    ScriptedChat chat;
    chat.lines = {"打个招呼", "exit"};
    chat.arm();

    const auto started = std::chrono::steady_clock::now();
    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    const long long elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - started)
                                     .count();

    DEBUG_EXPECT_EQ(rc, 0);
    // 逐 token 拼接结果必须严格等于预期全文，且本轮在事件边界处收口
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> 灵枢可用\n>>> ");
    // 关键正面证据：单轮流超时是 120000ms，这里必须毫秒级返回。
    // 必须用数值比较：DEBUG_EXPECT_LT 走的是字符串比较（"120029" < "5000" 为真），
    // 用它会把「等满超时」误判成通过——T8 实现轮踩过这个坑。
    DEBUG_EXPECT_TRUE(elapsed_ms < 5000);
    server.Stop();
}

// ── 2b) 正面证据：**事件边界结束、不依赖 EOF**（两种定界形态都要成立）──
//
// 方案 §5 的风险条目：ProcessPipe::detach 会让 stdout 没有 EOF，所以 --run 读流
// 绝不能把「对端关连接」当结束条件。本用例让假服务器发完终止边界后**保持连接
// 不关**，验证传输层能凭事件边界收手：
//   - chunked 形态：终止块 `0\r\n\r\n` → ChunkedDecoder.finished
//   - Content-Length 形态：body_bytes >= content_length
// 两种都必须毫秒级返回（对照：timeout_ms 压到 1500，若靠超时就会 ≥1200ms）。
//
// 历史：T8 实现轮首次实测时这里**失败**（等满 120000ms），根因是
// stream_socket_transport.cpp 的 read_chunks 丢弃了 on_bytes 的返回值、
// 每轮都用完整 timeout 重新 select。该库件随后被并行修复为「回调返回 false
// 即收手」，本用例转为正面的回归护栏：一旦回归，elapsed 会立刻涨回超时量级。
DEBUG_TEST(lingshu_run_e2e, event_boundary_ends_without_peer_close) {
    for (const auto mode : {lingshu::test::FakeReply::Mode::chunked,
                            lingshu::test::FakeReply::Mode::content_length}) {
        lingshu::test::FakeLlamaServer server;
        DEBUG_EXPECT_TRUE(server.Start());
        lingshu::test::FakeReply reply = MakeReply({"甲", "乙", "丙"}, mode);
        reply.keep_connection_open = true;  // 发完终止边界但**不**关闭连接
        server.SetReplies({reply});

        auto transport = comm::llama::make_stream_socket_transport();
        comm::llama::HttpRequest request;
        request.host = "127.0.0.1";
        request.port = server.port();
        request.method = "POST";
        request.path = "/v1/chat/completions";
        request.body = "{\"model\":\"probe\",\"messages\":[{\"role\":\"user\","
                       "\"content\":\"probe\"}],\"stream\":true}";
        request.content_type = "application/json";
        request.timeout_ms = 1500;

        std::string tokens;
        bool saw_done = false;
        const auto started = std::chrono::steady_clock::now();
        const auto sent =
            transport->send_stream(request, [&](const comm::llama::StreamEvent& event) {
                if (event.type == comm::llama::StreamEvent::Type::data) {
                    const lingshu::StreamDelta delta =
                        lingshu::extract_stream_delta(event.data);
                    tokens += delta.content;
                } else if (event.type == comm::llama::StreamEvent::Type::done) {
                    saw_done = true;
                }
            });
        const long long elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now() - started)
                                         .count();

        // ① 逐 token 内容与顺序
        DEBUG_EXPECT_STREQ(tokens.c_str(), "甲乙丙");
        // ② 正常结束，没有把事件边界误报成失败
        DEBUG_EXPECT_TRUE(sent.ok());
        DEBUG_EXPECT_TRUE(saw_done);
        // ③ 关键正面证据：不等 timeout、不等 EOF，毫秒级返回
        DEBUG_EXPECT_TRUE(elapsed_ms < 1200);
        server.Stop();
    }
}

// ── 3) Content-Length 定长形态 + 对端关闭 ──
DEBUG_TEST(lingshu_run_e2e, content_length_framing_after_peer_close) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"甲", "乙"}, lingshu::test::FakeReply::Mode::content_length)});

    ScriptedChat chat;
    chat.lines = {"你好", "quit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> 甲乙\n>>> ");
    server.Stop();
}

// ── 4) 退出指令：不再发出 /v1/chat/completions ──
DEBUG_TEST(lingshu_run_e2e, quit_command_sends_no_request) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"不该出现"})});

    ScriptedChat chat;
    chat.lines = {"exit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 0);
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> ");
    server.Stop();
}

// ── 5) /bye 与大小写不敏感的退出别名 ──
DEBUG_TEST(lingshu_run_e2e, quit_aliases_case_insensitive) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"x"})});

    ScriptedChat chat;
    chat.lines = {"  /bye  "};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 0);
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> ");
    server.Stop();
}

// ── 6) 空行：不触发请求、循环继续 ──
DEBUG_TEST(lingshu_run_e2e, blank_lines_do_not_request) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"OK"})});

    ScriptedChat chat;
    chat.lines = {"", "   ", "\t", "你好", "exit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 1);
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> >>> >>> >>> OK\n>>> ");
    server.Stop();
}

// ── 7) 流错误：err 有内容、不崩、下一轮仍能正常 ──
DEBUG_TEST(lingshu_run_e2e, stream_error_recovers_next_turn) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    lingshu::test::FakeReply bad = MakeReply({});
    bad.error_status = 500;
    server.SetReplies({bad, MakeReply({"恢", "复"})});

    ScriptedChat chat;
    chat.lines = {"第一轮", "第二轮", "exit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 2);
    DEBUG_EXPECT_TRUE(chat.err.find("[本轮失败]") != std::string::npos);
    DEBUG_EXPECT_TRUE(chat.err.find("500") != std::string::npos);
    // 失败轮也补上了事件边界换行，然后继续下一轮并成功
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> \n>>> 恢复\n>>> ");
    server.Stop();
}

// ── 8) 连续 3 轮失败后给出提示但仍允许继续 ──
DEBUG_TEST(lingshu_run_e2e, error_hint_after_threshold) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    lingshu::test::FakeReply bad = MakeReply({});
    bad.error_status = 503;
    server.SetReplies({bad, bad, bad, MakeReply({"好"})});

    ScriptedChat chat;
    chat.lines = {"一", "二", "三", "四", "exit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 4);
    DEBUG_EXPECT_TRUE(chat.err.find("[提示] 已连续 3 轮失败") != std::string::npos);
    DEBUG_EXPECT_TRUE(chat.out.find("好") != std::string::npos);
    server.Stop();
}

// ── 9) 后端已死：报错并结束循环，不再发后续请求 ──
DEBUG_TEST(lingshu_run_e2e, dead_process_ends_session) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    lingshu::test::FakeReply bad = MakeReply({});
    bad.error_status = 500;
    server.SetReplies({bad, MakeReply({"不该出现"})});

    ScriptedChat chat;
    chat.process_alive_value = false;
    chat.process_exit_code_value = 3221225781UL;  // 由注入的退出码通道给出（探活口径下为 0）
    chat.lines = {"第一轮", "第二轮", "exit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 1);  // 死在第一轮，第二轮没发
    DEBUG_EXPECT_TRUE(chat.err.find("[会话] 灵枢后端进程已退出") != std::string::npos);
    DEBUG_EXPECT_TRUE(chat.err.find("3221225781") != std::string::npos);
    DEBUG_EXPECT_EQ(chat.out, std::string(">>> \n"));
    server.Stop();
}

// ── 10) Ctrl+C 中断标志：立即退出、不发请求 ──
DEBUG_TEST(lingshu_run_e2e, interrupt_flag_exits_immediately) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"不该出现"})});

    std::atomic<bool> interrupted{true};
    ScriptedChat chat;
    chat.lines = {"你好", "exit"};
    chat.arm();
    chat.io.interrupted = &interrupted;

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 0);
    DEBUG_EXPECT_TRUE(chat.out.find("[中断] 收到 Ctrl+C") != std::string::npos);
    server.Stop();
}

// ── 11) EOF（stdin 关闭）按退出处理 ──
DEBUG_TEST(lingshu_run_e2e, eof_ends_session) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"OK"})});

    ScriptedChat chat;
    chat.lines = {"你好"};  // 只有一行，读完即 EOF
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 1);
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> OK\n>>> ");
    server.Stop();
}

// ── 12) 可中断读（T8 修 T7 遗留④）：阻塞读期间置位 → 50–100ms 级返回 false ──
//
// 这一条是**无终端环境**下证明「Ctrl+C 不再需要补敲回车」的核心取证：
// 假 stdin 的 Read 永久阻塞（等价于主线程挂在 std::getline(std::cin) 上等用户
// 输入），另一个线程在 150ms 后把 interrupted 置位；若实现仍是「阻塞读不可打断」，
// read_line 会永远不返回（本用例会挂住，被外层 120s 超时抓出来）。
// 断言数值来自 kPollIntervalMs=50 的轮询粒度：置位后应在 ~50–100ms 内返回，
// 这里给 1000ms 的宽松上界，既能证明「不再等回车」，也不会在慢机上误报。
DEBUG_TEST(lingshu_run_e2e, interruptible_reader_aborts_blocked_read) {
    auto stdin_stub = std::make_shared<BlockingFakeStdin>();
    std::atomic<bool> interrupted{false};
    lingshu::InterruptibleLineReader reader(
        [stdin_stub](std::string& line) { return stdin_stub->Read(line); }, &interrupted);

    std::thread flipper([&interrupted]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        interrupted.store(true);
    });

    std::string line;
    const auto started = std::chrono::steady_clock::now();
    const bool got_line = reader.read_line(line);
    const long long elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started)
            .count();
    flipper.join();

    DEBUG_EXPECT_TRUE(!got_line);                    // 返回 false = 本次读被中断终止
    DEBUG_EXPECT_TRUE(line.empty());                 // 没有伪造出一行
    DEBUG_EXPECT_TRUE(elapsed_ms >= 100);            // 置位发生在 150ms 后
    DEBUG_EXPECT_TRUE(elapsed_ms < 1000);            // 关键：毫秒级收手，不等回车
    stdin_stub->Close();                             // 让残留的 detach 线程能退出
}

// ── 13) 可中断读的其余语义：正常取行 / 取完队列后 EOF ──
DEBUG_TEST(lingshu_run_e2e, interruptible_reader_lines_then_eof) {
    auto stdin_stub = std::make_shared<BlockingFakeStdin>();
    std::atomic<bool> interrupted{false};
    lingshu::InterruptibleLineReader reader(
        [stdin_stub](std::string& line) { return stdin_stub->Read(line); }, &interrupted);

    stdin_stub->Push("第一行");
    stdin_stub->Push("第二行");
    stdin_stub->Close();

    std::string line;
    DEBUG_EXPECT_TRUE(reader.read_line(line));
    DEBUG_EXPECT_STREQ(line.c_str(), "第一行");
    DEBUG_EXPECT_TRUE(reader.read_line(line));
    DEBUG_EXPECT_STREQ(line.c_str(), "第二行");
    DEBUG_EXPECT_TRUE(!reader.read_line(line));  // EOF：不是中断，也返回 false
}

// ── 14) 端到端：阻塞读期间 Ctrl+C → 打中断提示并以 0 退出（不再需要回车）──
//
// 覆盖 run_chat.cpp 新增分支：read_line 返回 false **且** interrupted 已置位时，
// 补一条「[中断] 收到 Ctrl+C，正在退出会话」而不是静默按 EOF 退出。
// 顶部那条路径（标志已置位时不读）由 interrupt_flag_exits_immediately 覆盖，
// 两条文案相同但触发点不同，互不重复。
DEBUG_TEST(lingshu_run_e2e, interrupt_during_read_line_notifies_and_exits) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"不该出现"})});

    // 阻塞读 + 150ms 后置位：等价于「会话停在 >>> 提示符等输入时用户按 Ctrl+C」
    auto stdin_stub = std::make_shared<BlockingFakeStdin>();
    std::atomic<bool> interrupted{false};
    lingshu::InterruptibleLineReader reader(
        [stdin_stub](std::string& line) { return stdin_stub->Read(line); }, &interrupted);

    std::string out;
    std::string err;
    lingshu::ChatIo io;
    io.read_line = [&reader](std::string& line) { return reader.read_line(line); };
    io.out = [&out](const std::string& text) { out += text; };
    io.err = [&err](const std::string& text) { err += text + "\n"; };
    io.interrupted = &interrupted;
    io.process_alive = []() { return true; };
    io.process_exit_code = []() { return 0UL; };

    std::thread flipper([&interrupted]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        interrupted.store(true);
    });

    const auto started = std::chrono::steady_clock::now();
    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), io);
    const long long elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started)
            .count();
    flipper.join();

    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 0);   // 被中断的输入不得发出请求
    // 逐字节钉住可见行为：提示符 → 中断提示（含前置换行，避免与 `>>> ` 粘在一行）
    DEBUG_EXPECT_STREQ(out.c_str(), ">>> \n[中断] 收到 Ctrl+C，正在退出会话\n");
    DEBUG_EXPECT_TRUE(err.empty());
    DEBUG_EXPECT_TRUE(elapsed_ms < 1000);               // 关键：不再等用户敲回车
    stdin_stub->Close();
    server.Stop();
}

// ── T10b: cil_max_history 滑窗——只保留最近 N 轮 ──
DEBUG_TEST(lingshu_run_e2e, history_sliding_window_configurable) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    // 5 轮输入/回复，cil_max_history=2：第 5 轮请求体应只含第 4、5 轮
    server.SetReplies({MakeReply({"R1"}), MakeReply({"R2"}), MakeReply({"R3"}),
                       MakeReply({"R4"}), MakeReply({"R5"})});

    ScriptedChat chat;
    chat.lines = {"T1", "T2", "T3", "T4", "T5", "exit"};
    chat.arm();
    std::map<std::string, std::string> params = empty_params();
    params["cil_max_history"] = "2";

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), params, chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 5);

    const std::vector<std::string> bodies = server.request_bodies();
    DEBUG_EXPECT_EQ(bodies.size(), static_cast<std::size_t>(5));
    if (bodies.size() == 5) {
        // 裁剪发生在「追加本轮回复」之后：第 5 轮请求带的是裁到最近 2 轮的
        // history（T3/R3、T4/R4）+ 当前 T5，故不含 T1/T2。
        DEBUG_EXPECT_TRUE(bodies[4].find("T4") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[4].find("T5") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[4].find("T3") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[4].find("T2") == std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[4].find("T1") == std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[4].find("R4") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[4].find("R1") == std::string::npos);
        // 第 3 轮请求尚未裁剪（history 2 轮 + 当前 T3），仍含 T1
        DEBUG_EXPECT_TRUE(bodies[2].find("T1") != std::string::npos);
        // 第 4 轮请求用的是裁到最近 2 轮的 history（T2/R2、T3/R3）+ T4
        DEBUG_EXPECT_TRUE(bodies[3].find("T1") == std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[3].find("T2") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[3].find("T4") != std::string::npos);
    }
    server.Stop();
}

// ── T10b: 字符预算由传入值控制——超预算时丢最旧轮 ──
DEBUG_TEST(lingshu_run_e2e, history_char_budget_from_caller) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"R1"}), MakeReply({"R2"}), MakeReply({"R3"})});

    ScriptedChat chat;
    chat.lines = {"AAAA", "BBBB", "CCCC", "exit"};
    chat.arm();
    // 轮数上限默认 8；每轮 user+reply 共 4+2=6 字节，传 8 字节预算：
    // 两轮 12 > 8，故第 3 轮提交前裁剪后 history 只剩第 2 轮（BBBB/R2）+ 当前 CCCC，不含 AAAA。
    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io, 8);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 3);

    const std::vector<std::string> bodies = server.request_bodies();
    DEBUG_EXPECT_EQ(bodies.size(), static_cast<std::size_t>(3));
    if (bodies.size() == 3) {
        DEBUG_EXPECT_TRUE(bodies[2].find("BBBB") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[2].find("CCCC") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[2].find("AAAA") == std::string::npos);
    }
    server.Stop();
}

// ── T6: Bearer ctl 令牌随请求附带（v1_auth=true 的客户端侧证据）──
DEBUG_TEST(lingshu_run_e2e, bearer_token_sent_as_authorization_header) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    server.SetReplies({MakeReply({"答"}), MakeReply({"答"})});

    ScriptedChat with_token;
    with_token.lines = {"问题", "exit"};
    with_token.arm();
    const int rc1 = lingshu::run_chat_loop(
        "e2e-model", server.port(), empty_params(), with_token.io, 0,
        "sk-0123456789abcdef0123456789abcdef");
    DEBUG_EXPECT_EQ(rc1, 0);

    ScriptedChat no_token;
    no_token.lines = {"问题", "exit"};
    no_token.arm();
    const int rc2 = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(),
                                           no_token.io, 0, "");
    DEBUG_EXPECT_EQ(rc2, 0);

    DEBUG_EXPECT_EQ(server.chat_requests(), 2);
    const std::vector<std::string> headers = server.auth_headers();
    DEBUG_EXPECT_EQ(headers.size(), static_cast<std::size_t>(2));
    if (headers.size() == 2) {
        DEBUG_EXPECT_STREQ(headers[0].c_str(),
                           "Bearer sk-0123456789abcdef0123456789abcdef");
        DEBUG_EXPECT_TRUE(headers[1].empty());  // 空令牌不发 Authorization 头
    }
    server.Stop();
}

// ── T6: 后端错误载荷按本轮失败报出（闸门拒绝 JSON 字符串 / 裸文本错误）──
DEBUG_TEST(lingshu_run_e2e, backend_error_payload_reported) {
    lingshu::test::FakeLlamaServer server;
    DEBUG_EXPECT_TRUE(server.Start());
    lingshu::test::FakeReply gate_error;
    gate_error.raw_data_events = {"\"资源闸门拒绝加载：内存不足\"", "[DONE]"};
    lingshu::test::FakeReply bare_error;
    bare_error.raw_data_events = {"invalid_request"};
    server.SetReplies({gate_error, bare_error, MakeReply({"恢复"})});

    ScriptedChat chat;
    chat.lines = {"第一轮", "第二轮", "第三轮", "exit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop("e2e-model", server.port(), empty_params(), chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(server.chat_requests(), 3);
    DEBUG_EXPECT_TRUE(
        chat.err.find("[本轮失败] 资源闸门拒绝加载：内存不足") != std::string::npos);
    DEBUG_EXPECT_TRUE(chat.err.find("[本轮失败] invalid_request") != std::string::npos);
    // 失败轮不进历史也不出正文；恢复轮正常流式输出
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> \n>>> \n>>> 恢复\n>>> ");
    server.Stop();
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
