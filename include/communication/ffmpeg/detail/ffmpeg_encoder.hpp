/**
 * @file ffmpeg_encoder.hpp
 * @brief FFmpeg 编码器参数构建与执行
 * @details 负责构建 ffmpeg 命令行参数和处理编码执行流程
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include <string>
#include <vector>
#include <map>
#include <optional>
#include <functional>
#include <memory>
#include <atomic>


namespace ffmpeg::detail {

// 前向声明
class probe;

/// 进度信息
struct DSWY_API ProgressInfo {
    int percent = 0;              ///< 进度百分比
    double speed = 0.0;           ///< 处理速度
    std::string frame;            ///< 当前帧号
    std::string time;             ///< 当前时间位置
    std::string bitrate;          ///< 当前码率
    double processed_duration = 0.0; ///< 已处理时长(秒)
};

/// 任务结果
struct DSWY_API TaskResult {
    bool success = false;          ///< 是否成功
    int exit_code = -1;            ///< 退出码
    std::string output_file;       ///< 输出文件路径
    std::string error_message;     ///< 错误信息
    std::string command_line;      ///< 执行的命令行
};

/// 进度回调类型
using ProgressCallback = std::function<void(const ProgressInfo&)>;
/// 输出回调类型
using OutputCallback = std::function<void(const std::string&)>;

/// 编码器：构建 ffmpeg 参数并执行编码任务
class DSWY_API encoder {
public:
    encoder() = default;
    ~encoder() = default;

    // ==================== 参数构建 ====================

    /// 构建视频转换参数
    static std::vector<std::string> build_convert_args(
        const std::string& input, const std::string& output,
        const std::map<std::string, std::string>& options);

    /// 构建音频提取参数
    static std::vector<std::string> build_extract_audio_args(
        const std::string& input, const std::string& output,
        const std::map<std::string, std::string>& options);

    /// 构建视频压缩参数
    static std::vector<std::string> build_compress_args(
        const std::string& input, const std::string& output,
        const std::map<std::string, std::string>& options);

    /// 构建视频裁剪参数
    static std::vector<std::string> build_trim_args(
        const std::string& input, const std::string& output,
        double start_time, double duration,
        const std::map<std::string, std::string>& options);

    /// 构建缩放参数
    static std::vector<std::string> build_scale_args(
        const std::string& input, const std::string& output,
        int width, int height,
        const std::map<std::string, std::string>& options);

    /// 构建截图参数
    static std::vector<std::string> build_screenshot_args(
        const std::string& input, const std::string& output,
        double time_stamp,
        const std::map<std::string, std::string>& options);

    /// 构建音视频合并参数
    static std::vector<std::string> build_merge_args(
        const std::string& video_input, const std::string& audio_input,
        const std::string& output,
        const std::map<std::string, std::string>& options);

    // ==================== 解析工具 ====================

    /// 解析 ffmpeg 进度行（从 -progress 进度文件格式）
    static std::optional<ProgressInfo> parse_progress(
        const std::string& line, double total_duration);

    /// 解析时间字符串为秒数
    static double parse_time(const std::string& time_str);

private:
    /// 构建通用基础参数（输入文件、覆盖等）
    static std::vector<std::string> build_base_args(
        const std::string& input, const std::string& output,
        const std::map<std::string, std::string>& options);
};

} // namespace ffmpeg::detail
