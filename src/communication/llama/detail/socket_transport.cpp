/**
 * @file socket_transport.cpp
 * @brief 内置最小 HTTP/1.1 客户端传输实现
 * @details 面向本机 llama-server 的小 JSON 报文：每次请求独立建连
 *          （Connection: close），连接/发送/读取共享一个总超时 deadline；
 *          收齐判定与报文解析复用 detail/http_codec。不依赖 httplib、
 *          不依赖 network 模块，目标在 httplib 缺失时同样可构建可测。
 *          服务未监听时 loopback 连接立即被拒（connection_failed），
 *          就绪轮询把它当作「尚未就绪」重试。
 */

#include "communication/llama/detail/http_codec.hpp"
#include "communication/llama/llama_transport.hpp"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>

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
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace comm::llama {
namespace {

#ifdef _WIN32
using socket_handle = SOCKET;
constexpr socket_handle kInvalidSocketHandle = INVALID_SOCKET;
int last_socket_error() { return WSAGetLastError(); }
std::string socket_error_text(int code) { return "winsock 错误码 " + std::to_string(code); }
void close_socket(socket_handle fd) {
    if (fd != kInvalidSocketHandle) closesocket(fd);
}
bool is_connect_in_progress(int code) { return code == WSAEWOULDBLOCK || code == WSAEINPROGRESS; }
bool is_would_block(int code) { return code == WSAEWOULDBLOCK || code == WSAETIMEDOUT; }
#else
using socket_handle = int;
constexpr socket_handle kInvalidSocketHandle = -1;
int last_socket_error() { return errno; }
std::string socket_error_text(int code) { return std::strerror(code); }
void close_socket(socket_handle fd) {
    if (fd >= 0) ::close(fd);
}
bool is_connect_in_progress(int code) { return code == EINPROGRESS || code == EWOULDBLOCK; }
bool is_would_block(int code) { return code == EAGAIN || code == EWOULDBLOCK || code == EINTR; }
#endif

using deadline_clock = std::chrono::steady_clock;

/// Winsock 只需初始化一次（进程内）
bool ensure_socket_layer() {
#ifdef _WIN32
    static const bool ready = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ready;
#else
    return true;
#endif
}

/// RAII 关闭套接字
struct SocketGuard {
    socket_handle fd = kInvalidSocketHandle;
    SocketGuard() = default;
    SocketGuard(const SocketGuard&) = delete;
    SocketGuard& operator=(const SocketGuard&) = delete;
    ~SocketGuard() { close_socket(fd); }
};

/// 收/发超时（毫秒），每次读写前按剩余时间重设
bool set_socket_timeouts(socket_handle fd, int timeout_ms) {
    if (timeout_ms < 1) timeout_ms = 1;
#ifdef _WIN32
    const DWORD ms = static_cast<DWORD>(timeout_ms);
    return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms),
                      sizeof(ms)) == 0 &&
           setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ms),
                      sizeof(ms)) == 0;
#else
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 &&
           setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
#endif
}

int remaining_ms(const deadline_clock::time_point& deadline) {
    const auto remain = std::chrono::duration_cast<std::chrono::milliseconds>(
                            deadline - deadline_clock::now())
                            .count();
    if (remain <= 0) return 0;
    if (remain > 24 * 60 * 60 * 1000LL) return 24 * 60 * 60 * 1000;
    return static_cast<int>(remain);
}

/// 恢复阻塞模式
bool restore_blocking(socket_handle fd) {
#ifdef _WIN32
    u_long mode = 0;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
    const int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) == 0;
#endif
}

/// 非阻塞 connect + select 等可写 + SO_ERROR 复查
llama_result<void> connect_one(socket_handle fd, const addrinfo* addr,
                               const deadline_clock::time_point& deadline) {
#ifdef _WIN32
    u_long mode = 1;
    if (ioctlsocket(fd, FIONBIO, &mode) != 0) {
        return llama_result<void>::failure(LlamaError::request_failed,
                                           "设置非阻塞模式失败：" +
                                               socket_error_text(last_socket_error()));
    }
#else
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
        return llama_result<void>::failure(LlamaError::request_failed,
                                           "设置非阻塞模式失败：" +
                                               socket_error_text(last_socket_error()));
    }
