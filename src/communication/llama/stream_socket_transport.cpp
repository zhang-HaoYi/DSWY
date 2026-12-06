/**
 * @file stream_socket_transport.cpp
 * @brief 通用流式 HTTP 传输实现
 * @details 直接走 socket 读取响应体：先逐块解析 HTTP 头部，再以增量 chunked
 *          解码器还原响应体并按 SSE 事件回调。不依赖 EOF 判定流结束，
 *          绕开 http_client 的 4096 字节静默截断缺陷。
 */

#include "communication/llama/llama_stream_transport.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "communication/llama/detail/http_codec.hpp"
#include "communication/llama/detail/stream_codec.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_handle = SOCKET;
constexpr socket_handle kInvalidSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
using socket_handle = int;
constexpr socket_handle kInvalidSocket = -1;
#endif

namespace comm {
namespace llama {
namespace {
namespace detail_net {

#ifdef _WIN32
bool would_block(int error) {
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
}

int last_error() {
    return WSAGetLastError();
}
#else
bool would_block(int error) {
    return error == EAGAIN || error == EWOULDBLOCK || error == EINPROGRESS;
}

int last_error() {
    return errno;
}
#endif

// 套接字守卫：RAII 关闭，拷贝禁用。
class SocketGuard {
public:
    explicit SocketGuard(socket_handle fd = kInvalidSocket) noexcept : fd_(fd) {}
    ~SocketGuard() noexcept { reset(); }
    SocketGuard(const SocketGuard&) = delete;
    SocketGuard& operator=(const SocketGuard&) = delete;

    SocketGuard(SocketGuard&& other) noexcept : fd_(other.release()) {}
    SocketGuard& operator=(SocketGuard&& other) noexcept {
        if (this != &other) reset(other.release());
        return *this;
    }

    socket_handle get() const noexcept { return fd_; }
    bool valid() const noexcept { return fd_ != kInvalidSocket; }

    socket_handle release() noexcept {
        const socket_handle fd = fd_;
        fd_ = kInvalidSocket;
        return fd;
    }

    void reset(socket_handle fd = kInvalidSocket) noexcept {
        if (fd_ != kInvalidSocket) {
#ifdef _WIN32
            closesocket(fd_);
#else
            close(fd_);
#endif
        }
        fd_ = fd;
    }

private:
    socket_handle fd_;
};

// 非阻塞 connect + select 等待 + SO_ERROR 复核。
llama_result<SocketGuard> connect_one(const std::string& host, uint16_t port, int timeout_ms) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    const int gai = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &result);
    if (gai != 0 || result == nullptr) {
        return llama_result<SocketGuard>::failure(LlamaError::connection_failed, "地址解析失败");
    }

