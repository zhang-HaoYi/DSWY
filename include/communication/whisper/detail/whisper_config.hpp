#pragma once

/**
 * @file whisper_config.hpp
 * @brief Whisper 运行时路径发现
 */

#include <string>

namespace whisper::detail {

class whisper_config {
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
