#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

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
 * @file whisper_wrapper.hpp
 * @brief Whisper 语音识别主 API
 */

#include "whisper_types.hpp"
#include "../communication_error.hpp"
#include <string>
#include <vector>
#include <memory>
#include <thread/task_token.hpp>

namespace whisper {

/**
 * @brief Whisper 模块统一返回值别名
 */
template<typename T>
using whisper_result_t = comm::comm_result<T>;

class DSWY_API whisper_wrapper {
public:
    whisper_wrapper();
    ~whisper_wrapper();

    whisper_wrapper(const whisper_wrapper&) = delete;
    whisper_wrapper& operator=(const whisper_wrapper&) = delete;

    whisper_result transcribe(
        const std::string& audio_path,
        const whisper_options& opts = {});

    thread::task_token<whisper_result> transcribe_async(
        const std::string& audio_path,
        const whisper_options& opts = {});

    static std::vector<model_entry> list_models();
    static whisper_result_t<void> download_model(const std::string& model_name);
    static bool is_model_downloaded(const std::string& model_name);
    static std::string model_path(const std::string& model_name);

    static bool is_available();
    static std::string runtime_path();
    static std::string temp_dir();
    static std::string models_dir();

private:
    struct impl;
    std::unique_ptr<impl> pimpl_;
};

} // namespace whisper