#endif

    // Windows 的 connect 第三参是 int，POSIX 是 socklen_t：统一按 int 传（长度恒在 int 内）
    int rc = ::connect(fd, addr->ai_addr, static_cast<int>(addr->ai_addrlen));
    if (rc == 0) {
        restore_blocking(fd);
        return llama_result<void>::success();
    }
    const int connect_error = last_socket_error();
    if (!is_connect_in_progress(connect_error)) {
        return llama_result<void>::failure(
            LlamaError::connection_failed, "连接被拒：" + socket_error_text(connect_error));
    }

    const int wait_ms = remaining_ms(deadline);
    if (wait_ms <= 0) {
        return llama_result<void>::failure(LlamaError::timeout, "连接超时（deadline 已过）");
    }
    // Windows 对非阻塞 connect 失败（连接被拒）可能只点亮读集合、成功点亮写集合，
    // POSIX 则以写/异常集合为准：三个集合都挂上，避免失败被误判为超时。
    fd_set read_set;
    fd_set write_set;
    fd_set error_set;
    FD_ZERO(&read_set);
    FD_ZERO(&write_set);
    FD_ZERO(&error_set);
    FD_SET(fd, &read_set);
    FD_SET(fd, &write_set);
    FD_SET(fd, &error_set);
    timeval tv{};
    tv.tv_sec = wait_ms / 1000;
    tv.tv_usec = (wait_ms % 1000) * 1000;
#ifdef _WIN32
    const int nfds = 0;
#else
    const int nfds = static_cast<int>(fd) + 1;
#endif
    rc = select(nfds, &read_set, &write_set, &error_set, &tv);
    if (rc == 0) {
        // 等待窗口内三集合均无信号：连接没能建立。回环被拒时 Windows 可能把 RST
        // 早于 select 到达而静默消化（SO_ERROR/getpeername 此时也不可信），因此
        // 这里直接按连接失败上报；对本模块（本机 llama-server）语义正确。
        return llama_result<void>::failure(
            LlamaError::connection_failed, "连接未建立（等待对端应答超时）");
    }
    if (rc < 0) {
        return llama_result<void>::failure(
            LlamaError::connection_failed, "连接等待失败：" + socket_error_text(last_socket_error()));
    }
    int so_error = 0;
#ifdef _WIN32
    int len = sizeof(so_error);
#else
    socklen_t len = sizeof(so_error);
#endif
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len) != 0 ||
        so_error != 0) {
        const int code = (so_error != 0) ? so_error : last_socket_error();
        return llama_result<void>::failure(
            LlamaError::connection_failed, "连接失败：" + socket_error_text(code));
    }
    // SO_ERROR 为 0 也可能是 Windows 对被拒连接的歧义信号：用 getpeername 复核确实已连接
    sockaddr_storage peer{};
#ifdef _WIN32
    int peer_len = sizeof(peer);
#else
    socklen_t peer_len = sizeof(peer);
#endif
    if (getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &peer_len) != 0) {
        return llama_result<void>::failure(
            LlamaError::connection_failed,
            "连接未建立：" + socket_error_text(last_socket_error()));
    }
    restore_blocking(fd);
    return llama_result<void>::success();
}

/// 发送全部字节（共享 deadline）
llama_result<void> send_all(socket_handle fd, const std::string& bytes,
                            const deadline_clock::time_point& deadline) {
    std::size_t sent = 0;
    while (sent < bytes.size()) {
        const int wait_ms = remaining_ms(deadline);
        if (wait_ms <= 0) {
            return llama_result<void>::failure(LlamaError::timeout, "发送超时");
        }
        set_socket_timeouts(fd, wait_ms);
#ifdef _WIN32
        const int length = static_cast<int>(bytes.size() - sent);
        const char* data = bytes.data() + sent;
        const int rc = ::send(fd, data, length, 0);
#else
        const std::size_t length = bytes.size() - sent;
        const char* data = bytes.data() + sent;
        const ssize_t rc = ::send(fd, data, length, 0);
#endif
        if (rc > 0) {
            sent += static_cast<std::size_t>(rc);
            continue;
        }
        const int code = last_socket_error();
        if (is_would_block(code)) continue;
        return llama_result<void>::failure(LlamaError::request_failed,
                                           "发送失败：" + socket_error_text(code));
    }
    return llama_result<void>::success();
}

/// 读到收齐或对端关闭，随后解析
llama_result<HttpResponse> read_and_parse(socket_handle fd,
                                          const deadline_clock::time_point& deadline) {
    std::string buffer;
    char chunk[4096];
    bool eof = false;
    for (;;) {
        bool complete = false;
        if (!detail::response_bytes_complete(buffer, complete)) {
            return llama_result<HttpResponse>::failure(LlamaError::parse_error,
                                                       "响应字节流非法（状态行/头部不可解析）");
        }
        if (complete) break;

        const int wait_ms = remaining_ms(deadline);
        if (wait_ms <= 0) {
            return llama_result<HttpResponse>::failure(LlamaError::timeout, "读取超时");
        }
        set_socket_timeouts(fd, wait_ms);
        const int rc = ::recv(fd, chunk, static_cast<int>(sizeof(chunk)), 0);
        if (rc > 0) {
            buffer.append(chunk, static_cast<std::size_t>(rc));
            continue;
        }
        if (rc == 0) {
            eof = true;
            break;
        }
        const int code = last_socket_error();
        if (is_would_block(code)) {
            if (remaining_ms(deadline) <= 0) {
                return llama_result<HttpResponse>::failure(LlamaError::timeout, "读取超时");
            }
            continue;
        }
        return llama_result<HttpResponse>::failure(LlamaError::request_failed,
                                                   "接收失败：" + socket_error_text(code));
    }

    if (buffer.empty()) {
        return llama_result<HttpResponse>::failure(LlamaError::request_failed, "空响应");
    }
    if (eof) {
        if (buffer.find("\r\n\r\n") == std::string::npos) {
            return llama_result<HttpResponse>::failure(LlamaError::request_failed,
                                                       "连接在响应头完成前关闭");
        }
        // 无 Content-Length / chunked 的响应以 EOF 定界（体即余下全部字节）；
        // 声明了长度却提前关闭则按响应不完整拒绝。
        auto parsed = detail::parse_response(buffer);
        if (parsed.ok()) return parsed;
        return llama_result<HttpResponse>::failure(
            LlamaError::request_failed, "连接提前关闭，响应不完整：" + parsed.message());
    }
    return detail::parse_response(buffer);
}

