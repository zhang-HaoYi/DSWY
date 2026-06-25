/**
 * @file auth_handler.cpp
 * @brief HTTP 鉴权处理器实现
 */

#include "network/core/auth_handler.hpp"
#include <sstream>

namespace network::http {

// ========== basic_auth ==========

basic_auth::basic_auth(const std::string& username, const std::string& password)
    : username_(username), password_(password) {}

void basic_auth::apply(request& req) const {
    std::string credentials = username_ + ":" + password_;
    req.headers["Authorization"] = "Basic " + base64_encode(credentials);
}

auth_type basic_auth::type() const {
    return auth_type::basic;
}

std::unique_ptr<auth_handler> basic_auth::clone() const {
    return std::make_unique<basic_auth>(username_, password_);
}

std::string basic_auth::base64_encode(const std::string& input) {
    static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::string output;
    output.reserve(((input.size() + 2) / 3) * 4);

    unsigned int val = 0;
    int valb = -6;
    for (unsigned char c : input) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) {
            output.push_back(table[(val >> valb) & 0x3F]);
            valb -= 6;
        }
    }
    if (valb > -6) output.push_back(table[((val << 8) >> (valb + 8)) & 0x3F]);
    while (output.size() % 4) output.push_back('=');
    return output;
}

// ========== bearer_auth ==========

bearer_auth::bearer_auth(const std::string& token)
    : token_(token) {}

void bearer_auth::apply(request& req) const {
    req.headers["Authorization"] = "Bearer " + token_;
}

auth_type bearer_auth::type() const {
    return auth_type::bearer;
}

std::unique_ptr<auth_handler> bearer_auth::clone() const {
    return std::make_unique<bearer_auth>(token_);
}

// ========== custom_auth ==========

custom_auth::custom_auth(apply_fn fn)
    : fn_(std::move(fn)) {}

void custom_auth::apply(request& req) const {
    if (fn_) {
        fn_(req);
    }
}

auth_type custom_auth::type() const {
    return auth_type::custom;
}

std::unique_ptr<auth_handler> custom_auth::clone() const {
    return std::make_unique<custom_auth>(fn_);
}

}
