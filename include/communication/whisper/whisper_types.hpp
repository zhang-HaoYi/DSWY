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
 * @file whisper_types.hpp
 * @brief Whisper 语音识别类型定义
 */

#include <string>
#include <vector>

namespace whisper {

struct whisper_options {
    std::string model            = "base";
    std::string language         = "";
    std::string task             = "transcribe";
    std::string output_format    = "json";
    float       temperature      = 0.0f;
    bool        verbose          = false;
    bool        enable_segments  = false;
};

struct whisper_segment {
    double      start_sec;
    double      end_sec;
    std::string text;
};

struct whisper_result {
    bool        success            = false;
    std::string full_text;
    std::string language;
    double      audio_duration_sec = 0.0;
    double      processing_time_ms = 0.0;
    std::vector<whisper_segment> segments;
    std::string raw_json;
    std::string output_path;
    std::string error_msg;
};

struct model_entry {
    std::string name;
    bool        exists_local;
    std::string path;
};

} // namespace whisper
