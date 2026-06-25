/**
 * @file http_request.cpp
 * @brief HTTP 请求模型实现
 */

#include "network/core/http_request.hpp"
#include <sstream>

namespace network::http {

request& request::set_method(method m) {
    method_ = m;
    return *this;
}

request& request::set_url(const std::string& url_str) {
    url_ = url_str;
    url u;
    if (u.parse(url_str)) {
        host = u.host_with_port();
    }
    return *this;
}

request& request::set_query(const std::string& key, const std::string& value) {
    query_params[key] = value;
    return *this;
}

request& request::set_header(const std::string& key, const std::string& value) {
    headers[key] = value;
    return *this;
}

request& request::set_body(const std::string& content, const std::string& content_type) {
    body = content;
    body_type_ = body_type::text;
    if (headers.find("Content-Type") == headers.end()) {
        headers["Content-Type"] = content_type;
    }
    headers["Content-Length"] = std::to_string(body.size());
    return *this;
}

request& request::set_body(const uint8_t* data, size_t length, const std::string& content_type) {
    body_binary.assign(data, data + length);
    body_type_ = body_type::binary;
    if (headers.find("Content-Type") == headers.end()) {
        headers["Content-Type"] = content_type;
    }
    headers["Content-Length"] = std::to_string(length);
    return *this;
}

request& request::set_json(const std::string& json_str) {
    return set_body(json_str, mime::application_json);
}

request& request::set_form(const query_params_type& form_data) {
    body = build_query_string_for(form_data);
    body_type_ = body_type::form_urlencoded;
    headers["Content-Type"] = mime::application_form_urlencoded;
    headers["Content-Length"] = std::to_string(body.size());
    return *this;
}

std::string request::get_header(const std::string& key) const {
    auto it = headers.find(key);
    return it != headers.end() ? it->second : "";
}

bool request::has_header(const std::string& key) const {
    return headers.find(key) != headers.end();
}

std::string request::build_query_string() const {
    if (query_params.empty()) return "";
    std::ostringstream oss;
    bool first = true;
    for (const auto& [key, value] : query_params) {
        if (!first) oss << "&";
        oss << url::encode(key) << "=" << url::encode(value);
        first = false;
    }
    return oss.str();
}

std::string request::serialize_head() const {
    std::ostringstream oss;

    // 请求行
    url u;
    u.parse(url_);
    std::string path_with_query = u.path;
    if (!u.query.empty()) {
        if (query_params.empty()) {
            path_with_query += "?" + u.query;
        } else {
            path_with_query += "?" + u.query + "&" + build_query_string();
        }
    } else if (!query_params.empty()) {
        path_with_query += "?" + build_query_string();
    }

    oss << method_to_string(method_) << " " << path_with_query << " "
        << version_to_string(version_) << "\r\n";

    // Host 头
    if (!host.empty() && headers.find("Host") == headers.end()) {
        oss << "Host: " << host << "\r\n";
    }

    // 其他头部
    for (const auto& [key, value] : headers) {
        oss << key << ": " << value << "\r\n";
    }

    oss << "\r\n";
    return oss.str();
}

url request::parsed_url() const {
    url u;
    u.parse(url_);
    return u;
}

std::string request::build_query_string_for(const query_params_type& params) {
    std::ostringstream oss;
    bool first = true;
    for (const auto& [key, value] : params) {
        if (!first) oss << "&";
        oss << url::encode(key) << "=" << url::encode(value);
        first = false;
    }
    return oss.str();
}

}