    int connected = -1;
    std::string reason = "连接失败";
    SocketGuard connected_guard;
    for (addrinfo* it = result; it != nullptr; it = it->ai_next) {
        SocketGuard guard(socket(it->ai_family, it->ai_socktype, it->ai_protocol));
        if (!guard.valid()) continue;

        int flags = 1;
#ifdef _WIN32
        u_long mode = 1;
        ioctlsocket(guard.get(), FIONBIO, &mode);
#else
        flags = fcntl(guard.get(), F_GETFL, 0);
        fcntl(guard.get(), F_SETFL, flags | O_NONBLOCK);
#endif
        const int rc = ::connect(guard.get(), it->ai_addr, static_cast<int>(it->ai_addrlen));
        if (rc == 0) {
            connected = 0;
        } else if (would_block(last_error())) {
            fd_set write_set;
            FD_ZERO(&write_set);
            FD_SET(guard.get(), &write_set);
            timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
            const int ready = select(0, nullptr, &write_set, nullptr, &tv);
            if (ready > 0) {
                int so_error = 0;
                socklen_t len = sizeof(so_error);
                getsockopt(guard.get(), SOL_SOCKET, SO_ERROR,
                           reinterpret_cast<char*>(&so_error), &len);
                if (so_error == 0) connected = 0;
                else reason = "连接被拒绝";
            } else if (ready == 0) {
                reason = "连接超时";
            }
        }
        if (connected == 0) {
            connected_guard = std::move(guard);
            break;
        }
    }
    freeaddrinfo(result);
    if (connected == 0) {
        return llama_result<SocketGuard>::success(std::move(connected_guard));
    }
    return llama_result<SocketGuard>::failure(LlamaError::connection_failed, reason);
}

bool send_all(socket_handle fd, std::string_view bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const int sent = ::send(fd, bytes.data() + offset,
                                static_cast<int>(bytes.size() - offset), 0);
        if (sent > 0) {
            offset += static_cast<std::size_t>(sent);
            continue;
        }
#ifdef _WIN32
        if (sent == SOCKET_ERROR && last_error() == WSAEWOULDBLOCK) {
#else
        if (sent < 0 && would_block(last_error())) {
#endif
            fd_set write_set;
            FD_ZERO(&write_set);
            FD_SET(fd, &write_set);
            timeval tv{3, 0};
            if (select(0, nullptr, &write_set, nullptr, &tv) > 0) continue;
        }
        return false;
    }
    return true;
}

// 按读取块回调原始字节；select 控制单次等待，不依赖对端 EOF。
// 回调返回 bool：true 继续读，false 表示「调用方已收齐，立即结束」。
// 回调要求结束时按正常结束返回 true —— 这不是读失败，不能与超时/错误混为一谈。
template <typename Fn>
bool read_chunks(socket_handle fd, int timeout_ms, Fn on_bytes) {
    for (;;) {
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(fd, &read_set);
        timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
        const int ready = select(0, &read_set, nullptr, nullptr, &tv);
        if (ready == 0) return false;
        if (ready < 0) return false;
        char buffer[4096];
        const int got = ::recv(fd, buffer, sizeof(buffer), 0);
        if (got > 0) {
            if (!on_bytes(std::string_view(buffer, static_cast<std::size_t>(got)))) return true;
            continue;
        }
        if (got == 0) return true;
#ifdef _WIN32
        if (last_error() == WSAEWOULDBLOCK) continue;
#else
        if (would_block(last_error())) continue;
#endif
        return false;
    }
}

}  // namespace detail_net

// 头部解析出的关键传输参数。
struct StreamHead {
    int status_code = 0;
    bool has_content_length = false;
    std::size_t content_length = 0;
    bool chunked = false;
};

// 只解析状态行与头部字段（复用 http_codec 的 build_request_bytes 生成请求）。
llama_result<StreamHead> parse_stream_head(const std::string& head) {
    const std::size_t line_end = head.find("\r\n");
    if (line_end == std::string::npos) {
        return llama_result<StreamHead>::failure(LlamaError::parse_error, "状态行不完整");
    }
    const std::string_view status_line(head.data(), line_end);
    const std::size_t space = status_line.find(' ');
    if (space == std::string_view::npos || status_line.substr(0, 5) != "HTTP/") {
        return llama_result<StreamHead>::failure(LlamaError::parse_error, "状态行非法");
    }
    std::size_t pos = space + 1;
    while (pos < status_line.size() && status_line[pos] == ' ') ++pos;
    std::size_t end = pos;
    while (end < status_line.size() && status_line[end] != ' ') ++end;
    std::size_t code = 0;
    for (std::size_t i = pos; i < end; ++i) {
        if (status_line[i] < '0' || status_line[i] > '9') {
            return llama_result<StreamHead>::failure(LlamaError::parse_error, "状态码非法");
        }
        code = code * 10 + static_cast<std::size_t>(status_line[i] - '0');
    }
    if (code < 100 || code > 999) {
        return llama_result<StreamHead>::failure(LlamaError::parse_error, "状态码非法");
    }

    StreamHead result;
    result.status_code = static_cast<int>(code);
    std::size_t cursor = line_end + 2;
    while (cursor < head.size()) {
        const std::size_t eol = head.find("\r\n", cursor);
        if (eol == std::string::npos) break;
        const std::string_view line(head.data() + cursor, eol - cursor);
        if (line.empty()) break;
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            return llama_result<StreamHead>::failure(LlamaError::parse_error, "头部行缺少冒号");
        }
        std::string name(line.substr(0, colon));
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const std::string_view value = line.substr(colon + 1);
        if (name == "content-length") {
            std::size_t length = 0;
            for (const char c : value) {
                if (c == ' ') continue;
                if (c < '0' || c > '9') {
                    return llama_result<StreamHead>::failure(LlamaError::parse_error,
                                                             "Content-Length 非法");
                }
                length = length * 10 + static_cast<std::size_t>(c - '0');
            }
            result.has_content_length = true;
            result.content_length = length;
        } else if (name == "transfer-encoding") {
            if (value.find("chunked") != std::string_view::npos) result.chunked = true;
        }
        cursor = eol + 2;
    }
    return llama_result<StreamHead>::success(std::move(result));
}

// 将原始响应体字节推给 SSE 解析器并回调。
void dispatch_body(std::string_view bytes, detail::SseParser& parser, StreamCallback& callback) {
    struct Context {
        StreamCallback* callback;
    } context{&callback};
    parser.feed(bytes,
                [](const detail::SseEvent& event, void* opaque) {
                    Context* ctx = static_cast<Context*>(opaque);
                    StreamEvent out;
                    out.type = StreamEvent::Type::data;
                    out.data = event.data;
                    (*ctx->callback)(out);
                },
                &context);
}

