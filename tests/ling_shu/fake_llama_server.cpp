/**
 * @file fake_llama_server.cpp
 * @brief 进程内假服务端实现（只给测试用；Winsock 直写，不依赖 http_server）
 *
 * 实现要点：
 *   - 单 accept 线程 + 每连接一个 worker 线程；Stop() 先置 stopping_ 并通过自管道
 *     唤醒 select()，再 join，保证不在请求在途时析构；
 *   - T6：只识别 POST /lingshu/v1/chat/completions、GET /health，其余回 404
 *     （路径即后端 v1 端点，--run 不再直连 llama 的 /v1/chat/completions）；
 *   - 请求按 Content-Length 读满 body（客户端 http_codec 固定发 Content-Length）；
 *     Authorization 头原文一并留存，供断言 Bearer ctl 令牌；
 *   - 应答严格按 FakeReply::Mode 生成三种形态，chunked 形态每事件一个 chunk，
 *     结尾写 0\r\n\r\n 终止块 —— 客户端据此靠事件边界结束，不需 EOF。
 */

#include "fake_llama_server.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <string>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace lingshu {
namespace test {
namespace {

#ifdef _WIN32
using socket_t = SOCKET;
constexpr socket_t k_invalid_socket = INVALID_SOCKET;
#else
using socket_t = int;
constexpr socket_t k_invalid_socket = -1;
#endif

socket_t to_socket(std::uintptr_t handle) { return static_cast<socket_t>(handle); }
std::uintptr_t to_handle(socket_t socket) { return static_cast<std::uintptr_t>(socket); }

void close_socket(socket_t socket) {
    if (socket == k_invalid_socket) return;
#ifdef _WIN32
    closesocket(socket);
#else
    close(socket);
#endif
}

std::string json_escape(const std::string& text) {
    // 只做最小 JSON 转义（测试内容都是中英文与常见标点）
    std::string escaped;
    escaped.reserve(text.size() + 8);
    for (const char ch : text) {
        switch (ch) {
            case '"': escaped += "\\\""; break;
            case '\\': escaped += "\\\\"; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default: escaped += ch; break;
        }
    }
    return escaped;
}

/// /v1/chat/completions 的 delta data 事件：content 与 reasoning_content 分开
std::string event_payload(const std::string& content,
                          const std::string& reasoning,
                          bool finish) {
    std::string delta = "{\"content\":\"" + json_escape(content) + "\"";
    if (!reasoning.empty()) {
        delta += ",\"reasoning_content\":\"" + json_escape(reasoning) + "\"";
    }
    delta += "}";
    const std::string finish_value = finish ? "\"stop\"" : "null";
    return "data: {\"choices\":[{\"delta\":" + delta +
           ",\"finish_reason\":" + finish_value + "}]}\n\n";
}

bool send_all(socket_t socket, const std::string& bytes) {
    std::size_t sent = 0;
    while (sent < bytes.size()) {
        const int chunk = static_cast<int>(bytes.size() - sent);
        const int written = ::send(socket, bytes.data() + sent, chunk, 0);
        if (written <= 0) return false;
        sent += static_cast<std::size_t>(written);
    }
    return true;
}

std::string to_hex(std::size_t value) {
    static const char* digits = "0123456789abcdef";
    if (value == 0) return "0";
    std::string out;
    while (value > 0) {
        out.insert(out.begin(), digits[value % 16]);
        value /= 16;
    }
    return out;
}

std::string http_head(int status, const std::string& extra_headers) {
    std::string head = "HTTP/1.1 " + std::to_string(status) + " " +
                       (status == 200 ? "OK" : "Internal Server Error") + "\r\n";
    head += "Server: FakeLlama/1.0\r\n";
    head += "Connection: close\r\n";
    head += extra_headers;
    head += "\r\n";
    return head;
}

/// 从请求头文本取指定头的值（键大小写不敏感，值去首尾空白；缺失返回空串）
std::string header_value(const std::string& head, const std::string& lower_name) {
    std::size_t pos = 0;
    const auto trim = [](std::string text) {
        std::size_t begin = 0;
        std::size_t end = text.size();
        const auto is_space = [](char ch) {
            return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
        };
        while (begin < end && is_space(text[begin])) ++begin;
        while (end > begin && is_space(text[end - 1])) --end;
        return text.substr(begin, end - begin);
    };
    while (pos < head.size()) {
        std::size_t eol = head.find("\r\n", pos);
        if (eol == std::string::npos) {
            eol = head.size();
        }
        const std::string line = head.substr(pos, eol - pos);
        pos = eol + 2;
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        std::string key = line.substr(0, colon);
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        if (key == lower_name) {
            return trim(line.substr(colon + 1));
        }
    }
    return std::string();
}

}  // namespace

FakeLlamaServer::FakeLlamaServer() = default;

FakeLlamaServer::~FakeLlamaServer() { Stop(); }

bool FakeLlamaServer::Start(std::uint16_t preferred_port) {
#ifdef _WIN32
    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) return false;
#endif
    const socket_t listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == k_invalid_socket) return false;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    // 0 = 系统分配（绝不占用 8765 等固定端口）；非 0 = 调用方指定
    // （进程级桩被后端拉起时必须绑定后端分配的 llama 端口）
    addr.sin_port = htons(preferred_port);
    if (::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close_socket(listener);
        return false;
    }
    if (::listen(listener, 8) != 0) {
        close_socket(listener);
        return false;
    }
    sockaddr_in bound{};
