#include "network/socket.hpp"
#include "network/platform.hpp"
#include <cstring>

namespace network {

socket::socket(protocol_type protocol, const socket_config& config)
    : protocol_(protocol)
    , config_(config)
    , state_(socket_state::closed)
    , owns_handle_(false) {
    handle_ = SOCKET_INVALID;
}

socket::~socket() {
    if (owns_handle_ && handle_ != SOCKET_INVALID) {
        platform::detail::close_socket(handle_);
    }
}

socket::socket(socket&& other) noexcept
    : handle_(other.handle_)
    , protocol_(other.protocol_)
    , config_(other.config_)
    , state_(other.state_)
    , owns_handle_(other.owns_handle_)
    , on_error_(std::move(other.on_error_))
    , on_close_(std::move(other.on_close_)) {
    other.handle_ = SOCKET_INVALID;
    other.owns_handle_ = false;
    other.state_ = socket_state::closed;
}

socket& socket::operator=(socket&& other) noexcept {
    if (this != &other) {
        if (owns_handle_ && handle_ != SOCKET_INVALID) {
            platform::detail::close_socket(handle_);
        }
        handle_ = other.handle_;
        protocol_ = other.protocol_;
        config_ = other.config_;
        state_ = other.state_;
        owns_handle_ = other.owns_handle_;
        on_error_ = std::move(other.on_error_);
        on_close_ = std::move(other.on_close_);
        other.handle_ = SOCKET_INVALID;
        other.owns_handle_ = false;
        other.state_ = socket_state::closed;
    }
    return *this;
}

platform_result<void> socket::open() {
    if (state_ != socket_state::closed) {
        return platform_result<void>::failure(platform_error::unknown_error, "Socket already opened");
    }

    int domain = AF_INET;
    int type = (protocol_ == protocol_type::tcp) ? SOCK_STREAM : SOCK_DGRAM;
    int protocol = (protocol_ == protocol_type::tcp) ? IPPROTO_TCP : IPPROTO_UDP;

    auto create_result = platform::detail::create_socket(domain, type, protocol);
    if (!create_result.ok()) {
        state_ = socket_state::error;
        return platform_result<void>::failure(create_result.error(), create_result.error_string());
    }
    handle_ = create_result.value();

    owns_handle_ = true;
    state_ = socket_state::opened;

    if (config_.reuse_address) {
        platform::detail::set_reuse_address(handle_, true);
    }
    if (config_.reuse_port) {
        platform::detail::set_reuse_port(handle_, true);
    }
    if (config_.keep_alive) {
        platform::detail::set_keep_alive(handle_, true);
    }
    const uint32_t effective_send_timeout = config_.send_timeout_ms > 0 ? config_.send_timeout_ms : config_.timeout_ms;
    const uint32_t effective_recv_timeout = config_.recv_timeout_ms > 0 ? config_.recv_timeout_ms : config_.timeout_ms;
    if (effective_send_timeout > 0) {
        platform::detail::set_send_timeout(handle_, effective_send_timeout);
    }
    if (effective_recv_timeout > 0) {
        platform::detail::set_recv_timeout(handle_, effective_recv_timeout);
    }
    if (config_.send_buffer_size > 0) {
        platform::detail::set_send_buffer_size(handle_, config_.send_buffer_size);
    }
    if (config_.recv_buffer_size > 0) {
        platform::detail::set_recv_buffer_size(handle_, config_.recv_buffer_size);
    }

    print(MES::_log, "<Socket> Socket opened successfully, protocol: " +
          std::string(protocol_ == protocol_type::tcp ? "TCP" : "UDP"));
    return platform_result<void>::success();
}

platform_result<void> socket::close() {
    if (state_ == socket_state::closed) {
        return platform_result<void>::success();
    }

    if (handle_ != SOCKET_INVALID) {
        platform::detail::shutdown_socket(handle_);
        auto result = platform::detail::close_socket(handle_);
        handle_ = SOCKET_INVALID;
        owns_handle_ = false;
        state_ = socket_state::closed;
        print(MES::_log, "<Socket> Socket closed");
        handle_close();
        return result;
    }

    state_ = socket_state::closed;
    return platform_result<void>::success();
}

socket_state socket::get_state() const {
    return state_;
}

int socket::send(const uint8_t* data, size_t length) const {
    if (state_ != socket_state::connected && state_ != socket_state::opened) {
        return -1;
    }
    if (handle_ == SOCKET_INVALID) {
        return -1;
    }

    int result = platform::detail::send_socket(handle_, reinterpret_cast<const char*>(data), length);
    if (result < 0) {
        return -1;
    }
    return result;
}

int socket::receive(uint8_t* buffer, size_t buffer_size) const {
    if (state_ != socket_state::connected && state_ != socket_state::opened && state_ != socket_state::listening) {
        return -1;
    }
    if (handle_ == SOCKET_INVALID) {
        return -1;
    }

    int result = platform::detail::receive_socket(handle_, reinterpret_cast<char*>(buffer), buffer_size);
    if (result < 0) {
        return -1;
    }
    return result;
}

platform_result<void> socket::bind(const address& addr) {
    if (state_ == socket_state::closed) {
        auto open_result = open();
        if (!open_result.ok()) {
            return open_result;
        }
    }

    struct sockaddr_in sock_addr;
    std::memset(&sock_addr, 0, sizeof(sock_addr));
    sock_addr.sin_family = AF_INET;
    sock_addr.sin_port = htons(addr.port);
    sock_addr.sin_addr.s_addr = htonl(addr.to_uint32());

    char addr_str[32];
    snprintf(addr_str, sizeof(addr_str), "%u.%u.%u.%u:%u",
             addr.octet[0], addr.octet[1], addr.octet[2], addr.octet[3], addr.port);
    print(MES::_log, "<Socket> Attempting to bind to " + std::string(addr_str));

    auto result = platform::detail::bind_socket(handle_, &sock_addr, sizeof(sock_addr));
    if (!result.ok()) {
        state_ = socket_state::error;
        print(MES::_err, "<Socket> Bind failed: " + result.error_string() + " (code=" + std::to_string(static_cast<int>(result.error())) + ")");
        handle_error("bind failed: " + result.error_string());
        return result;
    }

    if (config_.non_blocking) {
        auto nb_result = platform::detail::set_non_blocking(handle_, true);
        if (!nb_result.ok()) {
            print(MES::_war, "<Socket> Failed to set non-blocking mode: " + nb_result.error_string());
        }
    }

    print(MES::_log, "<Socket> Socket bound to " + addr.to_string());
    return platform_result<void>::success();
}

platform_result<void> socket::set_config(const socket_config& config) {
    config_ = config;

    if (handle_ == SOCKET_INVALID) {
        return platform_result<void>::success();
    }

    if (config.non_blocking) {
        platform::detail::set_non_blocking(handle_, true);
    }
    if (config.keep_alive) {
        platform::detail::set_keep_alive(handle_, true);
    }
    const uint32_t effective_send_timeout = config.send_timeout_ms > 0 ? config.send_timeout_ms : config.timeout_ms;
    const uint32_t effective_recv_timeout = config.recv_timeout_ms > 0 ? config.recv_timeout_ms : config.timeout_ms;
    if (effective_send_timeout > 0) {
        platform::detail::set_send_timeout(handle_, effective_send_timeout);
    }
    if (effective_recv_timeout > 0) {
        platform::detail::set_recv_timeout(handle_, effective_recv_timeout);
    }
    if (config.send_buffer_size > 0) {
        platform::detail::set_send_buffer_size(handle_, config.send_buffer_size);
    }
    if (config.recv_buffer_size > 0) {
        platform::detail::set_recv_buffer_size(handle_, config.recv_buffer_size);
    }

    return platform_result<void>::success();
}

handle_type socket::get_handle() const {
    return handle_;
}

protocol_type socket::get_protocol() const {
    return protocol_;
}

const socket_config& socket::get_config() const {
    return config_;
}

bool socket::is_open() const {
    return state_ != socket_state::closed && handle_ != SOCKET_INVALID;
}

bool socket::is_connected() const {
    return state_ == socket_state::connected;
}

void socket::set_on_error(std::function<void(const std::string&)> callback) {
    on_error_ = std::move(callback);
}

void socket::set_on_close(std::function<void()> callback) {
    on_close_ = std::move(callback);
}

void socket::set_state(socket_state state) {
    state_ = state;
}

void socket::set_owns_handle(bool owns) {
    owns_handle_ = owns;
}

void socket::set_non_blocking(bool non_blocking) {
    config_.non_blocking = non_blocking;
    if (handle_ != SOCKET_INVALID) {
        platform::detail::set_non_blocking(handle_, non_blocking);
    }
}

void socket::handle_error(const std::string& context) {
    if (on_error_) {
        on_error_(context);
    }
}

void socket::handle_close() {
    if (on_close_) {
        on_close_();
    }
}

platform_result<void> send_data(const socket& sock, const uint8_t* data, size_t length) {
    int sent = sock.send(data, length);
    if (sent < 0) {
        return platform::detail::get_last_error();
    }
    return platform_result<void>::success();
}

platform_result<void> receive_data(const socket& sock, uint8_t* buffer, size_t buffer_size, size_t& bytes_received) {
    int received = sock.receive(buffer, buffer_size);
    if (received < 0) {
        bytes_received = 0;
        return platform::detail::get_last_error();
    }
    bytes_received = static_cast<size_t>(received);
    return platform_result<void>::success();
}

platform_result<void> send_to(const socket& sock, const address& dest, const uint8_t* data, size_t length) {
    if (sock.get_protocol() != protocol_type::udp) {
        return platform_result<void>::failure(platform_error::operation_not_supported, "send_to is only supported for UDP sockets");
    }

    struct sockaddr_in sock_addr;
    std::memset(&sock_addr, 0, sizeof(sock_addr));
    sock_addr.sin_family = AF_INET;
    sock_addr.sin_port = htons(dest.port);
    sock_addr.sin_addr.s_addr = htonl(dest.to_uint32());

    int sent = platform::detail::send_to_socket(sock.get_handle(), &sock_addr, sizeof(sock_addr),
        reinterpret_cast<const char*>(data), length);
    if (sent < 0) {
        return platform::detail::get_last_error();
    }
    return platform_result<void>::success();
}

platform_result<void> receive_from(const socket& sock, address& sender, uint8_t* buffer, size_t buffer_size, size_t& bytes_received) {
    if (sock.get_protocol() != protocol_type::udp) {
        return platform_result<void>::failure(platform_error::operation_not_supported, "receive_from is only supported for UDP sockets");
    }

    struct sockaddr_in sender_addr;
    std::memset(&sender_addr, 0, sizeof(sender_addr));
    size_t addr_len = sizeof(sender_addr);

    int received = platform::detail::receive_from_socket(sock.get_handle(), &sender_addr, &addr_len,
        reinterpret_cast<char*>(buffer), buffer_size);
    if (received < 0) {
        bytes_received = 0;
        return platform::detail::get_last_error();
    }

    sender = ipv4_address(ntohl(sender_addr.sin_addr.s_addr), ntohs(sender_addr.sin_port));
    bytes_received = static_cast<size_t>(received);
    return platform_result<void>::success();
}

}
