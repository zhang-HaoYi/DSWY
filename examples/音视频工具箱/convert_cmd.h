/**
 * @file convert_cmd.h
 * @brief 音视频转换命令处理
 */

#pragma once

#include <string>
#include <vector>
#include <memory>

#include "task_manager.h"
#include "../../include/communication/ffmpeg/ffmpeg_wrapper.hpp"
#include "../../include/message/progress_bar.hpp"

namespace av {

/**
 * @brief 转换选项
 */
struct ConvertOptions {
    std::string input_path;
    std::string output_path;
    
    // 视频选项
    std::string video_codec;
    std::string video_preset = "medium";
    int crf = 23;
    int width = -1;
    int height = -1;
    
    // 音频选项
    std::string audio_codec;
    std::string audio_bitrate = "192k";
    
    // 时间选项
    double start_time = -1;
    double duration = -1;
    
    // 其他
    bool extract_audio_only = false;
    bool overwrite = true;
    std::vector<std::string> extra_args;
};

/**
 * @brief 转换命令处理器
 */
class ConvertCommand {
public:
    ConvertCommand();
    ~ConvertCommand() = default;

    // 检查 FFmpeg 是否可用
    bool is_ffmpeg_available() const;
    std::string get_ffmpeg_version() const;

    // 创建转换任务
    std::shared_ptr<ConvertTask> create_convert_task(const ConvertOptions& options);

    // 快捷转换
    uid::UID convert_video(
        const std::string& input,
        const std::string& output,
        const std::vector<std::string>& options = {}
    );

    uid::UID extract_audio(
        const std::string& input,
        const std::string& output,
        const std::string& codec = "",
        const std::string& bitrate = ""
    );

    uid::UID compress_video(
        const std::string& input,
        const std::string& output,
        int crf = 23,
        const std::string& preset = "medium"
    );

    uid::UID trim_video(
        const std::string& input,
        const std::string& output,
        double start_time,
        double duration
    );

    uid::UID scale_video(
        const std::string& input,
        const std::string& output,
        int width,
        int height
    );

    // 获取媒体信息
    std::optional<ffmpeg::MediaInfo> get_media_info(const std::string& file_path);

    // 设置进度回调
    void set_progress_callback(ffmpeg::ProgressCallback cb);

private:
    ffmpeg::FFmpegWrapper ffmpeg_;
};

} // namespace av
