/**
 * @file ffmpeg_wrapper.cpp
 * @brief FFmpeg C++ 封装库实现
 */

#include "communication/ffmpeg/ffmpeg_wrapper.hpp"
#include "message/print.hpp"
#include "file/path.hpp"

#include <iostream>
#include <sstream>
#include <fstream>
#include <cstdlib>
#include <chrono>
#include <filesystem>
#include <algorithm>
#include <thread>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>
    #include <sys/types.h>
    #include <sys/wait.h>
    #include <signal.h>
#endif

namespace ffmpeg {

namespace detail {

char get_path_separator() {
#ifdef _WIN32
    return ';';
#else
    return ':';
#endif
}

bool is_executable_exists(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
}

std::string format_time(double seconds) {
    int hours = static_cast<int>(seconds / 3600);
    int minutes = static_cast<int>((seconds - hours * 3600) / 60);
    double secs = seconds - hours * 3600 - minutes * 60;
    
    std::ostringstream oss;
    oss << std::setfill('0') << std::setw(2) << hours << ":"
        << std::setfill('0') << std::setw(2) << minutes << ":"
        << std::setfill('0') << std::setw(2) << static_cast<int>(secs) << "."
        << std::setfill('0') << std::setw(2) << static_cast<int>((secs - static_cast<int>(secs)) * 100);
    return oss.str();
}

std::string escape_path(const std::string& path) {
    // 检查是否包含空格或特殊字符
    if (path.find(' ') != std::string::npos ||
        path.find('"') != std::string::npos) {
        return "\"" + path + "\"";
    }
    return path;
}

// 检查路径是否包含可能导致FFmpeg解析问题的特殊字符（如中文引号）
bool has_problematic_chars(const std::string& str) {
    // 检查中文引号（全角引号）U+201C 和 U+201D
    // UTF-8编码：E2 80 9C 和 E2 80 9D
    for (size_t i = 0; i + 2 < str.size(); ++i) {
        unsigned char c1 = static_cast<unsigned char>(str[i]);
        unsigned char c2 = static_cast<unsigned char>(str[i+1]);
        unsigned char c3 = static_cast<unsigned char>(str[i+2]);
        // 检查中文左引号 " (U+201C, UTF-8: E2 80 9C)
        if (c1 == 0xE2 && c2 == 0x80 && c3 == 0x9C) {
            return true;
        }
        // 检查中文右引号 " (U+201D, UTF-8: E2 80 9D)
        if (c1 == 0xE2 && c2 == 0x80 && c3 == 0x9D) {
            return true;
        }
    }
    return false;
}

} // namespace detail

// ==================== 构造函数和析构函数 ====================

FFmpegWrapper::FFmpegWrapper(const std::string& ffmpeg_path) {
    ffmpeg_path_ = find_ffmpeg(ffmpeg_path);
    ffprobe_path_ = find_ffprobe();
    
    if (!ffmpeg_path_.empty()) {
        print(MES::_inf, "<FFmpeg> 初始化成功，路径: " + ffmpeg_path_);
    } else {
        print(MES::_war, "<FFmpeg> 未找到 FFmpeg 可执行文件");
    }
    
    if (!ffprobe_path_.empty()) {
        print(MES::_inf, "<FFmpeg> FFprobe 路径: " + ffprobe_path_);
    }
}

FFmpegWrapper::~FFmpegWrapper() = default;

FFmpegWrapper::FFmpegWrapper(FFmpegWrapper&& other) noexcept
    : ffmpeg_path_(std::move(other.ffmpeg_path_))
    , ffprobe_path_(std::move(other.ffprobe_path_))
    , progress_callback_(std::move(other.progress_callback_))
    , output_callback_(std::move(other.output_callback_))
    , error_callback_(std::move(other.error_callback_)) {
}

FFmpegWrapper& FFmpegWrapper::operator=(FFmpegWrapper&& other) noexcept {
    if (this != &other) {
        ffmpeg_path_ = std::move(other.ffmpeg_path_);
        ffprobe_path_ = std::move(other.ffprobe_path_);
        progress_callback_ = std::move(other.progress_callback_);
        output_callback_ = std::move(other.output_callback_);
        error_callback_ = std::move(other.error_callback_);
    }
    return *this;
}

// ==================== 路径管理 ====================

bool FFmpegWrapper::is_available() const {
    return !ffmpeg_path_.empty() && detail::is_executable_exists(ffmpeg_path_);
}

std::string FFmpegWrapper::get_ffmpeg_path() const {
    return ffmpeg_path_;
}

void FFmpegWrapper::set_ffmpeg_path(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    
    if (detail::is_executable_exists(path)) {
        ffmpeg_path_ = path;
        print(MES::_inf, "<FFmpeg> 设置路径: " + path);
    } else {
        print(MES::_err, "<FFmpeg> 无效的路径: " + path);
    }
}

std::string FFmpegWrapper::get_ffprobe_path() const {
    return ffprobe_path_;
}

std::string FFmpegWrapper::get_version() {
    if (!is_available()) {
        return "FFmpeg 不可用";
    }
    
    comm::ProcessPipe pipe;
    pipe.init(ffmpeg_path_, {"-version"});
    
    if (!pipe.start()) {
        return "无法获取版本信息";
    }
    
    std::string output = pipe.read_output(5000);
    
    // 提取版本号
    std::regex version_regex("ffmpeg version ([^\\s]+)");
    std::smatch match;
    if (std::regex_search(output, match, version_regex)) {
        return "FFmpeg " + match[1].str();
    }
    
    return "未知版本";
}

// ==================== 回调设置 ====================

void FFmpegWrapper::set_progress_callback(ProgressCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    progress_callback_ = std::move(callback);
}

void FFmpegWrapper::set_output_callback(OutputCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    output_callback_ = std::move(callback);
}

void FFmpegWrapper::set_error_callback(OutputCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    error_callback_ = std::move(callback);
}

// ==================== 核心功能 ====================

TaskResult FFmpegWrapper::convert_video(
    const std::string& input,
    const std::string& output,
    const std::vector<std::string>& options) {
    
    print(MES::_inf, "<FFmpeg> 视频转换: " + input + " -> " + output);
    
    // 检查路径是否包含特殊字符
    bool input_has_problem = detail::has_problematic_chars(input);
    bool output_has_problem = detail::has_problematic_chars(output);
    
    // 如果没有特殊字符，直接处理
    if (!input_has_problem && !output_has_problem) {
        std::vector<std::string> args;
        args.push_back("-i");
        args.push_back(input);
        for (const auto& opt : options) {
            args.push_back(opt);
        }
        args.push_back("-y");
        args.push_back(output);
        return execute_with_progress(args, input);
    }
    
    // 使用临时目录中转方案
    print(MES::_war, "<FFmpeg> 路径包含特殊字符，使用临时目录中转方案");
    
    TaskResult result;
    
    // [FIX] 安全地将UTF-8字符串转换为filesystem::path
    auto path_from_utf8 = [](const std::string& utf8_str) -> std::filesystem::path {
#ifdef _WIN32
        int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8_str.c_str(), -1, nullptr, 0);
        if (wlen > 0) {
            std::wstring wstr(wlen - 1, 0);
            MultiByteToWideChar(CP_UTF8, 0, utf8_str.c_str(), -1, &wstr[0], wlen);
            return std::filesystem::path(wstr);
        }
#endif
        return std::filesystem::path(utf8_str);
    };
    
