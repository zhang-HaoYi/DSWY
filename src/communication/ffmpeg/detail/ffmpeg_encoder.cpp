/**
 * @file ffmpeg_encoder.cpp
 * @brief FFmpeg 编码器参数构建与执行实现
 */

#include "communication/ffmpeg/detail/ffmpeg_encoder.hpp"
#include "communication/ffmpeg/detail/ffmpeg_path_manager.hpp"
#include "communication/ffmpeg/detail/ffmpeg_probe.hpp"
#include "communication/shared_detail.hpp"
#include "message/print.hpp"

#include <sstream>
#include <iomanip>
#include <regex>
#include <thread>
#include <chrono>
#include <cstdio>
#include <array>
#include <algorithm>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>
    #include <sys/wait.h>
    #include <signal.h>
#endif

namespace ffmpeg::detail {

// ==================== 参数构建 ====================

std::vector<std::string> encoder::build_base_args(
    const std::string& input, const std::string& output,
    const std::map<std::string, std::string>& options) {
    std::vector<std::string> args;

    // 输入文件
    args.push_back("-i");
    args.push_back(path_manager::escape_path(input));

    // 额外选项
    for (const auto& [key, value] : options) {
        if (key == "codec:v" || key == "codec:a" || key == "codec:s") {
            args.push_back("-c:" + key.substr(7));
            if (!value.empty()) args.push_back(value);
        } else if (key == "preset") {
            args.push_back("-preset");
            args.push_back(value);
        } else if (key == "crf") {
            args.push_back("-crf");
            args.push_back(value);
        } else if (key == "bitrate:v") {
            args.push_back("-b:v");
            args.push_back(value);
        } else if (key == "bitrate:a") {
            args.push_back("-b:a");
            args.push_back(value);
        } else if (key == "pixel_format" || key == "pix_fmt") {
            args.push_back("-pix_fmt");
            args.push_back(value);
        } else if (key == "frame_rate" || key == "fps") {
            args.push_back("-r");
            args.push_back(value);
        } else if (key == "aspect") {
            args.push_back("-aspect");
            args.push_back(value);
        } else if (key == "format" || key == "f") {
            args.push_back("-f");
            args.push_back(value);
        } else if (key == "map") {
            args.push_back("-map");
            args.push_back(value);
        } else {
            args.push_back("-" + key);
            if (!value.empty()) args.push_back(value);
        }
    }

    // 输出文件
    args.push_back("-y");
    args.push_back(path_manager::escape_path(output));

    return args;
}

std::vector<std::string> encoder::build_convert_args(
    const std::string& input, const std::string& output,
    const std::map<std::string, std::string>& options) {
    return build_base_args(input, output, options);
}

std::vector<std::string> encoder::build_extract_audio_args(
    const std::string& input, const std::string& output,
    const std::map<std::string, std::string>& options) {
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(path_manager::escape_path(input));
    args.push_back("-vn");

    for (const auto& [key, value] : options) {
        if (key == "codec:a" || key == "codec") {
            args.push_back("-c:a");
            args.push_back(value.empty() ? "copy" : value);
        } else if (key == "bitrate:a" || key == "bitrate") {
            args.push_back("-b:a");
            args.push_back(value);
        } else if (key == "sample_rate" || key == "ar") {
            args.push_back("-ar");
            args.push_back(value);
        } else if (key == "channels" || key == "ac") {
            args.push_back("-ac");
            args.push_back(value);
        } else {
            args.push_back("-" + key);
            if (!value.empty()) args.push_back(value);
        }
    }

    args.push_back("-y");
    args.push_back(path_manager::escape_path(output));
    return args;
}

std::vector<std::string> encoder::build_compress_args(
    const std::string& input, const std::string& output,
    const std::map<std::string, std::string>& options) {
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(path_manager::escape_path(input));

    // 默认压缩参数
    args.push_back("-c:v");
    auto it = options.find("codec:v");
    if (it != options.end() && !it->second.empty()) {
        args.push_back(it->second);
    } else {
        args.push_back("libx264");
    }

    args.push_back("-crf");
    it = options.find("crf");
    if (it != options.end() && !it->second.empty()) {
        args.push_back(it->second);
    } else {
        args.push_back("28");
    }

    args.push_back("-preset");
    it = options.find("preset");
    if (it != options.end() && !it->second.empty()) {
        args.push_back(it->second);
    } else {
        args.push_back("medium");
    }

    // 其他选项
    for (const auto& [key, value] : options) {
        if (key == "codec:v" || key == "crf" || key == "preset") continue;
        args.push_back("-" + key);
        if (!value.empty()) args.push_back(value);
    }

    args.push_back("-y");
    args.push_back(path_manager::escape_path(output));
    return args;
}

std::vector<std::string> encoder::build_trim_args(
    const std::string& input, const std::string& output,
    double start_time, double duration,
    const std::map<std::string, std::string>& options) {
    std::vector<std::string> args;

    // 使用 -ss 在输入前（快速定位）
    args.push_back("-ss");
    args.push_back(std::to_string(start_time));

    // 如果设置了时长，添加 -t 参数
    if (duration > 0) {
        args.push_back("-t");
        args.push_back(std::to_string(duration));
    }

    args.push_back("-i");
    args.push_back(path_manager::escape_path(input));

    // 复制编码（保持原始质量）
    args.push_back("-c");
    args.push_back("copy");

    for (const auto& [key, value] : options) {
        if (key == "codec" || key == "codec:v" || key == "codec:a") {
            args.push_back("-c:" + key.substr(7));
            if (!value.empty()) args.push_back(value);
        } else {
            args.push_back("-" + key);
            if (!value.empty()) args.push_back(value);
        }
    }

    args.push_back("-y");
    args.push_back(path_manager::escape_path(output));
    return args;
}

std::vector<std::string> encoder::build_scale_args(
    const std::string& input, const std::string& output,
    int width, int height,
    const std::map<std::string, std::string>& options) {
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(path_manager::escape_path(input));
    args.push_back("-vf");

    std::string scale_filter = "scale=";
    if (width > 0) scale_filter += std::to_string(width);
    if (height > 0) {
        scale_filter += ":" + std::to_string(height);
    } else if (width > 0) {
        scale_filter += ":-1";
    }

    for (const auto& [key, value] : options) {
        if (key == "codec:v") {
            args.push_back("-c:v");
            args.push_back(value);
        } else if (key == "codec:a") {
            args.push_back("-c:a");
            args.push_back(value);
        } else if (key == "preset") {
            args.push_back("-preset");
            args.push_back(value);
        } else {
            args.push_back("-" + key);
            if (!value.empty()) args.push_back(value);
        }
    }

    args.push_back(scale_filter);
    args.push_back("-y");
    args.push_back(path_manager::escape_path(output));
    return args;
}

std::vector<std::string> encoder::build_screenshot_args(
    const std::string& input, const std::string& output,
    double time_stamp,
    const std::map<std::string, std::string>& options) {
    std::vector<std::string> args;
    args.push_back("-ss");
    args.push_back(std::to_string(time_stamp));
    args.push_back("-i");
    args.push_back(path_manager::escape_path(input));
    args.push_back("-vframes");
    args.push_back("1");

    for (const auto& [key, value] : options) {
        if (key == "quality" || key == "q:v") {
            args.push_back("-q:v");
            args.push_back(value);
        } else if (key == "pixel_format" || key == "pix_fmt") {
            args.push_back("-pix_fmt");
            args.push_back(value);
        } else {
            args.push_back("-" + key);
            if (!value.empty()) args.push_back(value);
        }
    }

    args.push_back("-y");
    args.push_back(path_manager::escape_path(output));
    return args;
}

std::vector<std::string> encoder::build_merge_args(
    const std::string& video_input, const std::string& audio_input,
    const std::string& output,
    const std::map<std::string, std::string>& options) {
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(path_manager::escape_path(video_input));
    args.push_back("-i");
    args.push_back(path_manager::escape_path(audio_input));

    // 默认：使用视频流的视频和第二个输入的音频
    args.push_back("-c:v");
    args.push_back("copy");

    for (const auto& [key, value] : options) {
        if (key == "codec:v") {
            args.push_back("-c:v");
            args.push_back(value);
        } else if (key == "codec:a") {
            args.push_back("-c:a");
            args.push_back(value.empty() ? "aac" : value);
        } else if (key == "bitrate:a") {
            args.push_back("-b:a");
            args.push_back(value);
        } else {
            args.push_back("-" + key);
            if (!value.empty()) args.push_back(value);
        }
    }

    if (options.find("codec:a") == options.end()) {
        args.push_back("-c:a");
        args.push_back("aac");
    }

    args.push_back("-shortest");
    args.push_back("-y");
    args.push_back(path_manager::escape_path(output));
    return args;
}

// ==================== 解析工具 ====================

double encoder::parse_time(const std::string& time_str) {
    // 格式: HH:MM:SS.mmm 或 HH:MM:SS,mmm
    std::regex time_regex(R"((\d+):(\d+):(\d+)[.,](\d+))");
    std::smatch match;

    if (std::regex_search(time_str, match, time_regex)) {
        double hours = std::stod(match[1]);
        double minutes = std::stod(match[2]);
        double seconds = std::stod(match[3]);
        double milliseconds = std::stod(match[4]);

        // 假设毫秒部分有3位数字
        if (match[4].length() <= 3) {
            milliseconds /= std::pow(10, match[4].length());
        }

        return hours * 3600 + minutes * 60 + seconds + milliseconds;
    }

    // 尝试纯秒数格式
    try {
        return std::stod(time_str);
    } catch (...) {
        return 0.0;
    }
}

std::optional<ProgressInfo> encoder::parse_progress(
    const std::string& line, double total_duration) {
    if (line.find("frame=") == std::string::npos &&
        line.find("time=") == std::string::npos) {
        return std::nullopt;
    }

    ProgressInfo info;

    // 提取帧号
    std::regex frame_regex(R"(frame=\s*(\d+))");
    std::smatch match;
    if (std::regex_search(line, match, frame_regex)) {
        info.frame = match[1];
    }

    // 提取时间
    std::regex time_regex(R"(time=\s*([\d:.]+))");
    if (std::regex_search(line, match, time_regex)) {
        info.time = match[1];
        info.processed_duration = parse_time(match[1]);
    }

    // 提取速度
    std::regex speed_regex(R"(speed=\s*([\d.]+)x)");
    if (std::regex_search(line, match, speed_regex)) {
        info.speed = std::stod(match[1]);
    }

    // 提取码率
    std::regex bitrate_regex(R"(bitrate=\s*([\d.]+)\s*kbits/s)");
    if (std::regex_search(line, match, bitrate_regex)) {
        info.bitrate = match[1];
    }

    // 计算百分比
    if (total_duration > 0 && info.processed_duration > 0) {
        info.percent = static_cast<int>(info.processed_duration / total_duration * 100);
        info.percent = std::min(100, std::max(0, info.percent));
    }

    return info;
}

} // namespace ffmpeg::detail