class StreamSocketTransport : public StreamTransport {
public:
    llama_result<void> send_stream(const HttpRequest& request, StreamCallback callback) override {
        if (!callback) {
            return llama_result<void>::failure(LlamaError::invalid_argument, "缺少流式回调");
        }
        if (request.host.empty() || request.port == 0 || request.method.empty() ||
            request.path.empty() || request.timeout_ms <= 0) {
            return llama_result<void>::failure(LlamaError::invalid_argument, "请求参数非法");
        }
        for (const char c : request.method) {
            if (c == '\r' || c == '\n') {
                return llama_result<void>::failure(LlamaError::invalid_argument,
                                                   "请求行包含非法字符");
            }
        }
        for (const auto& header : request.headers) {
            if (header.first.find('\r') != std::string::npos ||
                header.first.find('\n') != std::string::npos ||
                header.second.find('\r') != std::string::npos ||
                header.second.find('\n') != std::string::npos) {
                return llama_result<void>::failure(LlamaError::invalid_argument,
                                                   "请求头包含非法字符");
            }
        }

        auto connected = detail_net::connect_one(request.host, request.port, request.timeout_ms);
        if (!connected.ok()) {
            return llama_result<void>::failure(connected.error(), connected.message());
        }
        auto socket_guard = std::move(connected).value();

        const std::string request_bytes = detail::build_request_bytes(request);
        if (!detail_net::send_all(socket_guard.get(), request_bytes)) {
            return llama_result<void>::failure(LlamaError::request_failed, "请求发送失败");
        }

        // 先读头部。头部之后的字节可能已落在同一次 recv 中，必须交给同一条解码链。
        std::string head_buffer;
        bool head_ready = false;
        std::string tail;
        const bool read_ok = detail_net::read_chunks(
            socket_guard.get(), request.timeout_ms,
            [&](std::string_view bytes) {
                if (head_ready) {
                    tail.append(bytes.data(), bytes.size());
                    return true;
                }
                head_buffer.append(bytes.data(), bytes.size());
                const std::size_t head_end = head_buffer.find("\r\n\r\n");
                if (head_end == std::string::npos) return true;
                tail = head_buffer.substr(head_end + 4);
                head_buffer.resize(head_end + 4);
                head_ready = true;
                // 头部已齐：同一次 recv 里头部之后的字节都已进 tail，这里立即收手，
                // 让 body 读循环接着读，避免在「等头部」阶段白等到 timeout。
                return false;
            });
        if (!head_ready) {
            return llama_result<void>::failure(LlamaError::request_failed, "响应头读取失败");
        }

        auto parsed_head = parse_stream_head(head_buffer);
        if (!parsed_head.ok()) {
            return llama_result<void>::failure(parsed_head.error(), parsed_head.message());
        }
        const StreamHead& head = parsed_head.value();
        if (head.status_code < 200 || head.status_code >= 300) {
            return llama_result<void>::failure(LlamaError::http_error,
                                               "HTTP 状态码 " + std::to_string(head.status_code));
        }

        detail::SseParser parser;
        detail::ChunkedDecoder decoder;
        std::size_t body_bytes = 0;
        bool failed = false;
        bool stream_finished = false;

        auto consume = [&](std::string_view bytes) {
            // 返回 false = 本流已到边界或已失败，读循环应立即收手。
            // chunked 终止块（finished）与 content-length 读满都在这里收口：
            // 对端即使保持连接（HTTP/1.1 keep-alive）也不该再等到 timeout。
            if (stream_finished || failed) return false;
            std::string decoded;
            if (head.chunked) {
                bool waiting = false;
                bool finished = false;
                if (!decoder.feed(bytes, decoded, waiting, finished)) {
                    failed = true;
                    return false;
                }
                stream_finished = finished;
            } else {
                decoded.assign(bytes.data(), bytes.size());
            }
            const std::size_t accepted = head.has_content_length
                                             ? std::min(head.content_length - std::min(
                                                   body_bytes, head.content_length), decoded.size())
                                             : decoded.size();
            body_bytes += accepted;
            dispatch_body(std::string_view(decoded).substr(0, accepted), parser, callback);
            if (head.has_content_length && body_bytes >= head.content_length) {
                stream_finished = true;
            }
            return !(stream_finished || failed);
        };

        consume(tail);
        if (!failed && !stream_finished) {
            const bool driver_ok = detail_net::read_chunks(
                socket_guard.get(), request.timeout_ms,
                [&](std::string_view bytes) { return consume(bytes); });
            if (!driver_ok && !stream_finished && !failed) failed = true;
        }

        if (failed) {
            StreamEvent error_event;
            error_event.type = StreamEvent::Type::error;
            error_event.data = "流式响应解析失败";
            callback(error_event);
            return llama_result<void>::failure(LlamaError::parse_error, error_event.data);
        }

        parser.flush(
            [](const detail::SseEvent& event, void* opaque) {
                StreamCallback* callback_ptr = static_cast<StreamCallback*>(opaque);
                StreamEvent out;
                out.type = StreamEvent::Type::data;
                out.data = event.data;
                (*callback_ptr)(out);
            },
            &callback);

        StreamEvent done;
        done.type = StreamEvent::Type::done;
        callback(done);
        return llama_result<void>::success();
    }
};

}  // namespace

std::shared_ptr<StreamTransport> make_stream_socket_transport() {
    return std::make_shared<StreamSocketTransport>();
}

}  // namespace llama
}  // namespace comm