    // 1. 获取临时目录（跳过exists检查，直接用create_directories）
    std::filesystem::path temp_base;
    try {
        // 使用随机子目录避免撞上损坏的旧目录
        std::string rand_suffix = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        temp_base = std::filesystem::temp_directory_path() / ("ffmpeg_temp_" + rand_suffix);
        std::filesystem::create_directories(temp_base);
    } catch (const std::exception& e) {
        print(MES::_err, "<FFmpeg> 无法创建临时目录: " + std::string(e.what()));
        result.error_message = "无法创建临时目录: " + std::string(e.what());
        return result;
    }
    
    // 生成唯一标识符
    std::string session_id = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    
    // 2. 处理输入文件
    std::string actual_input = input;
    std::string temp_input_file;
    bool need_cleanup_input = false;
    
    if (input_has_problem) {
        // 复制输入文件到临时目录，使用ASCII文件名
        auto input_path = path_from_utf8(input);
        std::string input_ext = input_path.extension().string();
        if (input_ext.empty()) input_ext = ".mp4";
        
        temp_input_file = (temp_base / ("input_" + session_id + input_ext)).string();
        
        print(MES::_log, "<FFmpeg> 复制输入文件到临时目录: " + input + " -> " + temp_input_file);
        
        try {
            std::filesystem::copy_file(path_from_utf8(input), temp_input_file, 
                std::filesystem::copy_options::overwrite_existing);
            actual_input = temp_input_file;
            need_cleanup_input = true;
            print(MES::_log, "<FFmpeg> 输入文件复制成功");
        } catch (const std::exception& e) {
            print(MES::_err, "<FFmpeg> 复制输入文件失败: " + std::string(e.what()));
            result.error_message = "复制输入文件失败: " + std::string(e.what());
            return result;
        }
    }
    
