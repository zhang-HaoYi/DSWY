/**
 * @file http_exception.cpp
 * @brief HTTP 异常体系实现
 */

#include "network/core/http_exception.hpp"

namespace network::http {

http_exception::http_exception(const std::string& message, int error_code)
    : network::network_exception("HTTP: " + message, error_code) {}

http_connect_timeout::http_connect_timeout(const std::string& host, uint16_t port)
    : http_exception("Connection timeout to " + host + ":" + std::to_string(port), 1) {}

http_read_timeout::http_read_timeout(uint32_t timeout_ms)
    : http_exception("Read timeout after " + std::to_string(timeout_ms) + "ms", 2) {}

http_write_timeout::http_write_timeout(uint32_t timeout_ms)
    : http_exception("Write timeout after " + std::to_string(timeout_ms) + "ms", 3) {}

http_tls_error::http_tls_error(const std::string& detail)
    : http_exception("TLS/SSL error: " + detail, 4) {}

http_redirect_limit_exceeded::http_redirect_limit_exceeded(uint32_t limit, const std::string& last_url)
    : http_exception("Redirect limit (" + std::to_string(limit) + ") exceeded. Last URL: " + last_url, 5) {}

http_protocol_error::http_protocol_error(const std::string& detail)
    : http_exception("Protocol error: " + detail, 6) {}

http_connection_failed::http_connection_failed(const std::string& host, uint16_t port, const std::string& detail)
    : http_exception("Connection failed to " + host + ":" + std::to_string(port) + " - " + detail, 7) {}

}
