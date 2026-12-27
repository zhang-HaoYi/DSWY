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
 * @file whisper_config.hpp
 * @brief Whisper 运行时路径发现
 */

#include <string>

namespace whisper::detail {

class DSWY_API whisper_config {
public:
    static std::string exe_dir();
    static std::string worker_path();
    static std::string models_dir();
    static std::string temp_dir();

    static bool        is_available();
    static std::string version();
    static std::string resolve_worker();
    static std::string resolve_model(const std::string& name);

private:
    static std::string s_exe_dir_cache;
};

} // namespace whisper::detail
