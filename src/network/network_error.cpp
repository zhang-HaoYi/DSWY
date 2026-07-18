#include "network/network_error.hpp"

namespace network {

network_exception::network_exception(const std::string& message, int error_code)
    : std::runtime_error(message), error_code_(error_code) {}

int network_exception::error_code() const {
    return error_code_;
}

socket_exception::socket_exception(const std::string& operation, int error_code)
    : network_exception(operation + " failed: " + translate_error_message(error_code), error_code) {}

std::string socket_exception::translate_error_message(int error_code) {
    return "error code " + std::to_string(error_code);
}

connection_refused_exception::connection_refused_exception()
    : network_exception("Connection refused", 10061) {}

connection_timeout_exception::connection_timeout_exception()
    : network_exception("Connection timed out", 10060) {}

connection_reset_exception::connection_reset_exception()
    : network_exception("Connection reset by peer", 10054) {}

would_block_exception::would_block_exception()
    : network_exception("Operation would block", 10035) {}

invalid_socket_exception::invalid_socket_exception()
    : network_exception("Invalid socket", 0) {}

}
