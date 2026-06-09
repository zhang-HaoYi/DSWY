/**
 * @file ffmpeg_wrapper.cpp
 * @brief FFmpeg C++ 封装库实现
 */

#include "communication/ffmpeg/ffmpeg_wrapper.hpp"
#include "message/print.hpp"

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
        print(MES::_err, "<FFmpeg> FFprobe 路径: " + ffprobe_path_);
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
    
    std::vector<std::string> args;
    args.push_back("-i");
    args.push_back(input);
    
    // 添加用户选项
    for (const auto& opt : options) {
        args.push_back(opt);
    }
    
    // 覆盖输出文件
    args.push_back("-y");
    args.push_back(output);
    
    return execute_with_progress(args, input);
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
    args.push_back("-c:a");
    args.push_back("copy");  // 音频直接复制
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
    args.push_back("-c:a");
    args.push_back("copy");  // 音频直接复制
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
    // frame=  123 fps= 30 q=28.0 size=   12345kB time=00:00:04.10 bitrate=24680.0kbits/s speed=1.23x
    
    ProgressInfo info;
    
    // 解析帧数
    std::regex frame_regex("frame=\\s*(\\d+)");
    std::smatch match;
    if (std::regex_search(line, match, frame_regex)) {
        info.frame = std::stoull(match[1].str());
    } else {
        return std::nullopt;  // 没有帧数信息，不是进度行
    }
    
    // 解析时间
    std::regex time_regex("time=(\\d{2}:\\d{2}:\\d{2}\\.\\d{2})");
    if (std::regex_search(line, match, time_regex)) {
        info.current_time = parse_time(match[1].str());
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
    
    // 估算总帧数
    if (total_duration > 0 && info.speed > 0) {
        // 假设帧率约为 30fps（粗略估算）
        info.total_frames = static_cast<uint64_t>(total_duration * 30);
    }
    
    info.status = "处理中";
    return info;
}

double FFmpegWrapper::parse_time(const std::string& time_str) {
    // 解析 HH:MM:SS.ms 格式
    std::regex time_regex("(\\d{2}):(\\d{2}):(\\d{2})\\.(\\d{2})");
    std::smatch match;
    
    if (std::regex_match(time_str, match, time_regex)) {
        int hours = std::stoi(match[1].str());
        int minutes = std::stoi(match[2].str());
        int seconds = std::stoi(match[3].str());
        int centiseconds = std::stoi(match[4].str());
        
        return hours * 3600.0 + minutes * 60.0 + seconds + centiseconds / 100.0;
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
    
    // 等待执行完成
    while (pipe.is_running()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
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
    
    // 构建参数：添加 -progress pipe:1 以输出进度信息
    std::vector<std::string> full_args = args;
    
    // 设置输出回调
    std::string output_buffer;
    std::string error_buffer;
    
    pipe.set_output_callback([this, &output_buffer, total_duration](const std::string& data) {
        output_buffer += data;
        
        // 逐行解析进度
        std::istringstream iss(data);
        std::string line;
        while (std::getline(iss, line)) {
            auto progress = parse_progress(line, total_duration);
            if (progress.has_value()) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (progress_callback_) {
                    progress_callback_(progress.value());
                }
            }
        }
        
        // 调用用户输出回调
        std::lock_guard<std::mutex> lock(mutex_);
        if (output_callback_) {
            output_callback_(data);
        }
    });
    
    pipe.set_error_callback([this, &error_buffer](const std::string& data) {
        error_buffer += data;
        
        // FFmpeg 的进度信息通常输出到 stderr
        std::istringstream iss(data);
        std::string line;
        while (std::getline(iss, line)) {
            // 检查是否是进度行
            if (line.find("frame=") != std::string::npos) {
                // 进度信息在 error 回调中处理
            }
        }
        
        std::lock_guard<std::mutex> lock(mutex_);
        if (error_callback_) {
            error_callback_(data);
        }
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
    
    // 等待进程完成
    while (pipe.is_running()) {
        if (cancel_flag_.load()) {
            pipe.stop();
            result.error_message = "任务已取消";
            print(MES::_war, "<FFmpeg> " + result.error_message);
            return result;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    auto end_time = std::chrono::high_resolution_clock::now();
    result.elapsed_time = std::chrono::duration<double>(end_time - start_time).count();
    
    // 获取退出码
    result.exit_code = static_cast<int>(pipe.get_exit_code());
    result.success = (result.exit_code == 0);
    
    // 获取输出（已经在回调中收集，不再阻塞读取）
    result.output = output_buffer;
    result.error_output = error_buffer;
    
    if (result.success) {
        print(MES::_inf, "<FFmpeg> 任务完成，耗时: " + std::to_string(result.elapsed_time) + " 秒");
    } else {
        result.error_message = "FFmpeg 执行失败，退出码: " + std::to_string(result.exit_code);
        print(MES::_err, "<FFmpeg> " + result.error_message);
        if (!result.error_output.empty()) {
            print(MES::_err, "<FFmpeg> 错误输出: " + result.error_output.substr(0, 500));
        }
    }
    
    return result;
}

} // namespace ffmpeg
