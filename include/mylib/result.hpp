// mylib/result.hpp - 旧路径兼容转发头
//
// 规范正文已迁至 include/dswy/result.hpp（dswy::error_code、dswy::result 等）。
// 本头仅保留旧路径兼容：既有 #include "mylib/result.hpp"、
// #include <mylib/result.hpp> 以及相对路径形式（如 ../mylib/result.hpp、
// ../../mylib/result.hpp、../../../mylib/result.hpp）均继续可解析。
// 采用相对路径转发，不依赖 include 根是否位于头文件搜索路径中。
// 旧名 mylib::result 等别名由规范头的别名区提供，语义与规范名逐位一致。

#pragma once

#include "../dswy/result.hpp"
