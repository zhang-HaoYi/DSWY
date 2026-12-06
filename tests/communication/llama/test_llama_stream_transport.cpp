/**
 * @file test_llama_stream_transport.cpp
 * @brief communication/llama 通用流式 HttpTransport 反哺测试（SSE）
 * @details 全部用例自包含，不依赖真实 llama.cpp：
 *          - 增量 chunked 解码器与 SSE 解析器用合成字节流单测；
 *          - 端到端流式传输用进程内回环 HTTP 服务，逐块喂入大于 4096 字节的
 *            chunked 分块，验证 SSE 事件回调顺序、事件边界与不被截断。
 */

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include <debug/test.hpp>

#include <communication/llama/detail/stream_codec.hpp>
#include <communication/llama/llama_stream_transport.hpp>
#include <communication/llama/llama_transport.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
constexpr socket_t kInvalidSocket = INVALID_SOCKET;
void close_socket(socket_t fd) {
    if (fd != INVALID_SOCKET) closesocket(fd);
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
constexpr socket_t kInvalidSocket = -1;
void close_socket(socket_t fd) {
    if (fd >= 0) ::close(fd);
}
#endif

namespace {

using comm::llama::HttpRequest;
using comm::llama::StreamEvent;
using comm::llama::StreamTransport;
using comm::llama::detail::ChunkedDecoder;
using comm::llama::detail::SseEvent;
using comm::llama::detail::SseParser;

std::uint16_t pick_free_port() {
#ifdef _WIN32
    const socket_t probe = ::socket(AF_INET, SOCK_STREAM, 0);
    if (probe == kInvalidSocket) return 0;
#else
    const socket_t probe = ::socket(AF_INET, SOCK_STREAM, 0);
    if (probe < 0) return 0;
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    std::uint16_t port = 0;
#ifdef _WIN32
    int len = sizeof(addr);
    if (bind(probe, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
        getsockname(probe, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        port = ntohs(addr.sin_port);
    }
    closesocket(probe);
#else
    socklen_t len = sizeof(addr);
    if (bind(probe, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
        getsockname(probe, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        port = ntohs(addr.sin_port);
    }
    ::close(probe);
#endif
    return port;
}

// 把一段文本编码为 chunked 分块体；故意让单块超过 4096 字节。
std::string make_chunked(const std::string& body, std::size_t chunk_size,
                         bool final_newline = false) {
    std::string out;
    std::size_t pos = 0;
    while (pos < body.size()) {
        const std::size_t n = (std::min)(chunk_size, body.size() - pos);
        char size_line[32];
        std::snprintf(size_line, sizeof(size_line), "%zX\r\n", n);
        out += size_line;
        out.append(body, pos, n);
        out += "\r\n";
        pos += n;
    }
    out += "0\r\n\r\n";
    if (final_newline) out += "\n";
    return out;
}

class LoopbackServer {
public:
    LoopbackServer(std::uint16_t port, std::string response)
        : port_(port), response_(std::move(response)) {}

    ~LoopbackServer() { stop(); }

    bool start() {
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ == kInvalidSocket) return false;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port_);
        if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            close_socket(listen_fd_);
            listen_fd_ = kInvalidSocket;
            return false;
        }
        if (listen(listen_fd_, 4) != 0) {
            close_socket(listen_fd_);
            listen_fd_ = kInvalidSocket;
            return false;
        }
        running_ = true;
        thread_ = std::thread([this] { serve(); });
        return true;
    }

    void stop() {
        running_ = false;
        if (thread_.joinable()) thread_.join();
        if (listen_fd_ != kInvalidSocket) {
            close_socket(listen_fd_);
            listen_fd_ = kInvalidSocket;
        }
    }

private:
    void serve() {
        while (running_) {
            fd_set read_set;
            FD_ZERO(&read_set);
            FD_SET(listen_fd_, &read_set);
            timeval tv{0, 50 * 1000};
#ifdef _WIN32
            const int nfds = 0;
#else
            const int nfds = static_cast<int>(listen_fd_) + 1;
#endif
            if (select(nfds, &read_set, nullptr, nullptr, &tv) <= 0) continue;
            if (!FD_ISSET(listen_fd_, &read_set)) continue;
            const socket_t client = accept(listen_fd_, nullptr, nullptr);
            if (client == kInvalidSocket) continue;
            handle(client);
            close_socket(client);
        }
    }

    void handle(socket_t client) {
        char buf[512];
        std::string request;
        while (request.find("\r\n\r\n") == std::string::npos) {
            const int got = ::recv(client, buf, sizeof(buf), 0);
            if (got <= 0) return;
            request.append(buf, static_cast<std::size_t>(got));
        }
        // 分两次写出响应，第一次只发头部加前半段 chunked 体，
        // 模拟流式服务器逐块吐出的场景。
        const std::size_t split = response_.find("\r\n\r\n");
        if (split == std::string::npos) return;
        const std::size_t head_end = split + 4;
        const std::size_t half = head_end + (response_.size() - head_end) / 2;
        send_all(client, response_.substr(0, half));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        send_all(client, response_.substr(half));
        // 不主动关闭：依赖 chunked 终止块判结束，验证流的确定性收尾。
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    static void send_all(socket_t client, const std::string& bytes) {
        std::size_t offset = 0;
        while (offset < bytes.size()) {
            const int sent = ::send(client, bytes.data() + offset,
                                    static_cast<int>(bytes.size() - offset), 0);
            if (sent <= 0) return;
            offset += static_cast<std::size_t>(sent);
        }
    }

    std::uint16_t port_;
    std::string response_;
    socket_t listen_fd_ = kInvalidSocket;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

void collect_event(const SseEvent& event, void* context) {
    auto* out = static_cast<std::vector<std::string>*>(context);
    out->push_back(event.data);
}

}  // namespace

DEBUG_TEST(llama_stream_codec, chunked_decoder_handles_split_and_large_chunks) {
    const std::string body(9000, 'x');
    const std::string chunked = make_chunked(body, 5000);
    ChunkedDecoder decoder;
    std::string decoded;
    bool waiting = false;
    bool finished = false;

    // 故意切在分块中部（含长度行与数据跨多次 feed）。
    for (std::size_t pos = 0; pos < chunked.size(); pos += 37) {
        const std::size_t n = (std::min)(std::size_t(37), chunked.size() - pos);
        const bool ok = decoder.feed(std::string_view(chunked).substr(pos, n), decoded,
                                     waiting, finished);
        DEBUG_EXPECT_TRUE(ok);
    }
    DEBUG_EXPECT_TRUE(finished);
    DEBUG_EXPECT_EQ(decoded.size(), body.size());
    DEBUG_EXPECT_TRUE(decoded == body);
}

DEBUG_TEST(llama_stream_codec, chunked_decoder_rejects_malformed_size) {
    const std::string broken = "ZZ\r\ntext\r\n0\r\n\r\n";
    ChunkedDecoder decoder;
    std::string decoded;
    bool waiting = false;
    bool finished = false;
    DEBUG_EXPECT_FALSE(decoder.feed(broken, decoded, waiting, finished));
}

DEBUG_TEST(llama_stream_codec, sse_parser_splits_events_and_multiline_data) {
    SseParser parser;
    std::vector<std::string> events;
    parser.feed("data: first\n\n"
                ": comment\nevent: message\ndata: line1\ndata: line2\n\n"
                "data: third\n",
                collect_event, &events);
    DEBUG_EXPECT_EQ(events.size(), std::size_t(2));
    if (events.size() >= 2) {
        DEBUG_EXPECT_STREQ(events[0].c_str(), "first");
        DEBUG_EXPECT_STREQ(events[1].c_str(), "line1\nline2");
    }
    parser.flush(collect_event, &events);
    DEBUG_EXPECT_EQ(events.size(), std::size_t(3));
    DEBUG_EXPECT_STREQ(events.back().c_str(), "third");
}

DEBUG_TEST(llama_stream_transport, sse_events_from_large_chunked_loopback) {
    const std::uint16_t port = pick_free_port();
    DEBUG_EXPECT_NE(port, 0);
    if (port == 0) return;

    std::string body;
    for (int i = 0; i < 40; ++i) {
        body += "data: chunk-" + std::to_string(i) + "\n\n";
    }
    // 插入一个超过 4096 字节的超长 data 行，覆盖 http_client 静默截断缺陷。
    body += "data: " + std::string(5000, 'L') + "\n\n";
    body += "data: [DONE]\n\n";

    const std::string response = "HTTP/1.1 200 OK\r\n"
                                 "Content-Type: text/event-stream\r\n"
                                 "Transfer-Encoding: chunked\r\n"
                                 "\r\n" +
                                 make_chunked(body, 6000);
    LoopbackServer server(port, response);
    DEBUG_EXPECT_TRUE(server.start());

    auto transport = comm::llama::make_stream_socket_transport();
    std::vector<StreamEvent> events;
    auto result = transport->send_stream(
        HttpRequest{"127.0.0.1", port, "POST", "/completion",
                    R"({"stream":true})", "application/json", 3000, {}},
        [&](const StreamEvent& event) { events.push_back(event); });
    DEBUG_EXPECT_TRUE(result.ok());

    std::vector<std::string> texts;
    bool saw_done = false;
    for (const auto& event : events) {
        if (event.type == StreamEvent::Type::data) {
            texts.push_back(event.data);
        } else if (event.type == StreamEvent::Type::done) {
            saw_done = true;
        } else {
            DEBUG_EXPECT_TRUE(false);  // 不应出现 error 事件
        }
    }
    DEBUG_EXPECT_TRUE(saw_done);
    DEBUG_EXPECT_EQ(texts.size(), std::size_t(42));
    if (texts.size() >= 42) {
        DEBUG_EXPECT_STREQ(texts[0].c_str(), "chunk-0");
        DEBUG_EXPECT_STREQ(texts[39].c_str(), "chunk-39");
        DEBUG_EXPECT_EQ(texts[40].size(), std::size_t(5000));
        DEBUG_EXPECT_STREQ(texts[41].c_str(), "[DONE]");
    }
}

DEBUG_TEST(llama_stream_transport, connection_refused_reports_error) {
    const std::uint16_t port = pick_free_port();
    DEBUG_EXPECT_NE(port, 0);
    if (port == 0) return;
    auto transport = comm::llama::make_stream_socket_transport();
    int callbacks = 0;
    auto result = transport->send_stream(
        HttpRequest{"127.0.0.1", port, "GET", "/", "", "", 300, {}},
        [&](const StreamEvent&) { ++callbacks; });
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(callbacks, 0);
}

int main(int argc, char** argv) {
#ifdef _WIN32
    WSADATA wsa_data;
    WSAStartup(MAKEWORD(2, 2), &wsa_data);
#endif
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