    // 3. 处理输出文件
    std::string actual_output = output;
    std::string temp_output_file;
    bool need_cleanup_output = false;
    
    if (output_has_problem) {
        // 使用临时目录作为输出位置
        auto output_path = path_from_utf8(output);
        std::string output_ext = output_path.extension().string();
        if (output_ext.empty()) output_ext = ".mp4";
        
        temp_output_file = (temp_base / ("output_" + session_id + output_ext)).string();
        actual_output = temp_output_file;
        need_cleanup_output = true;
        
        print(MES::_log, "<FFmpeg> 使用临时输出文件: " + temp_output_file);
    }
    
    // 4. 执行FFmpeg转换
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(actual_input);
    for (const auto& opt : options) {
        args.push_back(opt);
    }
    args.push_back("-y");
    args.push_back(actual_output);
    
    result = execute_with_progress(args, input);
    
    // 5. 如果转换成功且使用了临时输出文件，移动到目标位置
    if (result.success && output_has_problem && !temp_output_file.empty()) {
        print(MES::_log, "<FFmpeg> 移动输出文件到目标位置: " + temp_output_file + " -> " + output);
        
        try {
            // 确保目标目录存在
            auto output_path = path_from_utf8(output);
            auto output_dir = output_path.parent_path();
            if (!output_dir.empty() && !std::filesystem::exists(output_dir)) {
                std::filesystem::create_directories(output_dir);
            }
            
            // 移动文件到目标位置
            std::filesystem::rename(temp_output_file, path_from_utf8(output));
            print(MES::_inf, "<FFmpeg> 输出文件已移动到: " + output);
            
        } catch (const std::exception& e) {
            print(MES::_err, "<FFmpeg> 移动输出文件失败: " + std::string(e.what()));
            
            // 尝试复制+删除方式
            try {
                std::filesystem::copy_file(temp_output_file, path_from_utf8(output), 
                    std::filesystem::copy_options::overwrite_existing);
                std::filesystem::remove(temp_output_file);
                print(MES::_inf, "<FFmpeg> 输出文件已复制到: " + output);
            } catch (const std::exception& e2) {
                print(MES::_err, "<FFmpeg> 复制输出文件也失败: " + std::string(e2.what()));
                result.success = false;
                result.error_message = "移动/复制输出文件失败: " + std::string(e2.what());
            }
        }
    }
    
    // 6. 清理临时文件
    if (need_cleanup_input && !temp_input_file.empty()) {
        try {
            std::filesystem::remove(temp_input_file);
            print(MES::_log, "<FFmpeg> 已删除临时输入文件");
        } catch (...) {}
    }
    
    if (need_cleanup_output && !temp_output_file.empty()) {
        try {
            if (std::filesystem::exists(temp_output_file)) {
                std::filesystem::remove(temp_output_file);
                print(MES::_log, "<FFmpeg> 已删除临时输出文件");
            }
        } catch (...) {}
    }
    
    return result;
}

TaskResult FFmpegWrapper::extract_audio(
    const std::string& input,
    const std::string& output,
    const std::string& codec,
    const std::string& bitrate) {
    
    print(MES::_inf, "<FFmpeg> 音频提取: " + input + " -> " + output);
    
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(input);
    args.push_back("-vn");  // 不包含视频
    
    if (!codec.empty()) {
        args.push_back("-acodec");
        args.push_back(codec);
    }
    
    if (!bitrate.empty()) {
        args.push_back("-ab");
        args.push_back(bitrate);
    }
    
    args.push_back("-y");
    args.push_back(output);
    
    return execute_with_progress(args, input);
}

TaskResult FFmpegWrapper::compress_video(
    const std::string& input,
    const std::string& output,
    int crf,
    const std::string& preset) {
    
    print(MES::_inf, "<FFmpeg> 视频压缩: " + input + " -> " + output);
    print(MES::_inf, "<FFmpeg> CRF: " + std::to_string(crf) + ", Preset: " + preset);
    
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(input);
    args.push_back("-c:v");
    args.push_back("libx264");
    args.push_back("-crf");
    args.push_back(std::to_string(crf));
    args.push_back("-preset");
    args.push_back(preset);
    // 像素格式兼容性
    args.push_back("-pix_fmt");
    args.push_back("yuv420p");
    // MP4 渐进式加载
    args.push_back("-movflags");
    args.push_back("+faststart");
    // 音频：AAC 编码（比 copy 更可靠，避免源音频格式不兼容）
    args.push_back("-c:a");
    args.push_back("aac");
    args.push_back("-b:a");
    args.push_back("128k");
    args.push_back("-y");
    args.push_back(output);
    
    return execute_with_progress(args, input);
}

