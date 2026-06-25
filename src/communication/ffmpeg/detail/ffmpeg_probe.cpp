/**
 * @file ffmpeg_probe.cpp
 * @brief FFmpeg 媒体文件探测实现
 */

#include "communication/ffmpeg/detail/ffmpeg_probe.hpp"
#include "communication/ffmpeg/detail/ffmpeg_path_manager.hpp"
#include "communication/shared_detail.hpp"
#include "message/print.hpp"

#include <nlohmann/json.hpp>
#include <array>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace ffmpeg::detail {

// ==================== MediaInfo ====================

std::optional<StreamInfo> MediaInfo::get_video_stream() const {
    for (const auto& stream : streams) {
        if (stream.codec_type == "video") return stream;
    }
    return std::nullopt;
}

std::optional<StreamInfo> MediaInfo::get_audio_stream() const {
    for (const auto& stream : streams) {
        if (stream.codec_type == "audio") return stream;
    }
    return std::nullopt;
}

bool MediaInfo::has_video() const {
    return get_video_stream().has_value();
}

bool MediaInfo::has_audio() const {
    return get_audio_stream().has_value();
}

// ==================== probe ====================

std::string probe::execute_ffprobe(const std::string& ffprobe_path,
                                    const std::vector<std::string>& args) {
    std::string cmd = "\"" + ffprobe_path + "\"";
    for (const auto& arg : args) {
        cmd += " " + arg;
    }
    cmd += " 2>&1";

    std::string result;
    std::array<char, 8192> buffer;

#ifdef _WIN32
    FILE* pipe = _popen(cmd.c_str(), "r");
#else
    FILE* pipe = popen(cmd.c_str(), "r");
#endif
    if (!pipe) {
        comm::detail::throw_error("无法启动 ffprobe 进程");
    }

    while (fgets(buffer.data(), buffer.size(), pipe) != nullptr) {
        result += buffer.data();
    }

#ifdef _WIN32
    int exit_code = _pclose(pipe);
#else
    int exit_code = pclose(pipe);
#endif
    if (exit_code != 0) {
        comm::detail::throw_error("ffprobe 执行失败，退出码: " + std::to_string(exit_code) +
                           "\n输出: " + result);
    }

    return result;
}

MediaInfo probe::parse_ffprobe_output(const std::string& json_output,
                                       const std::string& file_path) {
    MediaInfo info;
    info.file_path = file_path;

    try {
        auto json = nlohmann::json::parse(json_output);

        // 解析格式信息
        if (json.contains("format")) {
            const auto& fmt = json["format"];
            if (fmt.contains("format_name") && fmt["format_name"].is_string())
                info.format_name = fmt["format_name"].get<std::string>();
            if (fmt.contains("format_long_name") && fmt["format_long_name"].is_string())
                info.format_long_name = fmt["format_long_name"].get<std::string>();
            if (fmt.contains("duration") && fmt["duration"].is_string())
                info.duration = std::stod(fmt["duration"].get<std::string>());
            if (fmt.contains("size") && fmt["size"].is_string())
                info.file_size = std::stoll(fmt["size"].get<std::string>());
            if (fmt.contains("bit_rate") && fmt["bit_rate"].is_string())
                info.bitrate = std::stoll(fmt["bit_rate"].get<std::string>());
        }

        // 解析流信息
        if (json.contains("streams") && json["streams"].is_array()) {
            for (const auto& s : json["streams"]) {
                StreamInfo stream;
                if (s.contains("index") && s["index"].is_number())
                    stream.index = s["index"].get<int>();
                if (s.contains("codec_type") && s["codec_type"].is_string())
                    stream.codec_type = s["codec_type"].get<std::string>();
                if (s.contains("codec_name") && s["codec_name"].is_string())
                    stream.codec_name = s["codec_name"].get<std::string>();
                if (s.contains("codec_long_name") && s["codec_long_name"].is_string())
                    stream.codec_long_name = s["codec_long_name"].get<std::string>();
                if (s.contains("profile") && s["profile"].is_string())
                    stream.profile = s["profile"].get<std::string>();
                if (s.contains("bit_rate") && s["bit_rate"].is_string())
                    stream.bitrate = std::stoll(s["bit_rate"].get<std::string>());
                if (s.contains("pix_fmt") && s["pix_fmt"].is_string())
                    stream.pixel_format = s["pix_fmt"].get<std::string>();
                if (s.contains("width") && s["width"].is_number())
                    stream.width = s["width"].get<int>();
                if (s.contains("height") && s["height"].is_number())
                    stream.height = s["height"].get<int>();
                if (s.contains("sample_fmt") && s["sample_fmt"].is_string())
                    stream.sample_fmt = s["sample_fmt"].get<std::string>();
                if (s.contains("sample_rate") && s["sample_rate"].is_string())
                    stream.sample_rate = std::stoi(s["sample_rate"].get<std::string>());
                if (s.contains("channels") && s["channels"].is_number())
                    stream.channels = s["channels"].get<int>();
                if (s.contains("channel_layout") && s["channel_layout"].is_string())
                    stream.channel_layout = s["channel_layout"].get<std::string>();
                if (s.contains("duration") && s["duration"].is_string())
                    stream.duration = std::stod(s["duration"].get<std::string>());

                info.streams.push_back(stream);
            }
        }

    } catch (const nlohmann::json::exception& e) {
        comm::detail::throw_error("解析 ffprobe 输出失败: " + std::string(e.what()) +
                           "\n原始输出: " + json_output.substr(0, 500));
    }

    return info;
}

MediaInfo probe::get_media_info(const std::string& ffprobe_path,
                                 const std::string& file_path) {
    print(MES::_log, "探测媒体文件: " + file_path);

    std::vector<std::string> args = {
        "-v", "quiet",
        "-print_format", "json",
        "-show_format",
        "-show_streams",
        path_manager::escape_path(file_path)
    };

    std::string output = execute_ffprobe(ffprobe_path, args);
    return parse_ffprobe_output(output, file_path);
}

double probe::get_duration(const std::string& ffprobe_path,
                            const std::string& file_path) {
    try {
        auto info = get_media_info(ffprobe_path, file_path);
        return info.duration;
    } catch (const std::exception& e) {
        print(MES::_war, "获取时长失败: " + std::string(e.what()));
        return 0.0;
    }
}

bool probe::is_video_file(const std::string& ffprobe_path,
                           const std::string& file_path) {
    try {
        auto info = get_media_info(ffprobe_path, file_path);
        return info.has_video();
    } catch (...) {
        return false;
    }
}

bool probe::is_audio_file(const std::string& ffprobe_path,
                           const std::string& file_path) {
    try {
        auto info = get_media_info(ffprobe_path, file_path);
        return !info.has_video() && info.has_audio();
    } catch (...) {
        return false;
    }
}

} // namespace ffmpeg::detail
