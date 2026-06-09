/**
 * @file config_manager.h
 * @brief 配置管理器 - 管理用户配置和路径设置
 */

#pragma once

#include <string>
#include <vector>
#include <filesystem>

#include "../../include/config/config.hpp"
#include "../../include/message/print.hpp"

namespace av {

namespace sf = std::filesystem;

/**
 * @brief 配置管理器
 */
class ConfigManager {
public:
    static ConfigManager& instance();

    // 禁止拷贝
    ConfigManager(const ConfigManager&) = delete;
    ConfigManager& operator=(const ConfigManager&) = delete;

    // 初始化
    bool init(const std::string& config_path = "");

    // 路径配置
    std::string get_output_dir() const;
    std::string get_audio_dir() const;
    std::string get_video_dir() const;
    std::string get_image_dir() const;
    std::string get_other_dir() const;
    std::string get_temp_dir() const;

    void set_output_dir(const std::string& path);
    void set_audio_dir(const std::string& path);
    void set_video_dir(const std::string& path);

    // FFmpeg 配置
    std::string get_ffmpeg_path() const;
    std::string get_ffprobe_path() const;
    void set_ffmpeg_path(const std::string& path);

    // aria2 配置
    std::string get_aria2_path() const;
    int get_aria2_port() const;
    int get_max_concurrent_downloads() const;
    void set_aria2_port(int port);
    void set_max_concurrent_downloads(int count);

    // 转换配置
    int get_default_video_crf() const;
    std::string get_default_video_preset() const;
    std::string get_default_audio_codec() const;
    std::string get_default_audio_bitrate() const;

    // 界面配置
    bool get_auto_start_tasks() const;
    bool get_show_progress_bars() const;
    int get_max_visible_tasks() const;

    // 保存配置
    bool save();
    bool save_as(const std::string& path);

    // 重置为默认值
    void reset_to_default();

    // 获取配置路径
    std::string get_config_path() const { return config_path_; }

private:
    ConfigManager();
    ~ConfigManager() = default;

    void ensure_directories_exist();
    std::string get_default_config_path() const;

    std::string config_path_;
    std::string base_dir_;  // 程序所在目录

    // 默认值
    std::string output_dir_ = "tmp";
    std::string audio_dir_ = "tmp/audio";
    std::string video_dir_ = "tmp/video";
    std::string image_dir_ = "tmp/image";
    std::string other_dir_ = "tmp/other";
    std::string temp_dir_ = "tmp";

    std::string ffmpeg_path_;
    std::string aria2_path_;
    int aria2_port_ = 6800;
    int max_concurrent_downloads_ = 3;

    int default_crf_ = 23;
    std::string default_preset_ = "medium";
    std::string default_audio_codec_ = "libmp3lame";
    std::string default_audio_bitrate_ = "192k";

    bool auto_start_ = false;
    bool show_progress_ = true;
    int max_visible_tasks_ = 10;
};

// 便捷函数
inline ConfigManager& config() {
    return ConfigManager::instance();
}

} // namespace av