TaskResult FFmpegWrapper::trim_video(
    const std::string& input,
    const std::string& output,
    double start_time,
    double duration) {
    
    print(MES::_inf, "<FFmpeg> 视频裁剪: " + input + " -> " + output);
    print(MES::_inf, "<FFmpeg> 开始时间: " + std::to_string(start_time) + "s, 时长: " + std::to_string(duration) + "s");
    
    std::vector<std::string> args;
    args.push_back("-ss");
    args.push_back(std::to_string(start_time));
    args.push_back("-i");
    args.push_back(input);
    args.push_back("-t");
    args.push_back(std::to_string(duration));
    args.push_back("-c");
    args.push_back("copy");  // 直接复制，不重新编码
    args.push_back("-y");
    args.push_back(output);
    
    return execute_with_progress(args, input);
}

TaskResult FFmpegWrapper::scale_video(
    const std::string& input,
    const std::string& output,
    int width,
    int height) {
    
    print(MES::_inf, "<FFmpeg> 视频缩放: " + input + " -> " + output);
    print(MES::_inf, "<FFmpeg> 目标尺寸: " + std::to_string(width) + "x" + std::to_string(height));
    
    std::string scale_filter = std::to_string(width) + ":" + std::to_string(height);
    
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(input);
    args.push_back("-vf");
    args.push_back("scale=" + scale_filter);
    args.push_back("-c:v");
    args.push_back("libx264");
    args.push_back("-crf");
    args.push_back("23");
    args.push_back("-preset");
    args.push_back("medium");
    args.push_back("-pix_fmt");
    args.push_back("yuv420p");
    args.push_back("-movflags");
    args.push_back("+faststart");
    args.push_back("-c:a");
    args.push_back("aac");
    args.push_back("-b:a");
    args.push_back("128k");
    args.push_back("-y");
    args.push_back(output);
    
    return execute_with_progress(args, input);
}

TaskResult FFmpegWrapper::take_screenshot(
    const std::string& input,
    const std::string& output,
    double time) {
    
    print(MES::_inf, "<FFmpeg> 截图: " + input + " @ " + std::to_string(time) + "s -> " + output);
    
    std::vector<std::string> args;
    args.push_back("-ss");
    args.push_back(std::to_string(time));
    args.push_back("-i");
    args.push_back(input);
    args.push_back("-vframes");
    args.push_back("1");
    args.push_back("-y");
    args.push_back(output);
    
    return execute_with_progress(args, input);
}

TaskResult FFmpegWrapper::merge_audio_video(
    const std::string& video,
    const std::string& audio,
    const std::string& output) {
    
    print(MES::_inf, "<FFmpeg> 合并音视频: " + video + " + " + audio + " -> " + output);    
    
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(video);
    args.push_back("-i");
    args.push_back(audio);
    args.push_back("-c:v");
    args.push_back("copy");  // 视频直接复制
    args.push_back("-c:a");
    args.push_back("aac");   // 音频编码为 AAC
    args.push_back("-map");
    args.push_back("0:v:0"); // 使用第一个输入的视频
    args.push_back("-map");
    args.push_back("1:a:0"); // 使用第二个输入的音频
    args.push_back("-y");
    args.push_back(output);
    
    return execute_with_progress(args, video);
}

TaskResult FFmpegWrapper::execute(const std::vector<std::string>& args) {
    return execute_with_progress(args, "");
}

// ==================== 媒体信息 ====================

