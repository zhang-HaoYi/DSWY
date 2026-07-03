#pragma once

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

class whisper_worker {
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
