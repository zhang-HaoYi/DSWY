#pragma once

/**
 * @file whisper_wrapper.hpp
 * @brief Whisper 语音识别主 API
 */

#include "whisper_types.hpp"
#include "../../config.hpp"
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

class MYLIB_API whisper_wrapper {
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
