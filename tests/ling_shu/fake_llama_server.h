/**
 * @file fake_llama_server.h
 * @brief 测试专用的进程内假服务端（T8 建立；T6 起扮演灵枢后端 v1 端点）
 *
 * 为什么需要它：本机 llama-server.exe 因缺 ggml/llama/mtmd DLL 无法运行
 * （0xC0000135），「--run 拉起→流式输出→多轮输入→退出停机」端到端无法真机验证。
 * 本夹具在测试进程内起一个只有几十行的 socket 服务器，逐字节模仿后端
 * /lingshu/v1/chat/completions 的流式响应（Transfer-Encoding: chunked +
 * data: {...} SSE），于是交互循环的真实代码（lingshu::run_chat_loop + 真实
 * StreamTransport）可以在自动化里被完整驱动。
 *
 * T6 口径：请求路径改为后端端点 /lingshu/v1/chat/completions（--run 不再直连
 * llama 的 /v1/chat/completions）；应答 wire 形态与后端 relay_stream 一致。
 *
 * 为什么不用 network::api::http_server：它强制写 Content-Length 并且在 handler
 * 返回后一次性发完响应（http_server.cpp send_response），既发不了 chunked 也无法
 * 「发完 stop 事件但不断开连接」——而后者正是方案 5 风险要求的正面证据。
 *
 * 线程与生命周期纪律：Stop() 会先发「关闭码」让读线程退出、再 join，绝不在请求
 * 在途时析构（规避 http_server.cpp:111-117 那类 use-after-free）。
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lingshu {
namespace test {

/// 一轮 /lingshu/v1/chat/completions 的应答脚本
struct FakeReply {
    /// 依次作为 data 事件的 choices[0].delta.content（每个都会包成 chat SSE）
    std::vector<std::string> contents;
    /// 可选项：插入一个带 reasoning_content 的 data 事件（思考文字，默认折叠不显示）
    std::vector<std::string> reasoning_contents;
    /// T6：裸 data 载荷原文（非空时按序原样发出，不包 choices），用于模拟
    /// 后端错误载荷（JSON 字符串 / 裸文本 / 带 error 字段的对象）
    std::vector<std::string> raw_data_events;
    /// 是否在最后补一个 finish_reason="stop" 的 data 事件（默认是）
    bool final_stop_event = true;
    /// 响应形态（决定「能否靠事件边界结束」）
    enum class Mode {
        chunked,          ///< Transfer-Encoding: chunked + 终止块（llama.cpp 的真实形态）
        content_length,   ///< Content-Length 定长（另一种合法形态）
        bare_no_length    ///< 裸 SSE，无 CL 无 chunked —— 只能靠 EOF/timeout 结束（缺陷对照）
    };
    Mode mode = Mode::chunked;
    /// 保持连接不关闭（default true）：即使事件已经发完也不主动 close
    bool keep_connection_open = false;
    /// 返回非 2xx 状态（流错误用例）
    int error_status = 0;
};

/// 进程内假 llama-server（只监听 127.0.0.1，端口由操作系统分配）
class FakeLlamaServer {
public:
    FakeLlamaServer();
    ~FakeLlamaServer();

    FakeLlamaServer(const FakeLlamaServer&) = delete;
    FakeLlamaServer& operator=(const FakeLlamaServer&) = delete;

    /**
     * @brief 起监听；成功返回 true，端口用 port()
     * @param preferred_port 0 = 系统分配（绝不触碰 8765）；非 0 = 固定端口
     *        （进程级桩以 llama-server.exe 身份被后端拉起时必须用后端指定的端口）
     */
    bool Start(std::uint16_t preferred_port = 0);

    /// 停监听并 join 所有线程（幂等；返回后不再有在途请求）
    void Stop();

    /// 实际监听端口（Start() 成功后有效）
    std::uint16_t port() const { return port_; }

    /// 收到的 /lingshu/v1/chat/completions 请求数（线程安全）
    int chat_requests() const { return chat_requests_.load(); }

    /// 收到的 /health 请求数（线程安全）
    int health_requests() const { return health_requests_.load(); }

    /// 按序设置应答脚本：第 n 次 /lingshu/v1/chat/completions 用 replies[n]（越界则用最后一条）
    void SetReplies(std::vector<FakeReply> replies);

    /// 收到的每个 /lingshu/v1/chat/completions 请求体原文（按到达顺序，便于断言 messages 内容）
    std::vector<std::string> request_bodies() const;

    /// 收到的每个请求的 Authorization 头原文（缺失记空串；T6 断言 Bearer ctl 令牌）
    std::vector<std::string> auth_headers() const;

    /// 收到的每个 chat 请求的路径原文（T6 断言客户端打的是后端 v1 端点，
    /// 后端中继打的是 llama 的 /v1/chat/completions）
    std::vector<std::string> chat_paths() const;

private:
    void ServeLoop();
    void HandleConnection(std::uintptr_t socket_handle);
    void SendHttp(std::uintptr_t socket_handle, const FakeReply& reply);
    void join_and_close();
    FakeReply ReplyFor(int index) const;

    std::uint16_t port_ = 0;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};
    std::atomic<int> chat_requests_{0};
    std::atomic<int> health_requests_{0};

    mutable std::mutex mutex_;
    std::vector<FakeReply> replies_;
    std::vector<std::string> request_bodies_;
    std::vector<std::string> auth_headers_;
    std::vector<std::string> chat_paths_;

    std::thread accept_thread_;
    std::vector<std::thread> workers_;
    std::uintptr_t listen_handle_ = 0;  // SOCKET 以整数保存，避免头文件依赖 winsock
};

}  // namespace test
}  // namespace lingshu