#ifdef _WIN32
    int bound_len = sizeof(bound);
#else
    socklen_t bound_len = sizeof(bound);
#endif
    if (::getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &bound_len) != 0) {
        close_socket(listener);
        return false;
    }
    port_ = ntohs(bound.sin_port);
    listen_handle_ = to_handle(listener);

    running_.store(true);
    stopping_.store(false);
    accept_thread_ = std::thread([this]() { ServeLoop(); });
    return true;
}

void FakeLlamaServer::Stop() {
    running_.store(false);
    stopping_.store(true);
    join_and_close();
}

void FakeLlamaServer::join_and_close() {
    // 唤醒阻塞在 accept 上的线程：连接一次本机端口即可（比自管道更简单可靠）
    if (listen_handle_ != 0) {
        const socket_t listener = to_socket(listen_handle_);
        const socket_t wake = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (wake != k_invalid_socket) {
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons(port_);
            ::connect(wake, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
            close_socket(wake);
        }
        (void)listener;
    }
    if (accept_thread_.joinable()) accept_thread_.join();
    for (std::thread& worker : workers_) {
        if (worker.joinable()) worker.join();
    }
    workers_.clear();
    if (listen_handle_ != 0) {
        close_socket(to_socket(listen_handle_));
        listen_handle_ = 0;
    }
}

void FakeLlamaServer::ServeLoop() {
    while (!stopping_.load()) {
        const socket_t listener = to_socket(listen_handle_);
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(listener, &read_set);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 50 * 1000;  // 50ms 轮询，Stop 最迟在此粒度生效
        const int ready = ::select(static_cast<int>(listener) + 1, &read_set, nullptr, nullptr, &tv);
        if (ready <= 0) continue;
        if (!FD_ISSET(listener, &read_set)) continue;
        const socket_t client = ::accept(listener, nullptr, nullptr);
        if (client == k_invalid_socket) continue;
        if (stopping_.load()) {
            close_socket(client);
            break;
        }
        workers_.emplace_back([this, client]() { HandleConnection(to_handle(client)); });
    }
}

void FakeLlamaServer::HandleConnection(std::uintptr_t socket_handle) {
    const socket_t client = to_socket(socket_handle);
    // 读请求头（到 \r\n\r\n），再按 Content-Length 读满 body
    std::string buffer;
    char chunk[4096];
    std::size_t head_end = std::string::npos;
    while (head_end == std::string::npos) {
        const int got = ::recv(client, chunk, sizeof(chunk), 0);
        if (got <= 0) {
            close_socket(client);
            return;
        }
        buffer.append(chunk, static_cast<std::size_t>(got));
        head_end = buffer.find("\r\n\r\n");
    }
    const std::string head = buffer.substr(0, head_end);
    std::string body = buffer.substr(head_end + 4);

    std::size_t content_length = 0;
    {
        std::string lower = head;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        const std::string key = "content-length:";
        const std::size_t at = lower.find(key);
        if (at != std::string::npos) {
            content_length = static_cast<std::size_t>(std::stoul(lower.substr(at + key.size())));
        }
    }
    while (body.size() < content_length) {
        const int got = ::recv(client, chunk, sizeof(chunk), 0);
        if (got <= 0) break;
        body.append(chunk, static_cast<std::size_t>(got));
    }

    // 解析请求行：取请求目标（第一个空格与第二个空格之间）
    const std::string first_line = head.substr(0, head.find("\r\n"));
    std::string request_path;
    {
        const std::size_t space1 = first_line.find(' ');
        if (space1 != std::string::npos) {
            const std::size_t space2 = first_line.find(' ', space1 + 1);
            request_path = first_line.substr(
                space1 + 1,
                space2 == std::string::npos ? std::string::npos : space2 - space1 - 1);
        }
    }
    // T6：两个 chat 路径都认——run_chat 客户端打后端端点 /lingshu/v1/chat/completions，
    // 后端 relay_stream 打 llama 端点 /v1/chat/completions（同一套 SSE 应答）
    const bool is_chat = request_path == "/lingshu/v1/chat/completions" ||
                         request_path == "/v1/chat/completions";
    const bool is_health = request_path == "/health";

    if (is_health) {
        health_requests_.fetch_add(1);
        const std::string payload = "{\"status\":\"ok\"}";
        std::string response = http_head(200, "Content-Type: application/json\r\nContent-Length: " +
                                                  std::to_string(payload.size()) + "\r\n");
        response += payload;
        send_all(client, response);
        close_socket(client);
        return;
    }
    if (!is_chat) {
        const std::string payload = "{\"error\":\"not found\"}";
        std::string response =
            http_head(404, "Content-Type: application/json\r\nContent-Length: " +
                               std::to_string(payload.size()) + "\r\n");
        response += payload;
        send_all(client, response);
        close_socket(client);
        return;
    }

    const int index = chat_requests_.fetch_add(1);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        request_bodies_.push_back(body);
        // T6：留存 Authorization 头原文（缺失为空串），断言 Bearer ctl 令牌
        auth_headers_.push_back(header_value(head, "authorization"));
        chat_paths_.push_back(request_path);
    }
    const FakeReply reply = ReplyFor(index);
    SendHttp(socket_handle, reply);
    if (!reply.keep_connection_open) {
        close_socket(client);
    } else {
        // 保持连接：让客户端自己结束（用于「事件边界 vs EOF」对照）
        char drain[256];
        while (::recv(client, drain, sizeof(drain), 0) > 0) {
        }
        close_socket(client);
    }
}

