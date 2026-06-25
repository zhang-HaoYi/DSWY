/**
 * @file ffmpeg_path_manager.cpp
 * @brief FFmpeg/FFprobe 路径管理器实现
 */

#include "communication/ffmpeg/detail/ffmpeg_path_manager.hpp"
#include "communication/shared_detail.hpp"
#include "message/print.hpp"

#include <cstdlib>
#include <sstream>
#include <array>
#include <algorithm>

#ifdef _WIN32
    #include <windows.h>
#endif

namespace ffmpeg::detail {

path_manager::path_manager(const std::string& user_ffmpeg_path) {
    detect_paths(user_ffmpeg_path);
}

void path_manager::detect_paths(const std::string& user_ffmpeg_path) {
    if (!user_ffmpeg_path.empty()) {
        print(MES::_log, "使用用户指定的 ffmpeg 路径: " + user_ffmpeg_path);
        ffmpeg_path_ = user_ffmpeg_path;
        ffprobe_path_ = deduce_ffprobe_path();

        if (comm::detail::is_executable_exists(ffmpeg_path_) ||
            comm::detail::is_executable_exists(user_ffmpeg_path)) {
            print(MES::_inf, "ffmpeg 已就绪: " + ffmpeg_path_);
        } else {
            print(MES::_war, "用户指定的 ffmpeg 路径无效: " + user_ffmpeg_path);
        }
        return;
    }

    // 在 PATH 中查找
    ffmpeg_path_ = find_in_path("ffmpeg");
    if (ffmpeg_path_.empty()) {
        ffmpeg_path_ = find_in_path("ffmpeg.exe");
    }

    // 在程序目录中查找
    if (ffmpeg_path_.empty()) {
        ffmpeg_path_ = find_in_program_dir("ffmpeg");
    }
    if (ffmpeg_path_.empty()) {
        ffmpeg_path_ = find_in_program_dir("ffmpeg.exe");
    }

    if (ffmpeg_path_.empty()) {
        print(MES::_war, "未找到 ffmpeg 可执行文件");
    } else {
        print(MES::_inf, "检测到 ffmpeg: " + ffmpeg_path_);
    }

    ffprobe_path_ = deduce_ffprobe_path();
    if (ffprobe_path_.empty() || !comm::detail::is_executable_exists(ffprobe_path_)) {
        // 自行查找 ffprobe
        ffprobe_path_ = find_in_path("ffprobe");
        if (ffprobe_path_.empty()) {
            ffprobe_path_ = find_in_path("ffprobe.exe");
        }
        if (ffprobe_path_.empty()) {
            ffprobe_path_ = find_in_program_dir("ffprobe");
        }
        if (ffprobe_path_.empty()) {
            ffprobe_path_ = find_in_program_dir("ffprobe.exe");
        }
    }

    if (!ffprobe_path_.empty()) {
        print(MES::_inf, "检测到 ffprobe: " + ffprobe_path_);
    }
}

bool path_manager::is_available() const {
    return !ffmpeg_path_.empty() && !ffprobe_path_.empty();
}

std::string path_manager::get_ffmpeg_path() const {
    return ffmpeg_path_;
}

void path_manager::set_ffmpeg_path(const std::string& path) {
    ffmpeg_path_ = path;
}

std::string path_manager::get_ffprobe_path() const {
    return ffprobe_path_;
}

std::string path_manager::get_version() const {
    if (ffmpeg_path_.empty()) return "未知";

    std::string result;
    std::array<char, 4096> buffer;

#ifdef _WIN32
    // Windows 上获取版本号有多种方式
    DWORD handle;
    DWORD size = GetFileVersionInfoSizeA(ffmpeg_path_.c_str(), &handle);
    if (size > 0) {
        std::vector<char> version_data(size);
        if (GetFileVersionInfoA(ffmpeg_path_.c_str(), handle, size, version_data.data())) {
            VS_FIXEDFILEINFO* file_info = nullptr;
            UINT len = 0;
            if (VerQueryValueA(version_data.data(), "\\", (void**)&file_info, &len)) {
                int major = (file_info->dwFileVersionMS >> 16) & 0xFFFF;
                int minor = (file_info->dwFileVersionMS) & 0xFFFF;
                int patch = (file_info->dwFileVersionLS >> 16) & 0xFFFF;
                result = std::to_string(major) + "." +
                         std::to_string(minor) + "." +
                         std::to_string(patch);
                return result;
            }
        }
    }
#endif

    // 使用 ffmpeg -version 获取
    std::string cmd = "\"" + ffmpeg_path_ + "\" -version";
#ifdef _WIN32
    FILE* pipe = _popen(cmd.c_str(), "r");
#else
    FILE* pipe = popen(cmd.c_str(), "r");
#endif
    if (pipe) {
        if (fgets(buffer.data(), buffer.size(), pipe) != nullptr) {
            result = buffer.data();
        }
#ifdef _WIN32
        _pclose(pipe);
#else
        pclose(pipe);
#endif
    }

    if (!result.empty()) {
        size_t pos = result.find("ffmpeg version ");
        if (pos != std::string::npos) {
            pos += 15; // "ffmpeg version " 的长度
            size_t end = result.find_first_of(" \n\r", pos);
            if (end != std::string::npos) {
                result = result.substr(pos, end - pos);
            }
        }
    }

    return result.empty() ? "未知" : result;
}

std::string path_manager::escape_path(const std::string& path) {
    bool needs_quotes = has_problematic_chars(path);
    if (needs_quotes) {
        return "\"" + path + "\"";
    }
    return path;
}

bool path_manager::has_problematic_chars(const std::string& path) {
    const std::string problematic = " \t\n\r\"'!@#$%^&*()+=,;<>?[]{}|\\";
    return path.find_first_of(problematic) != std::string::npos;
}

std::string path_manager::find_in_path(const std::string& exe_name) {
    const char* path_env = std::getenv("PATH");
    if (!path_env) return "";

    std::string path_str(path_env);
    std::istringstream iss(path_str);
    std::string dir;
    char sep = comm::detail::get_path_separator();

    while (std::getline(iss, dir, sep)) {
        if (dir.empty()) continue;
        dir.erase(0, dir.find_first_not_of(" \t"));
        dir.erase(dir.find_last_not_of(" \t") + 1);
        if (dir.empty()) continue;

        std::filesystem::path full_path = std::filesystem::path(dir) / exe_name;
        if (comm::detail::is_executable_exists(full_path)) {
            return full_path.string();
        }
    }

    return "";
}

std::string path_manager::find_in_program_dir(const std::string& exe_name) {
#ifdef _WIN32
    // 在常见安装目录查找
    std::vector<std::string> search_dirs = {
        "C:/Program Files/ffmpeg/bin",
        "C:/Program Files (x86)/ffmpeg/bin",
        "C:/ffmpeg/bin",
        std::string(std::getenv("LOCALAPPDATA") ? std::getenv("LOCALAPPDATA") : "") + "/ffmpeg/bin",
        std::string(std::getenv("APPDATA") ? std::getenv("APPDATA") : "") + "/ffmpeg/bin",
    };
#else
    std::vector<std::string> search_dirs = {
        "/usr/bin",
        "/usr/local/bin",
        "/opt/homebrew/bin",
        "/snap/bin",
    };
#endif

    for (const auto& dir : search_dirs) {
        std::filesystem::path full_path = std::filesystem::path(dir) / exe_name;
        if (comm::detail::is_executable_exists(full_path)) {
            return full_path.string();
        }
    }

    return "";
}

std::string path_manager::deduce_ffprobe_path() const {
    if (ffmpeg_path_.empty()) return "";

    std::filesystem::path p(ffmpeg_path_);
    std::string stem = p.stem().string();
    std::string ext = p.extension().string();

    // ffmpeg → ffprobe
    if (stem == "ffmpeg") {
        return (p.parent_path() / ("ffprobe" + ext)).string();
    }

    return "";
}

} // namespace ffmpeg::detail
