/**
 * @file ffmpeg_wrapper.cpp
 * @brief FFmpeg C++ 封装库外观模式实现
 * @details 委托给 detail::path_manager / detail::encoder / detail::probe
 */

#include "communication/ffmpeg/ffmpeg_wrapper.hpp"
#include "communication/shared_detail.hpp"
#include "message/print.hpp"

#include <nlohmann/json.hpp>
#include <cstdlib>
#include <array>
#include <sstream>
#include <iomanip>
#include <regex>
#include <thread>
#include <chrono>
#include <filesystem>
#include <cstdio>
#include <fstream>
#include <algorithm>
#include <cmath>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>
    #include <sys/wait.h>
    #include <signal.h>
#endif

namespace ffmpeg {

// ==================== detail 命名空间（向后兼容） ====================

namespace detail {

std::string format_time(double seconds) {
    if (seconds < 0) seconds = 0;

    int hours = static_cast<int>(seconds) / 3600;
    int minutes = (static_cast<int>(seconds) % 3600) / 60;
    double secs = seconds - hours * 3600 - minutes * 60;

    std::ostringstream oss;
    oss << std::setfill('0') << std::setw(2) << hours << ":"
        << std::setfill('0') << std::setw(2) << minutes << ":"
        << std::setfill('0') << std::setw(2) << std::fixed << std::setprecision(2) << secs;

    return oss.str();
}

std::string escape_path(const std::string& path) {
    return detail::path_manager::escape_path(path);
}

} // namespace detail

// ==================== FFmpegWrapper (facade) ====================

FFmpegWrapper::FFmpegWrapper(const std::string& ffmpeg_path)
    : paths_(std::make_unique<detail::path_manager>(ffmpeg_path))
    , encoder_(std::make_unique<detail::encoder>())
    , probe_(std::make_unique<detail::probe>()) {

    if (!ffmpeg_path.empty()) {
        print(MES::_log, "FFmpegWrapper 初始化, 用户路径: " + ffmpeg_path);
    }
}

FFmpegWrapper::~FFmpegWrapper() = default;

FFmpegWrapper::FFmpegWrapper(FFmpegWrapper&& other) noexcept
    : paths_(std::move(other.paths_))
    , encoder_(std::move(other.encoder_))
    , probe_(std::move(other.probe_))
    , cancel_flag_(other.cancel_flag_.load())
    , progress_callback_(std::move(other.progress_callback_))
    , output_callback_(std::move(other.output_callback_))
    , error_callback_(std::move(other.error_callback_)) {
}

FFmpegWrapper& FFmpegWrapper::operator=(FFmpegWrapper&& other) noexcept {
    if (this != &other) {
        paths_ = std::move(other.paths_);
        encoder_ = std::move(other.encoder_);
        probe_ = std::move(other.probe_);
        cancel_flag_ = other.cancel_flag_.load();
        progress_callback_ = std::move(other.progress_callback_);
        output_callback_ = std::move(other.output_callback_);
        error_callback_ = std::move(other.error_callback_);
    }
    return *this;
}

// ==================== 路径管理 ====================

bool FFmpegWrapper::is_available() const {
    return paths_->is_available();
}

std::string FFmpegWrapper::get_ffmpeg_path() const {
    return paths_->get_ffmpeg_path();
}

void FFmpegWrapper::set_ffmpeg_path(const std::string& path) {
    paths_->set_ffmpeg_path(path);
}

std::string FFmpegWrapper::get_ffprobe_path() const {
    return paths_->get_ffprobe_path();
}

std::string FFmpegWrapper::get_version() {
    return paths_->get_version();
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
    const std::vector<std::string>& options_vec) {

    if (!is_available()) {
        return {false, -1, "", "FFmpeg 不可用，请先检查 FFmpeg 路径", ""};
    }

    print(MES::_log, "视频转换: " + input + " -> " + output);

    // 解析 vector 格式选项为 map
    std::map<std::string, std::string> options;
    for (size_t i = 0; i + 1 < options_vec.size(); i += 2) {
        std::string key = options_vec[i];
        std::string val = options_vec[i + 1];
        if (key.size() > 1 && key[0] == '-') {
            key = key.substr(1);
        }
        options[key] = val;
    }
    if (options_vec.size() % 2 == 1 && options_vec.back().size() > 1 && options_vec.back()[0] == '-') {
        options[options_vec.back().substr(1)] = "";
    }

    // 处理特殊字符路径
    std::string actual_input = input;
    std::string actual_output = output;
    std::string temp_dir;
    bool needs_cleanup = false;

    if (detail::path_manager::has_problematic_chars(input)) {
        temp_dir = std::filesystem::temp_directory_path().string();
        std::string temp_input = (std::filesystem::path(temp_dir) /
            ("ffmpeg_temp_input" + std::filesystem::path(input).extension().string())).string();
        try {
            std::filesystem::copy(input, temp_input,
                std::filesystem::copy_options::overwrite_existing);
            actual_input = temp_input;
            needs_cleanup = true;
            print(MES::_log, "输入路径含特殊字符，已复制到临时文件: " + temp_input);
        } catch (const std::filesystem::filesystem_error& e) {
            print(MES::_err, "无法创建临时文件: " + std::string(e.what()));
        }
    }

    if (detail::path_manager::has_problematic_chars(output)) {
        if (!temp_dir.empty()) {
            actual_output = (std::filesystem::path(temp_dir) /
                ("ffmpeg_temp_output" + std::filesystem::path(output).extension().string())).string();
            needs_cleanup = true;
        }
    }

    auto args = encoder_->build_convert_args(actual_input, actual_output, options);
    TaskResult result = execute_with_progress(args, actual_input);

    if (result.success && actual_output != output) {
        try {
            std::filesystem::copy(actual_output, output,
                std::filesystem::copy_options::overwrite_existing);
            print(MES::_log, "临时文件已复制到目标路径: " + output);
        } catch (const std::filesystem::filesystem_error& e) {
            result.success = false;
            result.error_message = "无法复制临时文件到目标路径: " + std::string(e.what());
        }
    }

    // 清理临时文件
    if (needs_cleanup) {
        try {
            if (actual_input != input)
                std::filesystem::remove(actual_input);
            if (actual_output != output)
                std::filesystem::remove(actual_output);
        } catch (...) {}
    }

    result.output_file = output;
    return result;
}

TaskResult FFmpegWrapper::extract_audio(
    const std::string& input,
    const std::string& output,
    const std::string& codec,
    const std::string& bitrate) {

    if (!is_available()) {
        return {false, -1, "", "FFmpeg 不可用，请先检查 FFmpeg 路径", ""};
    }

    print(MES::_log, "音频提取: " + input + " -> " + output);

    std::map<std::string, std::string> options;
    if (!codec.empty()) options["codec:a"] = codec;
    if (!bitrate.empty()) options["bitrate:a"] = bitrate;

    auto args = encoder_->build_extract_audio_args(input, output, options);
    TaskResult result = execute_with_progress(args, input);
    result.output_file = output;
    return result;
}

TaskResult FFmpegWrapper::compress_video(
    const std::string& input,
    const std::string& output,
    int crf,
    const std::string& preset) {

    if (!is_available()) {
        return {false, -1, "", "FFmpeg 不可用，请先检查 FFmpeg 路径", ""};
    }

    print(MES::_log, "视频压缩: " + input + " -> " + output);

    std::map<std::string, std::string> options;
    options["crf"] = std::to_string(crf);
    options["preset"] = preset;

    auto args = encoder_->build_compress_args(input, output, options);
    TaskResult result = execute_with_progress(args, input);
    result.output_file = output;
    return result;
}

TaskResult FFmpegWrapper::trim_video(
    const std::string& input,
    const std::string& output,
    double start_time,
    double duration) {

    if (!is_available()) {
        return {false, -1, "", "FFmpeg 不可用，请先检查 FFmpeg 路径", ""};
    }

    print(MES::_log, "视频裁剪: " + input + " -> " + output +
          " (从 " + std::to_string(start_time) + " 秒开始, 持续 " +
          std::to_string(duration) + " 秒)");

    std::map<std::string, std::string> options;
    auto args = encoder_->build_trim_args(input, output, start_time, duration, options);
    TaskResult result = execute_with_progress(args, input);
    result.output_file = output;
    return result;
}

TaskResult FFmpegWrapper::scale_video(
    const std::string& input,
    const std::string& output,
    int width,
    int height) {

    if (!is_available()) {
        return {false, -1, "", "FFmpeg 不可用，请先检查 FFmpeg 路径", ""};
    }

    print(MES::_log, "视频缩放: " + input + " -> " + output +
          " (尺寸: " + std::to_string(width) + "x" + std::to_string(height) + ")");

    std::map<std::string, std::string> options;
    auto args = encoder_->build_scale_args(input, output, width, height, options);
    TaskResult result = execute_with_progress(args, input);
    result.output_file = output;
    return result;
}

TaskResult FFmpegWrapper::take_screenshot(
    const std::string& input,
    const std::string& output,
    double time) {

    if (!is_available()) {
        return {false, -1, "", "FFmpeg 不可用，请先检查 FFmpeg 路径", ""};
    }

    print(MES::_log, "截图: " + input + " -> " + output +
          " (时间点: " + std::to_string(time) + " 秒)");

    std::map<std::string, std::string> options;
    auto args = encoder_->build_screenshot_args(input, output, time, options);
    TaskResult result = execute_with_progress(args, input);
    result.output_file = output;
    return result;
}

TaskResult FFmpegWrapper::merge_audio_video(
    const std::string& video,
    const std::string& audio,
    const std::string& output) {

    if (!is_available()) {
        return {false, -1, "", "FFmpeg 不可用，请先检查 FFmpeg 路径", ""};
    }

    print(MES::_log, "音视频合并: " + video + " + " + audio + " -> " + output);

    std::map<std::string, std::string> options;
    // 使用视频输入的视频流和音频输入的音频流
    options["map"] = "0:v:0";
    options["map"] = "1:a:0";

    auto args = encoder_->build_merge_args(video, audio, output, options);

    // 修正 merge_args 中的 -map 选项
    // 因为 build_merge_args 不支持 map 选项，手动添加
    std::vector<std::string> full_args;
    full_args.push_back("-i");
    full_args.push_back(detail::path_manager::escape_path(video));
    full_args.push_back("-i");
    full_args.push_back(detail::path_manager::escape_path(audio));
    full_args.push_back("-map");
    full_args.push_back("0:v:0");
    full_args.push_back("-map");
    full_args.push_back("1:a:0");
    full_args.push_back("-c:v");
    full_args.push_back("copy");
    full_args.push_back("-c:a");
    full_args.push_back("aac");
    full_args.push_back("-shortest");
    full_args.push_back("-y");
    full_args.push_back(detail::path_manager::escape_path(output));

    TaskResult result = execute_with_progress(full_args, video);
    result.output_file = output;
    return result;
}

TaskResult FFmpegWrapper::execute(const std::vector<std::string>& args) {
    if (!is_available()) {
        return {false, -1, "", "FFmpeg 不可用，请先检查 FFmpeg 路径", ""};
    }

    print(MES::_log, "执行自定义 ffmpeg 命令");

    // 查找 -i 参数后的输入文件
    std::string input_file;
    for (size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == "-i") {
            input_file = args[i + 1];
            break;
        }
    }

