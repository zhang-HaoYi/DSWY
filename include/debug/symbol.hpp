#pragma once

#include "../config.hpp"

#include <string>
#include <cstddef>

namespace debug {

/// 符号信息：函数名、源文件名、行号
struct symbol_info {
    std::string function_name;
    std::string file_name;
    unsigned    line = 0;
};

/// 解析地址到符号信息（文件 + 行号 + 函数名）
/// @return true 解析成功, false 解析失败
DSWY_API bool resolve_symbol(void* address, symbol_info& info);

} // namespace debug
