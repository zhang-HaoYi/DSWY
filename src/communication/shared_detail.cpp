/**
 * @file shared_detail.cpp
 * @brief communication 模块公共工具函数实现
 */

#include "communication/shared_detail.hpp"
#include "message/print.hpp"

#include <cstdlib>
#include <sstream>

namespace comm::detail {

char get_path_separator() {
#ifdef _WIN32
    return ';';
#else
    return ':';
#endif
}

bool is_executable_exists(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
}

[[noreturn]] void throw_error(const std::string& message) {
    print(MES::_err, message);
    throw std::runtime_error(message);
}

std::string base64_encode(const std::string& data) {
    static const char* chars = 
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    
    std::string result;
    result.reserve(((data.size() + 2) / 3) * 4);
    
    size_t i = 0;
    while (i < data.size()) {
        uint32_t octet_a = i < data.size() ? static_cast<unsigned char>(data[i++]) : 0;
        uint32_t octet_b = i < data.size() ? static_cast<unsigned char>(data[i++]) : 0;
        uint32_t octet_c = i < data.size() ? static_cast<unsigned char>(data[i++]) : 0;
        
        uint32_t triple = (octet_a << 16) | (octet_b << 8) | octet_c;
        
        result += chars[(triple >> 18) & 0x3F];
        result += chars[(triple >> 12) & 0x3F];
        result += chars[(triple >> 6) & 0x3F];
        result += chars[triple & 0x3F];
    }
    
    size_t mod = data.size() % 3;
    if (mod == 1) {
        result[result.size() - 1] = '=';
        result[result.size() - 2] = '=';
    } else if (mod == 2) {
        result[result.size() - 1] = '=';
    }
    
    return result;
}

} // namespace comm::detail