    // 去掉引号
    for (auto& arg : args) {
        if (!arg.empty() && arg.front() == '"' && arg.back() == '"') {
            input_file = arg.substr(1, arg.size() - 2);
            break;
        }
    }

    TaskResult result = execute_with_progress(args, input_file);
    // 尝试从参数中提取输出文件（最后一个不是以 - 开头的参数）
    for (auto it = args.rbegin(); it != args.rend(); ++it) {
        if (!it->empty() && (*it)[0] != '-') {
            result.output_file = *it;
            break;
        }
    }

    return result;
}

// ==================== 媒体信息 ====================

ffmpeg_result_t<MediaInfo> FFmpegWrapper::get_media_info(const std::string& file_path) {
    if (!is_available()) {
        return ffmpeg_result_t<MediaInfo>::failure(comm::communication_error::ffmpeg_not_found,
            "FFmpeg 不可用，请先检查 FFmpeg 路径");
    }

    try {
        auto detail_info = probe_->get_media_info(paths_->get_ffprobe_path(), file_path);

        MediaInfo info;
        info.filename = file_path;
        info.format = detail_info.format_name;
        info.duration = detail_info.duration;
        info.bitrate = static_cast<double>(detail_info.bitrate);

        auto video = detail_info.get_video_stream();
        if (video) {
            info.has_video = true;
            info.video_codec = video->codec_name;
            info.video_width = video->width;
            info.video_height = video->height;
        }

        auto audio = detail_info.get_audio_stream();
        if (audio) {
            info.has_audio = true;
            info.audio_codec = audio->codec_name;
            info.audio_sample_rate = audio->sample_rate;
            info.audio_channels = audio->channels;
            info.audio_channel_layout = audio->channel_layout;
        }

        return ffmpeg_result_t<MediaInfo>::success(std::move(info));
    } catch (const std::exception& e) {
        print(MES::_err, "获取媒体信息失败: " + std::string(e.what()));
        return ffmpeg_result_t<MediaInfo>::failure(comm::communication_error::media_probe_failed,
            "获取媒体信息失败: " + std::string(e.what()));
    }
}

