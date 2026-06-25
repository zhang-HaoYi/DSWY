/**
 * @file http_types.cpp
 * @brief HTTP 基础类型实现
 */

#include "network/core/http_types.hpp"
#include <unordered_map>

namespace network::http {

const char* method_to_string(method m) {
    switch (m) {
        case method::get:     return "GET";
        case method::post:    return "POST";
        case method::put:     return "PUT";
        case method::del:     return "DELETE";
        case method::head:    return "HEAD";
        case method::options: return "OPTIONS";
        case method::patch:   return "PATCH";
        default:              return "UNKNOWN";
    }
}

method string_to_method(const std::string& str) {
    static const std::unordered_map<std::string, method, std::hash<std::string>, std::equal_to<>> table = {
        {"GET",     method::get},
        {"POST",    method::post},
        {"PUT",     method::put},
        {"DELETE",  method::del},
        {"HEAD",    method::head},
        {"OPTIONS", method::options},
        {"PATCH",   method::patch}
    };
    auto it = table.find(str);
    return it != table.end() ? it->second : method::get;
}

const char* version_to_string(version v) {
    switch (v) {
        case version::http_1_0: return "HTTP/1.0";
        case version::http_1_1: return "HTTP/1.1";
        case version::http_2_0: return "HTTP/2.0";
        default:                return "HTTP/1.1";
    }
}

status_class get_status_class(int status_code) {
    if (status_code < 100) return status_class::informational;
    if (status_code < 200) return status_class::informational;
    if (status_code < 300) return status_class::success;
    if (status_code < 400) return status_class::redirection;
    if (status_code < 500) return status_class::client_error;
    return status_class::server_error;
}

const char* default_reason_phrase(int status_code) {
    switch (status_code) {
        case 100: return "Continue";
        case 101: return "Switching Protocols";
        case 200: return "OK";
        case 201: return "Created";
        case 202: return "Accepted";
        case 204: return "No Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 307: return "Temporary Redirect";
        case 308: return "Permanent Redirect";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 413: return "Payload Too Large";
        case 429: return "Too Many Requests";
        case 500: return "Internal Server Error";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        default:  return "";
    }
}

}
