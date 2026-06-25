/**
 * @file http_response.cpp
 * @brief HTTP 响应模型实现
 */

#include "network/core/http_response.hpp"
#include <algorithm>

namespace network::http {

bool response::is_success() const {
    return status_code >= 200 && status_code < 300;
}

bool response::is_redirect() const {
    return status_code >= 300 && status_code < 400;
}

bool response::is_client_error() const {
    return status_code >= 400 && status_code < 500;
}

bool response::is_server_error() const {
    return status_code >= 500 && status_code < 600;
}

std::optional<std::string> response::location() const {
    auto it = headers.find("Location");
    if (it != headers.end()) {
        return it->second;
    }
    it = headers.find("location");
    if (it != headers.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::string response::content_type() const {
    auto it = headers.find("Content-Type");
    if (it != headers.end()) {
        return it->second;
    }
    it = headers.find("content-type");
    if (it != headers.end()) {
        return it->second;
    }
    return "";
}

int64_t response::content_length() const {
    auto it = headers.find("Content-Length");
    if (it == headers.end()) {
        it = headers.find("content-length");
    }
    if (it != headers.end()) {
        try {
            return std::stoll(it->second);
        } catch (...) {
            return -1;
        }
    }
    return -1;
}

std::string response::get_header(const std::string& key) const {
    auto it = headers.find(key);
    return it != headers.end() ? it->second : "";
}

bool response::has_header(const std::string& key) const {
    return headers.find(key) != headers.end();
}

bool response::should_close() const {
    auto conn = get_header("Connection");
    std::transform(conn.begin(), conn.end(), conn.begin(), ::tolower);
    return conn == "close";
}

bool response::is_chunked() const {
    auto te = get_header("Transfer-Encoding");
    std::transform(te.begin(), te.end(), te.begin(), ::tolower);
    return te == "chunked";
}

}