/// 校验请求参数（传输层入口的统一防线）
llama_result<void> validate_request(const HttpRequest& request) {
    if (!ensure_socket_layer()) {
        return llama_result<void>::failure(LlamaError::internal_error, "套接字层初始化失败");
    }
    if (request.host.empty()) {
        return llama_result<void>::failure(LlamaError::invalid_argument, "目标主机为空");
    }
    if (request.port == 0) {
        return llama_result<void>::failure(LlamaError::invalid_argument, "目标端口为 0");
    }
    if (request.method.empty() ||
        request.method.find_first_of("\r\n ") != std::string::npos) {
        return llama_result<void>::failure(LlamaError::invalid_argument, "HTTP 方法非法");
    }
    if (request.path.empty() || request.path[0] != '/') {
        return llama_result<void>::failure(LlamaError::invalid_argument,
                                           "请求路径必须以 / 开头");
    }
    if (request.path.find_first_of("\r\n") != std::string::npos) {
        return llama_result<void>::failure(LlamaError::invalid_argument, "请求路径含换行");
    }
    if (request.timeout_ms <= 0) {
        return llama_result<void>::failure(LlamaError::invalid_argument, "timeout_ms 必须为正");
    }
    return llama_result<void>::success();
}

/// 默认传输实现：每请求一连接
class SocketTransport : public HttpTransport {
public:
    llama_result<HttpResponse> send(const HttpRequest& request) override {
        auto valid = validate_request(request);
        if (!valid.ok()) {
            return llama_result<HttpResponse>::failure(valid.error(), valid.message());
        }

        const auto deadline =
            deadline_clock::now() + std::chrono::milliseconds(request.timeout_ms);

        char port_text[16];
        std::snprintf(port_text, sizeof(port_text), "%u", static_cast<unsigned>(request.port));
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* addresses = nullptr;
        const int resolve_rc = getaddrinfo(request.host.c_str(), port_text, &hints, &addresses);
        if (resolve_rc != 0) {
#ifdef _WIN32
            return llama_result<HttpResponse>::failure(
                LlamaError::connection_failed,
                "无法解析主机 " + request.host + "：" + std::to_string(resolve_rc));
#else
            return llama_result<HttpResponse>::failure(
                LlamaError::connection_failed,
                "无法解析主机 " + request.host + "：" + std::string(gai_strerror(resolve_rc)));
#endif
        }

        llama_result<HttpResponse> outcome =
            llama_result<HttpResponse>::failure(LlamaError::connection_failed,
                                                "无可用地址");
        for (addrinfo* addr = addresses; addr != nullptr; addr = addr->ai_next) {
            SocketGuard guard;
            guard.fd = ::socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
            if (guard.fd == kInvalidSocketHandle) {
                outcome = llama_result<HttpResponse>::failure(
                    LlamaError::request_failed, "创建套接字失败：" +
                                                    socket_error_text(last_socket_error()));
                continue;
            }
            auto connected = connect_one(guard.fd, addr, deadline);
            if (!connected.ok()) {
                outcome = llama_result<HttpResponse>::failure(connected.error(),
                                                              connected.message());
                if (connected.error() == LlamaError::timeout) break;  // deadline 已尽，换地址无意义
                continue;
            }

            const std::string bytes = detail::build_request_bytes(request);
            auto sent = send_all(guard.fd, bytes, deadline);
            if (!sent.ok()) {
                outcome =
                    llama_result<HttpResponse>::failure(sent.error(), sent.message());
                break;
            }
            outcome = read_and_parse(guard.fd, deadline);
            break;  // 建连成功即以该连接结果为准
        }
        freeaddrinfo(addresses);
        return outcome;
    }
};

} // namespace

std::shared_ptr<HttpTransport> make_socket_transport() {
    return std::make_shared<SocketTransport>();
}

} // namespace comm::llama