double FFmpegWrapper::get_duration(const std::string& file_path) {
    return probe_->get_duration(paths_->get_ffprobe_path(), file_path);
}

bool FFmpegWrapper::is_video_file(const std::string& file_path) {
    return probe_->is_video_file(paths_->get_ffprobe_path(), file_path);
}

bool FFmpegWrapper::is_audio_file(const std::string& file_path) {
    return probe_->is_audio_file(paths_->get_ffprobe_path(), file_path);
}

// ==================== 内部执行（进程管理 + 进度监控） ====================

TaskResult FFmpegWrapper::execute_with_progress(
    const std::vector<std::string>& args,
    const std::string& input_file) {

    TaskResult result;
    const std::string& ffmpeg_path = paths_->get_ffmpeg_path();

    // 获取总时长
    double total_duration = 0.0;
    if (!input_file.empty() && paths_->is_available()) {
        try {
            total_duration = probe_->get_duration(paths_->get_ffprobe_path(), input_file);
        } catch (...) {}
    }

    // 构建命令行
    std::string cmd_line = "\"" + ffmpeg_path + "\"";
    for (const auto& arg : args) {
        cmd_line += " " + arg;
    }
    result.command_line = cmd_line;

    print(MES::_log, "执行: " + cmd_line);

    auto start_time = std::chrono::steady_clock::now();
    unsigned int last_percent = 0;

#ifdef _WIN32
    // Windows 使用匿名管道读取输出
    std::string full_cmd = cmd_line;

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = nullptr;
    sa.bInheritHandle = TRUE;

    HANDLE h_read, h_write;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) {
        result.error_message = "创建管道失败";
        return result;
    }
    SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.hStdOutput = h_write;
    si.hStdError = h_write;
    si.dwFlags |= STARTF_USESTDHANDLES;
    ZeroMemory(&pi, sizeof(pi));

    std::vector<char> cmd_buf(full_cmd.begin(), full_cmd.end());
    cmd_buf.push_back('\0');

    if (!CreateProcessA(nullptr, cmd_buf.data(), nullptr, nullptr,
                         TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(h_read);
        CloseHandle(h_write);
        result.error_message = "创建 ffmpeg 进程失败，错误码: " + std::to_string(GetLastError());
        print(MES::_err, result.error_message);
        return result;
    }
    CloseHandle(h_write);

    // 读取管道输出
    std::string output_buf;
    std::array<char, 4096> buffer;
    DWORD bytes_read;

    while (ReadFile(h_read, buffer.data(), static_cast<DWORD>(buffer.size() - 1),
                    &bytes_read, nullptr) && bytes_read > 0) {
        buffer[bytes_read] = '\0';
        output_buf += buffer.data();

        // 逐行处理
        size_t pos = 0;
        while ((pos = output_buf.find('\n')) != std::string::npos) {
            std::string line = output_buf.substr(0, pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            output_buf.erase(0, pos + 1);

            if (output_callback_) output_callback_(line);

            if (progress_callback_ && total_duration > 0) {
                auto progress = encoder_->parse_progress(line, total_duration);
                if (progress && progress->percent != static_cast<int>(last_percent)) {
                    last_percent = progress->percent;
                    ProgressInfo fp;
                    fp.progress_percent = static_cast<double>(progress->percent);
                    fp.current_time = progress->processed_duration;
                    fp.total_time = total_duration;
                    if (!progress->bitrate.empty()) {
                        try { fp.bitrate = std::stod(progress->bitrate); } catch (...) {}
                    }
                    fp.speed = progress->speed;
                    if (!progress->frame.empty()) {
                        try { fp.frame = std::stoull(progress->frame); } catch (...) {}
                    }
                    fp.status = "处理中";
                    progress_callback_(fp);
                }
            }
        }

        if (cancel_flag_.load()) {
            TerminateProcess(pi.hProcess, 1);
            print(MES::_log, "用户取消了 ffmpeg 任务");
            break;
        }
    }

    DWORD exit_code;
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &exit_code);
    result.exit_code = static_cast<int>(exit_code);
    result.success = (exit_code == 0);

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(h_read);

#else
    // POSIX 使用 popen
    FILE* pipe = popen(cmd_line.c_str(), "r");
    if (!pipe) {
        result.error_message = "创建 ffmpeg 进程失败";
        print(MES::_err, result.error_message);
        return result;
    }

    std::array<char, 4096> buffer;
    std::string line_buf;

    while (fgets(buffer.data(), buffer.size(), pipe) != nullptr) {
        std::string chunk(buffer.data());
        line_buf += chunk;

        size_t pos = 0;
        std::string remaining = line_buf;
        while ((pos = remaining.find('\n')) != std::string::npos) {
            std::string line = remaining.substr(0, pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            remaining.erase(0, pos + 1);

            if (output_callback_) output_callback_(line);

            if (progress_callback_ && total_duration > 0) {
                auto progress = encoder_->parse_progress(line, total_duration);
                if (progress && progress->percent != static_cast<int>(last_percent)) {
                    last_percent = progress->percent;
                    ProgressInfo fp;
                    fp.progress_percent = static_cast<double>(progress->percent);
                    fp.current_time = progress->processed_duration;
                    fp.total_time = total_duration;
                    if (!progress->bitrate.empty()) {
                        try { fp.bitrate = std::stod(progress->bitrate); } catch (...) {}
                    }
                    fp.speed = progress->speed;
                    if (!progress->frame.empty()) {
                        try { fp.frame = std::stoull(progress->frame); } catch (...) {}
                    }
                    fp.status = "处理中";
                    progress_callback_(fp);
                }
            }
        }
        line_buf = remaining;

        if (cancel_flag_.load()) {
            pclose(pipe);
#ifdef __linux__
            kill(0, SIGTERM);
#endif
            result.exit_code = -1;
            result.success = false;
            result.error_message = "用户取消";
            print(MES::_log, "用户取消了 ffmpeg 任务");
            return result;
        }
    }

    result.exit_code = pclose(pipe);
    result.success = (result.exit_code == 0);
#endif

    auto end_time = std::chrono::steady_clock::now();
    result.elapsed_time = std::chrono::duration<double>(end_time - start_time).count();

    if (result.success) {
        print(MES::_inf, "ffmpeg 任务执行成功, 耗时: " +
              std::to_string(result.elapsed_time) + " 秒");
    } else {
        result.error_message = "ffmpeg 进程退出，退出码: " + std::to_string(result.exit_code);
        print(MES::_err, result.error_message);
    }

    return result;
}

} // namespace ffmpeg
