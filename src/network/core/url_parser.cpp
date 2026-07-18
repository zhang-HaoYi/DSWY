/**
 * @file url_parser.cpp
 * @brief URL 解析器实现
 */

#include "network/core/url_parser.hpp"
#include <algorithm>
#include <sstream>
#include <cctype>
#include <iomanip>
#include <cstdint>

namespace network::http {

bool url::parse(const std::string& url_str) {
    scheme.clear();
    host.clear();
    port = 0;
    path.clear();
    query.clear();
    fragment.clear();
    user_info.clear();

    std::string s = url_str;

    // 解析 scheme
    auto scheme_end = s.find("://");
    if (scheme_end != std::string::npos) {
        scheme = s.substr(0, scheme_end);
        std::transform(scheme.begin(), scheme.end(), scheme.begin(), ::tolower);
        s = s.substr(scheme_end + 3);
    } else {
        scheme = "http";
    }

    // 解析 user_info
    auto at_pos = s.find('@');
    if (at_pos != std::string::npos) {
        user_info = s.substr(0, at_pos);
        s = s.substr(at_pos + 1);
    }

    // 解析 host 和 port
    // 处理 IPv6 地址 [::1]
    if (!s.empty() && s[0] == '[') {
        auto bracket_end = s.find(']');
        if (bracket_end == std::string::npos) return false;
        host = s.substr(1, bracket_end - 1);
        s = s.substr(bracket_end + 1);
        if (!s.empty() && s[0] == ':') {
            s = s.substr(1);
            auto port_str = s.substr(0, s.find_first_of("/?#"));
            port = static_cast<uint16_t>(std::stoi(port_str));
            s = s.substr(port_str.size());
        }
    } else {
        auto path_start = s.find_first_of("/?#");
        auto host_port = (path_start != std::string::npos) ? s.substr(0, path_start) : s;
        auto colon_pos = host_port.find(':');
        if (colon_pos != std::string::npos) {
            host = host_port.substr(0, colon_pos);
            port = static_cast<uint16_t>(std::stoi(host_port.substr(colon_pos + 1)));
        } else {
            host = host_port;
        }
        if (path_start != std::string::npos) {
            s = s.substr(path_start);
        } else {
            s.clear();
        }
    }

    if (host.empty()) return false;

    // 解析 path
    if (!s.empty() && s[0] == '/') {
        auto query_start = s.find('?');
        auto fragment_start = s.find('#');
        size_t end_pos = s.size();

        if (fragment_start != std::string::npos) {
            fragment = s.substr(fragment_start + 1);
            end_pos = fragment_start;
        }
        if (query_start != std::string::npos && query_start < end_pos) {
            query = s.substr(query_start + 1, end_pos - query_start - 1);
            end_pos = query_start;
        }
        path = s.substr(0, end_pos);
    } else if (!s.empty() && s[0] == '?') {
        auto fragment_start = s.find('#');
        if (fragment_start != std::string::npos) {
            fragment = s.substr(fragment_start + 1);
            query = s.substr(1, fragment_start - 1);
        } else {
            query = s.substr(1);
        }
        path = "/";
    } else if (!s.empty() && s[0] == '#') {
        fragment = s.substr(1);
        path = "/";
    } else {
        path = "/";
    }

    return true;
}

std::string url::to_string() const {
    std::ostringstream oss;
    if (!scheme.empty()) {
        oss << scheme << "://";
    }
    if (!user_info.empty()) {
        oss << user_info << "@";
    }
    oss << host;
    if (port != 0 && port != default_port()) {
        oss << ":" << port;
    }
    oss << path;
    if (!query.empty()) {
        oss << "?" << query;
    }
    if (!fragment.empty()) {
        oss << "#" << fragment;
    }
    return oss.str();
}

uint16_t url::default_port() const {
    if (scheme == "https") return 443;
    if (scheme == "http") return 80;
    return 0;
}

std::string url::host_with_port() const {
    if (port != 0 && port != default_port()) {
        return host + ":" + std::to_string(port);
    }
    return host;
}

bool url::is_https() const {
    return scheme == "https";
}

std::map<std::string, std::string, std::less<>> url::parse_query() const {
    std::map<std::string, std::string, std::less<>> params;
    if (query.empty()) return params;

    std::istringstream iss(query);
    std::string pair;
    while (std::getline(iss, pair, '&')) {
        auto eq = pair.find('=');
        if (eq != std::string::npos) {
            params[decode(pair.substr(0, eq))] = decode(pair.substr(eq + 1));
        } else if (!pair.empty()) {
            params[decode(pair)] = "";
        }
    }
    return params;
}

std::string url::encode(const std::string& str) {
    std::ostringstream oss;
    for (unsigned char c : str) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            oss << static_cast<char>(c);
        } else {
            oss << '%' << std::uppercase << std::hex << std::setw(2) << std::setfill('0')
                << static_cast<int>(c);
        }
    }
    return oss.str();
}

std::string url::decode(const std::string& str) {
    std::string result;
    result.reserve(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        if (str[i] == '%' && i + 2 < str.size()) {
            int value = 0;
            std::istringstream iss(str.substr(i + 1, 2));
            if (iss >> std::hex >> value) {
                result += static_cast<char>(value);
                i += 2;
            } else {
                result += str[i];
            }
        } else if (str[i] == '+') {
            result += ' ';
        } else {
            result += str[i];
        }
    }
    return result;
}

std::string url::build_query(const std::map<std::string, std::string>& params) {
    std::ostringstream oss;
    bool first = true;
    for (const auto& [key, value] : params) {
        if (!first) oss << "&";
        oss << encode(key) << "=" << encode(value);
        first = false;
    }
    return oss.str();
}

}