std::optional<MediaInfo> FFmpegWrapper::get_media_info(const std::string& file_path) {
    if (ffprobe_path_.empty()) {
        print(MES::_err, "<FFmpeg> FFprobe 不可用");
        return std::nullopt;
    }
    
    print(MES::_inf, "<FFmpeg> 获取媒体信息: " + file_path);
    
    // 使用 ffprobe 获取 JSON 格式的信息
    std::string output = execute_ffprobe({
        "-v", "quiet",
        "-print_format", "json",
        "-show_format",
        "-show_streams",
        file_path
    });
    
    if (output.empty()) {
        print(MES::_err, "<FFmpeg> 无法获取媒体信息");
        return std::nullopt;
    }
    
    MediaInfo info;
    info.filename = file_path;
    
    // 解析 JSON（简化解析，不使用外部 JSON 库）
    // 提取时长
    std::regex duration_regex("\"duration\"\\s*:\\s*\"([^\"]+)\"");
    std::smatch match;
    if (std::regex_search(output, match, duration_regex)) {
        info.duration = std::stod(match[1].str());
    }
    
    // 提取比特率
    std::regex bitrate_regex("\"bit_rate\"\\s*:\\s*\"([^\"]+)\"");
    if (std::regex_search(output, match, bitrate_regex)) {
        info.bitrate = std::stod(match[1].str());
    }
    
    // 提取格式
    std::regex format_regex("\"format_name\"\\s*:\\s*\"([^\"]+)\"");
    if (std::regex_search(output, match, format_regex)) {
        info.format = match[1].str();
    }
    
    // 解析视频流
    std::regex video_codec_regex("\"codec_name\"\\s*:\\s*\"([^\"]+)\"[\\s\\S]*?\"codec_type\"\\s*:\\s*\"video\"");
    if (std::regex_search(output, match, video_codec_regex)) {
        info.has_video = true;
        info.video_codec = match[1].str();
    }
    
    // 提取视频宽度
    std::regex width_regex("\"width\"\\s*:\\s*(\\d+)");
    if (std::regex_search(output, match, width_regex)) {
        info.video_width = std::stoi(match[1].str());
    }
    
    // 提取视频高度
    std::regex height_regex("\"height\"\\s*:\\s*(\\d+)");
    if (std::regex_search(output, match, height_regex)) {
        info.video_height = std::stoi(match[1].str());
    }
    
    // 解析音频流
    std::regex audio_codec_regex("\"codec_name\"\\s*:\\s*\"([^\"]+)\"[\\s\\S]*?\"codec_type\"\\s*:\\s*\"audio\"");
    std::string::const_iterator search_start(output.cbegin());
    if (std::regex_search(search_start, output.cend(), match, audio_codec_regex)) {
        info.has_audio = true;
        info.audio_codec = match[1].str();
    }
    
    // 提取音频采样率
    std::regex sample_rate_regex("\"sample_rate\"\\s*:\\s*\"([^\"]+)\"");
    if (std::regex_search(output, match, sample_rate_regex)) {
        info.audio_sample_rate = std::stoi(match[1].str());
    }
    
    // 提取声道数
    std::regex channels_regex("\"channels\"\\s*:\\s*(\\d+)");
    if (std::regex_search(output, match, channels_regex)) {
        info.audio_channels = std::stoi(match[1].str());
    }
    
    return info;
}

double FFmpegWrapper::get_duration(const std::string& file_path) {
    auto info = get_media_info(file_path);
    return info.has_value() ? info->duration : 0.0;
}

// ==================== 工具函数 ====================

bool FFmpegWrapper::is_video_file(const std::string& file_path) {
    auto info = get_media_info(file_path);
    return info.has_value() && info->has_video;
}

bool FFmpegWrapper::is_audio_file(const std::string& file_path) {
    auto info = get_media_info(file_path);
    return info.has_value() && info->has_audio && !info->has_video;
}

// ==================== 私有方法 ====================

std::string FFmpegWrapper::find_ffmpeg(const std::string& user_path) {
    // 优先级 1：用户提供的路径
    if (!user_path.empty()) {
        if (detail::is_executable_exists(user_path)) {
            print(MES::_log, "<FFmpeg> 使用用户指定路径: " + user_path);
            return user_path;
        }
        print(MES::_war, "<FFmpeg> 用户指定路径无效: " + user_path);
    }
    
    // 优先级 2：系统环境变量 PATH
    std::string path_in_env = find_in_path("ffmpeg");
    if (!path_in_env.empty()) {
        print(MES::_log, "<FFmpeg> 在 PATH 中找到: " + path_in_env);
        return path_in_env;
    }
    
    // 优先级 3：程序所在目录/bin/FFMPEG/
    std::string path_in_dir = find_in_program_dir("ffmpeg");
    if (!path_in_dir.empty()) {
        print(MES::_log, "<FFmpeg> 在程序目录中找到: " + path_in_dir);
        return path_in_dir;
    }
    
    print(MES::_err, "<FFmpeg> 未找到 FFmpeg 可执行文件");
    return "";
}

std::string FFmpegWrapper::find_ffprobe() {
    // 在 PATH 中查找
    std::string path = find_in_path("ffprobe");
    if (!path.empty()) {
        return path;
    }
    
    // 在程序目录中查找
    path = find_in_program_dir("ffprobe");
    if (!path.empty()) {
        return path;
    }
    
    // 根据 ffmpeg 路径推断 ffprobe 路径
    if (!ffmpeg_path_.empty()) {
        std::filesystem::path ffmpeg_dir = std::filesystem::path(ffmpeg_path_).parent_path();
        std::string ffprobe_name =
#ifdef _WIN32
            "ffprobe.exe";
#else
            "ffprobe";
#endif
        std::filesystem::path ffprobe_path = ffmpeg_dir / ffprobe_name;
        if (detail::is_executable_exists(ffprobe_path)) {
            return ffprobe_path.string();
        }
    }
    
    return "";
}

