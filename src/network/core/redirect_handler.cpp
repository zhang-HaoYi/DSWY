/**
 * @file redirect_handler.cpp
 * @brief HTTP 重定向处理器实现
 */

#include "network/core/redirect_handler.hpp"

namespace network::http {

redirect_handler::redirect_handler(uint32_t max_redirects)
    : max_redirects_(max_redirects) {}

bool redirect_handler::should_follow(const response& resp) const {
    if (max_redirects_ == 0) return false;
    if (count_ >= max_redirects_) return false;
    return resp.is_redirect() && resp.location().has_value();
}

void redirect_handler::record(const response& resp, const std::string& next_url) {
    redirect_entry entry;
    entry.status_code = resp.status_code;
    entry.location = next_url;
    entry.headers = resp.headers;
    chain_.push_back(std::move(entry));
    ++count_;
}

request redirect_handler::build_redirect_request(const request& original, const response& resp) const {
    request req = original;
    auto loc = resp.location();
    if (loc.has_value()) {
        req.set_url(loc.value());
    }

    // 对于 301/302，某些客户端会将 POST 改为 GET
    if (resp.status_code == 301 || resp.status_code == 302) {
        if (req.method_ == method::post) {
            req.set_method(method::get);
            req.body.clear();
            req.body_binary.clear();
            req.body_type_ = body_type::none;
            req.headers.erase("Content-Length");
            req.headers.erase("Content-Type");
        }
    }

    return req;
}

const std::vector<redirect_entry>& redirect_handler::chain() const {
    return chain_;
}

uint32_t redirect_handler::count() const {
    return count_;
}

bool redirect_handler::is_limit_reached() const {
    return max_redirects_ > 0 && count_ >= max_redirects_;
}

void redirect_handler::reset() {
    count_ = 0;
    chain_.clear();
}

uint32_t redirect_handler::max_redirects() const {
    return max_redirects_;
}

void redirect_handler::set_max_redirects(uint32_t max) {
    max_redirects_ = max;
}

}
