#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================

#include "../dswy/result.hpp"

namespace CV {

enum class cv_error {
    success = 0,
    empty_input,
    invalid_param,
    gpu_failure,
    device_not_found,
    io_failure,
    not_initialized,
    already_initialized,
    platform_unsupported,
};

inline const char* cv_error_message(cv_error e) {
    switch (e) {
        case cv_error::empty_input: return "空输入";
        case cv_error::invalid_param: return "无效参数";
        case cv_error::gpu_failure: return "GPU操作失败";
        case cv_error::device_not_found: return "设备未找到";
        case cv_error::io_failure: return "IO操作失败";
        case cv_error::not_initialized: return "未初始化";
        case cv_error::already_initialized: return "已初始化";
        case cv_error::platform_unsupported: return "平台不支持";
        default: return "未知错误";
    }
}

} // namespace CV