std::string FFmpegWrapper::find_in_path(const std::string& exe_name) {
    const char* path_env = std::getenv("PATH");
    if (!path_env) return "";
    
    std::string path_str(path_env);
    std::istringstream iss(path_str);
    std::string path_dir;
    char sep = detail::get_path_separator();
    
    std::string exe_name_with_ext = exe_name;
#ifdef _WIN32
    if (exe_name_with_ext.find(".exe") == std::string::npos) {
        exe_name_with_ext += ".exe";
    }
#endif
    
    while (std::getline(iss, path_dir, sep)) {
        if (path_dir.empty()) continue;
        
        std::filesystem::path full_path = std::filesystem::path(path_dir) / exe_name_with_ext;
        if (detail::is_executable_exists(full_path)) {
            return full_path.string();
        }
    }
    
    return "";
}

std::string FFmpegWrapper::find_in_program_dir(const std::string& exe_name) {
    // 获取程序所在目录
    std::filesystem::path exe_path = file::get_executable_path();
    if (exe_path.empty()) return "";
    
    std::filesystem::path program_dir = exe_path.parent_path();
    
    std::string exe_name_with_ext = exe_name;
#ifdef _WIN32
    if (exe_name_with_ext.find(".exe") == std::string::npos) {
        exe_name_with_ext += ".exe";
    }
#endif
    
    // 在 bin/FFMPEG/ 目录下查找
    std::filesystem::path ffmpeg_path = program_dir / "bin" / "FFMPEG" / exe_name_with_ext;
    if (detail::is_executable_exists(ffmpeg_path)) {
        return ffmpeg_path.string();
    }
    
    // 在 bin/ 目录下查找
    ffmpeg_path = program_dir / "bin" / exe_name_with_ext;
    if (detail::is_executable_exists(ffmpeg_path)) {
        return ffmpeg_path.string();
    }
    
    // 在程序目录下查找
    ffmpeg_path = program_dir / exe_name_with_ext;
    if (detail::is_executable_exists(ffmpeg_path)) {
        return ffmpeg_path.string();
    }
    
    return "";
}

std::optional<ProgressInfo> FFmpegWrapper::parse_progress(
    const std::string& line,
    double total_duration) {
    
    // FFmpeg 进度输出格式示例：
    // stderr 格式: frame=  123 fps= 30 q=28.0 size=   12345kB time=00:00:04.10 bitrate=24680.0kbits/s speed=1.23x
    // -progress pipe:1 格式:
    //   frame=123
    //   out_time_us=5010000
    //   out_time=00:00:05.010000
    //   speed=1.23x
    //   bitrate=24680.0kbits/s
    
    ProgressInfo info;
    std::smatch match;
    
    // 解析帧数 (两种格式: frame=  123 或 frame=123)
    std::regex frame_regex("frame=\\s*(\\d+)");
    bool has_frame = std::regex_search(line, match, frame_regex);
    if (has_frame) {
        info.frame = std::stoull(match[1].str());
    }
    
    // 解析时间 - stderr 格式: time=00:00:04.10
    std::regex time_regex("time=(\\d{2}:\\d{2}:\\d{2}\\.\\d+)");
    if (std::regex_search(line, match, time_regex)) {
        info.current_time = parse_time(match[1].str());
    }
    
    // 解析时间 - progress pipe:1 格式: out_time=00:00:05.010000
    if (info.current_time == 0) {
        std::regex out_time_regex("out_time=(\\d{2}:\\d{2}:\\d{2}\\.\\d+)");
        if (std::regex_search(line, match, out_time_regex)) {
            info.current_time = parse_time(match[1].str());
        }
    }
    
    // 解析时间 - progress pipe:1 微秒格式: out_time_us=5010000
    std::regex out_time_us_regex("out_time_us=(\\d+)");
    if (info.current_time == 0 && std::regex_search(line, match, out_time_us_regex)) {
        info.current_time = std::stod(match[1].str()) / 1000000.0;
    }
    
    // 如果没有找到任何进度信息，忽略此行
    if (!has_frame && info.current_time == 0) {
        return std::nullopt;
    }
    
    // 解析比特率
    std::regex bitrate_regex("bitrate=\\s*([\\d.]+)kbits/s");
    if (std::regex_search(line, match, bitrate_regex)) {
        info.bitrate = std::stod(match[1].str());
    }
    
    // 解析速度
    std::regex speed_regex("speed=\\s*([\\d.]+)x");
    if (std::regex_search(line, match, speed_regex)) {
        info.speed = std::stod(match[1].str());
    }
    
    // 计算进度百分比
    info.total_time = total_duration;
    if (total_duration > 0 && info.current_time > 0) {
        info.progress_percent = (info.current_time / total_duration) * 100.0;
        if (info.progress_percent > 100.0) {
            info.progress_percent = 100.0;
        }
    }
    
    info.status = "处理中";
    return info;
}

