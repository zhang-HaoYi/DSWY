/**
 * @file ffmpeg_probe.hpp
 * @brief FFmpeg 媒体文件探测
 * @details 使用 ffprobe 探测音视频文件的元数据信息
 */

#pragma once

#include <string>
#include <vector>
#include <optional>
#include <memory>

#include "../../../config.hpp"

namespace ffmpeg::detail {

/// 媒体流信息
struct MYLIB_API StreamInfo {
    int index = -1;                      ///< 流索引
    std::string codec_type;              ///< 编码类型 (video/audio/subtitle)
    std::string codec_name;              ///< 编码器名称
    std::string codec_long_name;         ///< 编码器全名
    std::string profile;                 ///< 编码配置
    int64_t bitrate = 0;                 ///< 比特率
    std::string pixel_format;            ///< 像素格式（视频）
    int width = 0;                       ///< 宽度（视频）
    int height = 0;                      ///< 高度（视频）
    std::string sample_fmt;              ///< 采样格式（音频）
    int sample_rate = 0;                 ///< 采样率（音频）
    int channels = 0;                    ///< 声道数（音频）
    std::string channel_layout;          ///< 声道布局（音频）
    double duration = 0.0;               ///< 时长（秒）
};

/// 媒体信息
struct MYLIB_API MediaInfo {
    std::string file_path;               ///< 文件路径
    std::string format_name;             ///< 封装格式名称
    std::string format_long_name;        ///< 封装格式全名
    double duration = 0.0;               ///< 文件时长（秒）
    int64_t file_size = 0;               ///< 文件大小（字节）
    int64_t bitrate = 0;                 ///< 总比特率
    std::vector<StreamInfo> streams;     ///< 流信息列表

    /// 获取第一个视频流
    std::optional<StreamInfo> get_video_stream() const;
    /// 获取第一个音频流
    std::optional<StreamInfo> get_audio_stream() const;
    /// 是否有视频流
    bool has_video() const;
    /// 是否有音频流
    bool has_audio() const;
};

/// 媒体探测：通过 ffprobe 获取文件信息
class MYLIB_API probe {
public:
    probe() = default;
    ~probe() = default;

    /// 获取媒体信息
    MediaInfo get_media_info(const std::string& ffprobe_path, const std::string& file_path);

    /// 获取时长（秒）
    double get_duration(const std::string& ffprobe_path, const std::string& file_path);

    /// 检查是否为视频文件
    bool is_video_file(const std::string& ffprobe_path, const std::string& file_path);

    /// 检查是否为音频文件
    bool is_audio_file(const std::string& ffprobe_path, const std::string& file_path);

private:
    /// 执行 ffprobe 命令
    std::string execute_ffprobe(const std::string& ffprobe_path,
                                const std::vector<std::string>& args);

    /// 解析 ffprobe JSON 输出
    MediaInfo parse_ffprobe_output(const std::string& json_output,
                                   const std::string& file_path);
};

} // namespace ffmpeg::detail
