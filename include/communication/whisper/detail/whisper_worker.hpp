#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


/**
 * @file whisper_worker.hpp
 * @brief whisper_worker.exe 子进程封装
 */

#include <string>
#include <functional>

namespace whisper::detail {

struct worker_result {
    bool        success = false;
    std::string output;
    std::string error;
    int         exit_code = 0;
};

class DSWY_API whisper_worker {
public:
    using OutputCallback = std::function<void(const std::string&)>;

    static worker_result exec(
        const std::string& worker_path,
        const std::vector<std::string>& args,
        int timeout_sec = 300,
        OutputCallback output_cb = nullptr);

    static worker_result exec_command(
        const std::string& command,
        int timeout_sec = 300,
        OutputCallback output_cb = nullptr);
};

} // namespace whisper::detail