double FFmpegWrapper::parse_time(const std::string& time_str) {
    // 解析 HH:MM:SS.ms 格式（支持任意小数位: .10, .010000, .1）
    std::regex time_regex("(\\d{2}):(\\d{2}):(\\d{2})\\.(\\d+)");
    std::smatch match;
    
    if (std::regex_match(time_str, match, time_regex)) {
        int hours = std::stoi(match[1].str());
        int minutes = std::stoi(match[2].str());
        int seconds = std::stoi(match[3].str());
        std::string frac_str = match[4].str();
        double fraction = std::stod("0." + frac_str);
        
        return hours * 3600.0 + minutes * 60.0 + seconds + fraction;
    }
    
    return 0.0;
}

std::string FFmpegWrapper::execute_ffprobe(const std::vector<std::string>& args) {
    if (ffprobe_path_.empty()) {
        print(MES::_err, "<FFmpeg> FFprobe 不可用");
        return "";
    }
    
    comm::ProcessPipe pipe;
    pipe.init(ffprobe_path_, args);
    
    if (!pipe.start()) {
        print(MES::_err, "<FFmpeg> 启动 FFprobe 失败");
        return "";
    }
    
    // 等待执行完成（带超时保护）
    int ffprobe_loops = 0;
    while (pipe.is_running()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        ++ffprobe_loops;
        if (ffprobe_loops >= 500) { // 5秒超时
            print(MES::_war, "<FFmpeg> FFprobe 等待超时");
            pipe.stop();
            break;
        }
    }
    
    return pipe.read_output(1000);
}

