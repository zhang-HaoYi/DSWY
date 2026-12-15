/**
 * @file tcp_client.cpp
 * @brief TCP 客户端实现
 * 
 * 提供 TCP 客户端功能：
 * - 连接/断开服务器
 * - 数据发送和接收
 * - 超时接收控制
 * - 连接状态回调
 */

#include "network/tcp_client.hpp"
#include "network/platform.hpp"
#include "network/network.hpp"
#include "communication/shell.hpp"
#include <cstring>
#include <thread>
#include <chrono>

// DNS 解析
#if NETWORK_PLATFORM_WINDOWS
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <arpa/inet.h>
#endif

namespace network {

/**
 * @brief 默认构造函数
 */
tcp_client::tcp_client() : socket(protocol_type::tcp, socket_config{false, false, false, false, 0, 0, 0}) {
    print(MES::_log, "<TCP_Client> TCP client created");
}

/**
 * @brief 使用指定套接字配置构造客户端
 * @param config 套接字配置，超时字段在 connect 触发 open 时生效
 */
tcp_client::tcp_client(const socket_config& config) : socket(protocol_type::tcp, config) {
    print(MES::_log, "<TCP_Client> TCP client created with config");
}

/**
 * @brief 从现有套接字构造客户端
 * @param existing_socket 已存在的套接字句柄
 * @param remote_address 远程地址
 */
tcp_client::tcp_client(handle_type existing_socket, const address& remote_address)
    : socket(protocol_type::tcp), remote_address_(remote_address) {
    handle_ = existing_socket;
    set_owns_handle(true);
    set_state(socket_state::connected);
    print(MES::_log, "<TCP_Client> TCP client attached to " + remote_address.to_string());
}

/**
 * @brief 析构函数：自动断开连接
 */
tcp_client::~tcp_client() {
    disconnect();
}

/**
 * @brief 移动构造函数
 */
tcp_client::tcp_client(tcp_client&& other) noexcept
    : socket(std::move(other))
    , remote_address_(other.remote_address_)
    , on_connected_(std::move(other.on_connected_))
    , on_disconnected_(std::move(other.on_disconnected_)) {
    other.remote_address_ = address();
}

/**
 * @brief 移动赋值运算符
 */
tcp_client& tcp_client::operator=(tcp_client&& other) noexcept {
    if (this != &other) {
        disconnect();
        socket::operator=(std::move(other));
        remote_address_ = other.remote_address_;
        on_connected_ = std::move(other.on_connected_);
        on_disconnected_ = std::move(other.on_disconnected_);
        other.remote_address_ = address();
    }
    return *this;
}

/**
 * @brief 连接到服务器
 * @param host 主机地址
 * @param port 端口号
 * @return 连接结果
 */
platform_result<void> tcp_client::connect(const std::string& host, uint16_t port) {
    // 防御：确保 Winsock 已初始化，否则 getaddrinfo 会报 10093（被误认为 DNS 故障）
    if (!network_init::is_initialized()) {
        print(MES::_war, "<TCP_Client> 网络子系统未初始化，自动执行 network::init()");
        if (!init()) {
            print(MES::_err, "<TCP_Client> 网络子系统初始化失败，无法连接");
            return platform_result<void>::failure(platform_error::unknown_error,
                "network init failed: " + host);
        }
    }

    // 解析主机名：如果是 "localhost"，转换为 127.0.0.1
    std::string resolved_host = host;
    if (host == "localhost" || host == "LOCALHOST") {
        resolved_host = "127.0.0.1";
        print(MES::_log, "<TCP_Client> Resolved localhost to 127.0.0.1");
    }

    // 检查是否是 IP 地址格式（包含三个点）
    bool is_ip_address = false;
    size_t dot_count = 0;
    for (char c : resolved_host) {
        if (c == '.') ++dot_count;
    }
    is_ip_address = (dot_count == 3);

    if (is_ip_address) {
        // 直接使用 IP 地址
        ipv4_address addr(resolved_host, port);
        return connect(addr);
    }

    // 域名解析：使用 getaddrinfo（带重试机制）
    struct addrinfo hints, *result, *rp;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;        // IPv4
    hints.ai_socktype = SOCK_STREAM;  // TCP

    std::string port_str = std::to_string(port);
    int ret = -1;
    const int max_retries = 3;

    for (int attempt = 1; attempt <= max_retries; ++attempt) {
        ret = getaddrinfo(resolved_host.c_str(), port_str.c_str(), &hints, &result);

        if (ret == 0) {
            // DNS解析成功
            break;
        }

        // DNS解析失败，准备重试（打印实际错误码，便于区分真 DNS 故障与 Winsock 未初始化等问题）
        print(MES::_war, "<TCP_Client> DNS解析失败 (尝试 " + std::to_string(attempt) +
              "/" + std::to_string(max_retries) + "): " + resolved_host +
              " (getaddrinfo ret=" + std::to_string(ret) +
#if NETWORK_PLATFORM_WINDOWS
              ", WSAGetLastError=" + std::to_string(WSAGetLastError()) +
#endif
              ")");

        if (attempt < max_retries) {
            // 递增等待时间：第1次等500ms，第2次等1000ms
            int wait_ms = attempt * 500;
            print(MES::_log, "<TCP_Client> 等待 " + std::to_string(wait_ms) + "ms 后重试...");
            std::this_thread::sleep_for(std::chrono::milliseconds(wait_ms));
        } else {
            // 最后一次尝试：先清理DNS缓存
            print(MES::_log, "<TCP_Client> 执行 ipconfig /flushdns 清理DNS缓存");
            try {
                comm::shell("ipconfig /flushdns");
                // 等待2秒让DNS缓存清理生效
                std::this_thread::sleep_for(std::chrono::seconds(2));
            } catch (const std::exception& e) {
                print(MES::_war, "<TCP_Client> DNS缓存清理失败: " + std::string(e.what()));
            }

            // 最后一次DNS解析尝试
            ret = getaddrinfo(resolved_host.c_str(), port_str.c_str(), &hints, &result);
        }
    }

    if (ret != 0) {
        print(MES::_err, "<TCP_Client> DNS resolution failed for " + resolved_host +
              " (已重试 " + std::to_string(max_retries) +
              " 次, getaddrinfo ret=" + std::to_string(ret) +
#if NETWORK_PLATFORM_WINDOWS
              ", WSAGetLastError=" + std::to_string(WSAGetLastError()) +
#endif
              ")");
        return platform_result<void>::failure(platform_error::unknown_error,
            "DNS resolution failed: " + resolved_host);
    }

    // 遍历解析结果，尝试连接
    platform_result<void> last_error;
    for (rp = result; rp != nullptr; rp = rp->ai_next) {
        if (rp->ai_family != AF_INET) continue;

        struct sockaddr_in* addr_in = reinterpret_cast<struct sockaddr_in*>(rp->ai_addr);
        ipv4_address addr(
            static_cast<uint8_t>((ntohl(addr_in->sin_addr.s_addr) >> 24) & 0xFF),
            static_cast<uint8_t>((ntohl(addr_in->sin_addr.s_addr) >> 16) & 0xFF),
            static_cast<uint8_t>((ntohl(addr_in->sin_addr.s_addr) >> 8) & 0xFF),
            static_cast<uint8_t>(ntohl(addr_in->sin_addr.s_addr) & 0xFF),
            port
        );

        print(MES::_log, "<TCP_Client> Resolved " + resolved_host + " to " + addr.to_string());
        last_error = connect(addr);
        if (last_error.ok()) {
            freeaddrinfo(result);
            return last_error;
        }
    }

    freeaddrinfo(result);
    return last_error;
}

/**
 * @brief 连接到服务器
 * @param addr 服务器地址
 * @return 连接结果
 */
platform_result<void> tcp_client::connect(const address& addr) {
    // 检查当前状态
    if (get_state() == socket_state::connected) {
        return platform_result<void>::failure(platform_error::unknown_error, "Already connected");
    }

    // 打开套接字（如果已关闭）
    if (get_state() == socket_state::closed) {
        auto open_result = open();
        if (!open_result.ok()) {
            return open_result;
        }
    }

    // 构建地址结构
    struct sockaddr_in sock_addr;
    std::memset(&sock_addr, 0, sizeof(sock_addr));
    sock_addr.sin_family = AF_INET;
    sock_addr.sin_port = htons(addr.port);
    sock_addr.sin_addr.s_addr = htonl(addr.to_uint32());

    print(MES::_log, "<TCP_Client> 地址构造: sin_family=" + std::to_string(sock_addr.sin_family) +
          " sin_port=" + std::to_string(ntohs(sock_addr.sin_port)) +
          " sin_addr.s_addr=0x" + std::to_string(ntohl(sock_addr.sin_addr.s_addr)));

    print(MES::_log, "<TCP_Client> handle=" + std::to_string(get_handle()) +
          " target=" + std::to_string(addr.octet[0]) + "." +
          std::to_string(addr.octet[1]) + "." +
          std::to_string(addr.octet[2]) + "." +
          std::to_string(addr.octet[3]) + ":" + std::to_string(addr.port));

    // 发起阻塞式连接（不设置超时）
    auto connect_result = platform::detail::connect_socket(get_handle(), &sock_addr, sizeof(sock_addr));

    print(MES::_log, "<TCP_Client> connect_result.success=" + std::to_string(connect_result.ok()) +
          " error_code=" + std::to_string(static_cast<int>(connect_result.error())));

    if (!connect_result.ok()) {
        set_state(socket_state::error);
        print(MES::_err, "<TCP_Client> Connection failed: " + connect_result.error_string());
        return connect_result;
    }

    set_state(socket_state::connected);
    remote_address_ = addr;
    print(MES::_log, "<TCP_Client> Connected to " + addr.to_string());

    if (on_connected_) {
        on_connected_();
    }

    return platform_result<void>::success();
}

/**
 * @brief 断开连接
 * @return 断开结果
 */
platform_result<void> tcp_client::disconnect() {
    if (get_state() != socket_state::connected && get_state() != socket_state::error) {
        return platform_result<void>::success();
    }

    // 触发断开回调
    if (on_disconnected_) {
        on_disconnected_();
    }

    auto result = close();
    remote_address_ = address();
    print(MES::_log, "<TCP_Client> Disconnected");
    return result;
}

/**
 * @brief 发送数据
 * @param data 数据指针
 * @param length 数据长度
 * @return 发送结果
 */
platform_result<void> tcp_client::send_data(const uint8_t* data, size_t length) {
    if (get_state() != socket_state::connected) {
        return platform_result<void>::failure(platform_error::unknown_error, "Not connected");
    }

    int sent = platform::detail::send_socket(get_handle(), reinterpret_cast<const char*>(data), length);
    if (sent < 0) {
        return platform::detail::get_last_error();
    }

    return platform_result<void>::success();
}

/**
 * @brief 接收数据
 * @param buffer 接收缓冲区
 * @param buffer_size 缓冲区大小
 * @param bytes_received 实际接收字节数
 * @return 接收结果
 */
platform_result<void> tcp_client::receive_data(uint8_t* buffer, size_t buffer_size, size_t& bytes_received) const {
    if (get_state() != socket_state::connected) {
        bytes_received = 0;
        return platform_result<void>::failure(platform_error::unknown_error, "Not connected");
    }

    int received = platform::detail::receive_socket(get_handle(), reinterpret_cast<char*>(buffer), buffer_size);
    if (received < 0) {
        bytes_received = 0;
        auto error_result = platform::detail::get_last_error();
        const uint32_t effective_recv_timeout = config_.recv_timeout_ms > 0 ? config_.recv_timeout_ms : config_.timeout_ms;
        // Windows 下 WSAETIMEDOUT 已映射为 connection_timeout；Linux 下配置了接收超时时 EAGAIN 需显式改判
        if (error_result.error() == platform_error::connection_timeout ||
            (effective_recv_timeout > 0 && error_result.error() == platform_error::would_block)) {
            return platform_result<void>::failure(
                platform_error::connection_timeout,
                "接收数据超时: " + std::to_string(effective_recv_timeout) + "ms");
        }
        return error_result;
    }

    bytes_received = static_cast<size_t>(received);
    return platform_result<void>::success();
}

/**
 * @brief 接收指定大小的数据（支持超时）
 * @param buffer 接收缓冲区
 * @param buffer_size 期望接收的字节数
 * @param bytes_received 实际接收字节数
 * @param timeout_ms 超时时间（毫秒）
 * @return 接收结果
 */
platform_result<void> tcp_client::receive_all(uint8_t* buffer, size_t buffer_size, size_t& bytes_received, uint32_t timeout_ms) const {
    if (get_state() != socket_state::connected) {
        bytes_received = 0;
        return platform_result<void>::failure(platform_error::unknown_error, "Not connected");
    }

    size_t total_received = 0;
    auto start_time = std::chrono::steady_clock::now();

    // 循环接收直到达到指定大小或超时
    while (total_received < buffer_size) {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time).count();
        if (timeout_ms > 0 && elapsed > timeout_ms) {
            bytes_received = total_received;
            return platform_result<void>::failure(platform_error::connection_timeout, "Receive timeout");
        }

        int received = platform::detail::receive_socket(get_handle(),
            reinterpret_cast<char*>(buffer) + total_received,
            buffer_size - total_received);

        if (received < 0) {
            bytes_received = total_received;
            return platform::detail::get_last_error();
        }

        // 对端关闭连接
        if (received == 0) {
            bytes_received = total_received;
            return platform_result<void>::success();
        }

        total_received += static_cast<size_t>(received);
    }

    bytes_received = total_received;
    return platform_result<void>::success();
}

/**
 * @brief 检查是否已连接
 * @return 已连接返回 true
 */
bool tcp_client::is_connected() const {
    return get_state() == socket_state::connected;
}

/**
 * @brief 获取远程地址
 * @return 远程地址引用
 */
const address& tcp_client::get_remote_address() const {
    return remote_address_;
}

/**
 * @brief 设置连接成功回调
 * @param callback 回调函数
 */
void tcp_client::set_on_connected(std::function<void()> callback) {
    on_connected_ = std::move(callback);
}

/**
 * @brief 设置断开连接回调
 * @param callback 回调函数
 */
void tcp_client::set_on_disconnected(std::function<void()> callback) {
    on_disconnected_ = std::move(callback);
}

}