void FakeLlamaServer::SendHttp(std::uintptr_t socket_handle, const FakeReply& reply) {
    const socket_t client = to_socket(socket_handle);
    if (reply.error_status != 0) {
        const std::string payload = "{\"error\":\"fake failure\"}";
        std::string response = http_head(reply.error_status,
                                         "Content-Type: application/json\r\nContent-Length: " +
                                             std::to_string(payload.size()) + "\r\n");
        response += payload;
        send_all(client, response);
        return;
    }

    std::vector<std::string> events;
    if (!reply.raw_data_events.empty()) {
        // T6：裸 data 载荷原样发出（模拟后端错误文本），不包 choices、不补 stop 事件
        events.reserve(reply.raw_data_events.size());
        for (const std::string& payload : reply.raw_data_events) {
            events.push_back("data: " + payload + "\n\n");
        }
    } else {
        events.reserve(reply.contents.size() + reply.reasoning_contents.size() + 2);
        for (const std::string& content : reply.contents) {
            events.push_back(event_payload(content, "", false));
        }
        for (const std::string& reasoning : reply.reasoning_contents) {
            events.push_back(event_payload("", reasoning, false));
        }
        if (reply.final_stop_event) {
            events.push_back(event_payload("", "", true));
        }
    }

    std::string stream;
    for (const std::string& event : events) stream += event;

    switch (reply.mode) {
        case FakeReply::Mode::chunked: {
            std::string response = http_head(200,
                                             "Content-Type: text/event-stream\r\n"
                                             "Cache-Control: no-cache\r\n"
                                             "Transfer-Encoding: chunked\r\n");
            for (const std::string& event : events) {
                response += to_hex(event.size()) + "\r\n" + event + "\r\n";
            }
            response += "0\r\n\r\n";  // 终止块：客户端据此判定事件边界结束
            send_all(client, response);
            break;
        }
        case FakeReply::Mode::content_length: {
            std::string response = http_head(200,
                                             "Content-Type: text/event-stream\r\n"
                                             "Cache-Control: no-cache\r\n"
                                             "Content-Length: " + std::to_string(stream.size()) +
                                                 "\r\n");
            response += stream;
            send_all(client, response);
            break;
        }
        case FakeReply::Mode::bare_no_length: {
            // 故意不给长度也不分块：客户端只能靠 EOF 或超时结束（缺陷对照）
            std::string response = http_head(200,
                                             "Content-Type: text/event-stream\r\n"
                                             "Cache-Control: no-cache\r\n");
            response += stream;
            send_all(client, response);
            break;
        }
        default:
            break;
    }
}

FakeReply FakeLlamaServer::ReplyFor(int index) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (replies_.empty()) {
        FakeReply fallback;
        fallback.contents = {"你好"};
        return fallback;
    }
    if (index < 0) return replies_.front();
    const std::size_t at = static_cast<std::size_t>(index);
    if (at >= replies_.size()) return replies_.back();
    return replies_[at];
}

void FakeLlamaServer::SetReplies(std::vector<FakeReply> replies) {
    std::lock_guard<std::mutex> lock(mutex_);
    replies_ = std::move(replies);
}

std::vector<std::string> FakeLlamaServer::request_bodies() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return request_bodies_;
}

std::vector<std::string> FakeLlamaServer::auth_headers() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return auth_headers_;
}

std::vector<std::string> FakeLlamaServer::chat_paths() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return chat_paths_;
}

}  // namespace test
}  // namespace lingshu