TaskResult FFmpegWrapper::execute_with_progress(
    const std::vector<std::string>& args,
    const std::string& input_file) {
    
    TaskResult result;
    
    if (!is_available()) {
        result.error_message = "FFmpeg 不可用";
        print(MES::_err, "<FFmpeg> " + result.error_message);
        return result;
    }
    
    // 获取总时长（用于计算进度百分比）
    double total_duration = 0.0;
    if (!input_file.empty() && !ffprobe_path_.empty()) {
        total_duration = get_duration(input_file);
    }
    
    // 创建进程管道
    comm::ProcessPipe pipe;
    
    // 生成临时进度文件路径
    // 使用文件替代 pipe:1，避免 Windows 管道环境下 stdio 句柄继承问题
    char temp_dir[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, temp_dir);
    std::string progress_file = std::string(temp_dir) + "ffmpeg_progress_"
        + std::to_string(GetTickCount64()) + ".txt";
    
    std::vector<std::string> full_args = args;
    full_args.push_back("-progress");
    full_args.push_back(progress_file);
    
    // [DBG] 打印完整命令行
    std::string debug_cmd = ffmpeg_path_;
    for (const auto& a : full_args) debug_cmd += " \"" + a + "\"";
    print(MES::_log, "<FFmpeg> [DBG] 命令行: " + debug_cmd);
    print(MES::_inf, "<FFmpeg> 进度文件: " + progress_file);
    
    // 设置管道回调（仅用于收集原始输出，不做进度解析）
    std::string output_buffer;
    std::string error_buffer;
    
    pipe.set_output_callback([&output_buffer](const std::string& data) {
        output_buffer += data;
    });
    pipe.set_error_callback([&error_buffer](const std::string& data) {
        error_buffer += data;
    });
    
    // 初始化并启动进程
    pipe.init(ffmpeg_path_, full_args);
    
    auto start_time = std::chrono::high_resolution_clock::now();
    
    if (!pipe.start()) {
        result.error_message = "启动 FFmpeg 进程失败";
        print(MES::_err, "<FFmpeg> " + result.error_message);
        return result;
    }
    
    print(MES::_inf, "<FFmpeg> 任务开始执行");
    
    // 进度追踪变量
    long long last_frame = 0;
    double last_time = -1.0;
    bool progress_ended = false;
    
    // 正则（预编译以优化性能）
    std::regex frame_regex("frame=\\s*(\\d+)");
    std::regex time_regex("out_time_us=(\\d+)");
    std::regex progress_regex("progress=(\\w+)");
    std::regex speed_regex("speed=\\s*([\\d.]+)x");
    
    // 等待进程完成
    int wait_loops = 0;
    bool exited_by_is_running = true;
    
    while (pipe.is_running()) {
        if (cancel_flag_.load()) {
            pipe.stop();
            result.error_message = "任务已取消";
            print(MES::_war, "<FFmpeg> " + result.error_message);
            DeleteFileA(progress_file.c_str());
            return result;
        }
        
        // 读取进度文件
        std::ifstream pf(progress_file);
        std::string line;
        while (std::getline(pf, line)) {
            std::smatch match;
            
            // 解析帧数: frame=90
            if (std::regex_search(line, match, frame_regex)) {
                last_frame = std::stoull(match[1].str());
            }
            
            // 解析微秒时间: out_time_us=3000000
            if (std::regex_search(line, match, time_regex)) {
                double current_time = std::stod(match[1].str()) / 1000000.0;
                if (current_time != last_time) {
                    last_time = current_time;
                    
                    // 计算进度百分比
                    double progress_pct = 0.0;
                    if (total_duration > 0 && current_time > 0) {
                        progress_pct = (current_time / total_duration) * 100.0;
                        if (progress_pct > 100.0) progress_pct = 100.0;
                    }
                    
                    // 解析速度
                    double speed = 0.0;
                    if (std::regex_search(line, match, speed_regex)) {
                        speed = std::stod(match[1].str());
                    }
                    
                    // 触发进度回调
                    if (progress_callback_) {
                        ProgressInfo info;
                        info.frame = static_cast<unsigned long long>(last_frame);
                        info.current_time = current_time;
                        info.total_time = total_duration;
                        info.progress_percent = progress_pct;
                        info.speed = speed;
                        info.status = "处理中";
                        progress_callback_(info);
                    }
                }
            }
            
            // 检测进度结束标记: progress=end
            if (std::regex_search(line, match, progress_regex)) {
                if (match[1].str() == "end") {
                    progress_ended = true;
                }
            }
        }
        pf.close();
        
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        ++wait_loops;
        
        // 每5秒打印一次进度提示
        if (wait_loops % 25 == 0) {
            print(MES::_log, "<FFmpeg> 转换进行中... 已等待 " + std::to_string(wait_loops / 5) + " 秒");
        }

        // 如果进程实际已退出但 is_running 未更新则强制停止（兜底）
        if (!pipe.is_process_alive() && pipe.is_running()) {
            print(MES::_war, "<FFmpeg> 检测到进程已退出但状态未更新，强制清理");
            exited_by_is_running = false;
            pipe.stop();
            break;
        }
    }
    
    // 删除临时进度文件
    DeleteFileA(progress_file.c_str());
    
    print(MES::_inf, "<FFmpeg> while 循环退出, 原因: " + std::string(exited_by_is_running ? "is_running=false" : "强制清理")
        + ", 共等待 " + std::to_string(wait_loops / 5) + " 秒");
    
    auto end_time = std::chrono::high_resolution_clock::now();
    result.elapsed_time = std::chrono::duration<double>(end_time - start_time).count();
    
    // 获取退出码
    result.exit_code = static_cast<int>(pipe.get_exit_code());
    result.success = (result.exit_code == 0);
    
    // 获取输出（已经在回调中收集，不再阻塞读取）
    result.output = output_buffer;
    result.error_output = error_buffer;
    
    print(MES::_inf, "<FFmpeg> 退出码: " + std::to_string(result.exit_code)
        + ", stdout 收集: " + std::to_string(output_buffer.size()) + " 字节"
        + ", stderr 收集: " + std::to_string(error_buffer.size()) + " 字节");
    
    if (result.success) {
        print(MES::_inf, "<FFmpeg> 任务完成，耗时: " + std::to_string(result.elapsed_time) + " 秒");
    } else {
        result.error_message = "FFmpeg 执行失败，退出码: " + std::to_string(result.exit_code);
        print(MES::_err, "<FFmpeg> " + result.error_message);
        if (!result.error_output.empty()) {
            auto error_msg = result.error_output;
            if (error_msg.size() > 2000) {
                error_msg = error_msg.substr(0, 2000) + "\n... [后续输出已截断]";
            }
            print(MES::_err, "<FFmpeg> 错误输出: " + error_msg);
        }
    }
    
    return result;
}

} // namespace ffmpeg
