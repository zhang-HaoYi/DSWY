#pragma once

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
