#pragma once

/**
 * @file ffmpeg_wrapper.hpp
 * @brief FFmpeg C++ 封装库
 * @details 将 FFmpeg 核心功能封装为易用的 C++ 接口，支持进度检测和回调机制
 * 
 * 功能特点：
 * - 自动检测 FFmpeg 可执行文件路径
 * - 视频转换、音频提取、格式转换等核心功能
 * - 实时进度检测与回调通知
 * - 支持自定义参数执行
 * 
 * 路径查找优先级：
 * 1. 用户提供的路径
 * 2. 系统环境变量 PATH
 * 3. 程序所在目录/bin/FFMPEG/ffmpeg.exe
 * 
 * 依赖：
 * - communication 模块（ProcessPipe）
 * - file 模块（路径操作）
 * 
 * 使用示例：
 * @code
 * #include <communication/ffmpeg/ffmpeg_wrapper.hpp>
 * 
 * // 创建 FFmpeg 封装器
 * ffmpeg::FFmpegWrapper ffmpeg;
 * 
 * // 设置进度回调
 * ffmpeg.set_progress_callback([](const ffmpeg::ProgressInfo& info) {
 *     std::cout << "进度: " << info.progress_percent << "%" << std::endl;
 *     std::cout << "时间: " << info.current_time << " / " << info.total_time << std::endl;
 * });
 * 
 * // 视频转换
 * ffmpeg.convert_video("input.mp4", "output.avi", {"-vcodec", "libxvid"});
 * 
 * // 音频提取
 * ffmpeg.extract_audio("video.mp4", "audio.mp3");
 * @endcode
 */

#include "../../config.hpp"
#include "../../file/path.hpp"
#include "../process_pipe.hpp"

#include <string>
#include <vector>
#include <map>
#include <optional>
#include <functional>
#include <mutex>
#include <memory>
#include <atomic>
#include <stdexcept>
#include <regex>

namespace ffmpeg {

/**
 * @brief 进度信息结构体
 * @details 包含 FFmpeg 任务执行的实时进度信息
 */
struct MYLIB_API ProgressInfo {
    double progress_percent = 0.0;      ///< 进度百分比（0-100）
    double current_time = 0.0;          ///< 当前处理时间（秒）
    double total_time = 0.0;            ///< 总时长（秒）
    double bitrate = 0.0;               ///< 当前比特率（kb/s）
    double speed = 0.0;                 ///< 处理速度（倍速）
    uint64_t frame = 0;                 ///< 当前帧数
    uint64_t total_frames = 0;          ///< 总帧数（估算）
    std::string status;                 ///< 状态信息
};

/**
 * @brief 媒体信息结构体
 * @details 包含媒体文件的元数据信息
 */
struct MYLIB_API MediaInfo {
    std::string filename;               ///< 文件名
    std::string format;                 ///< 格式名称
    double duration = 0.0;              ///< 时长（秒）
    double bitrate = 0.0;               ///< 比特率（bit/s）
    
    // 视频信息
    bool has_video = false;             ///< 是否包含视频
    std::string video_codec;            ///< 视频编码
    int video_width = 0;                ///< 视频宽度
    int video_height = 0;               ///< 视频高度
    double video_fps = 0.0;             ///< 视频帧率
    std::string video_aspect_ratio;     ///< 视频宽高比
    
    // 音频信息
    bool has_audio = false;             ///< 是否包含音频
    std::string audio_codec;            ///< 音频编码
    int audio_sample_rate = 0;          ///< 音频采样率
    int audio_channels = 0;             ///< 音频声道数
    std::string audio_channel_layout;   ///< 声道布局
};

/**
 * @brief 任务结果结构体
 * @details 包含任务执行的最终结果
 */
struct MYLIB_API TaskResult {
    bool success = false;               ///< 是否成功
    int exit_code = -1;                 ///< 退出码
    std::string error_message;          ///< 错误信息
    std::string output;                 ///< 标准输出
    std::string error_output;           ///< 标准错误输出
    double elapsed_time = 0.0;          ///< 执行耗时（秒）
};

/**
 * @brief 进度回调类型
 */
using ProgressCallback = std::function<void(const ProgressInfo&)>;

/**
 * @brief 输出回调类型
 */
using OutputCallback = std::function<void(const std::string&)>;

/**
 * @brief FFmpeg 封装器类
 * @details 提供完整的 FFmpeg 功能封装，支持自动路径检测和进度监控
 * 
 * 该类会自动管理 FFmpeg 进程：
 * - 自动检测 FFmpeg 可执行文件路径
 * - 执行任务时启动进程
 * - 实时解析进度信息并回调
 * - 任务完成后自动清理
 */
class MYLIB_API FFmpegWrapper {
public:
    /**
     * @brief 构造函数
     * @param ffmpeg_path 可选的 FFmpeg 可执行文件路径
     * 
     * @code
     * // 自动检测路径
     * ffmpeg::FFmpegWrapper ffmpeg;
     * 
     * // 指定路径
     * ffmpeg::FFmpegWrapper ffmpeg("C:/ffmpeg/bin/ffmpeg.exe");
     * @endcode
     */
    explicit FFmpegWrapper(const std::string& ffmpeg_path = "");
    
    /**
     * @brief 析构函数
     */
    ~FFmpegWrapper();
    
    // 禁止拷贝
    FFmpegWrapper(const FFmpegWrapper&) = delete;
    FFmpegWrapper& operator=(const FFmpegWrapper&) = delete;
    
    // 允许移动
    FFmpegWrapper(FFmpegWrapper&&) noexcept;
    FFmpegWrapper& operator=(FFmpegWrapper&&) noexcept;
    
    // ==================== 路径管理 ====================
    
    /**
     * @brief 检查 FFmpeg 是否可用
     * @return 是否找到有效的 FFmpeg 可执行文件
     */
    bool is_available() const;
    
    /**
     * @brief 获取 FFmpeg 路径
     * @return FFmpeg 可执行文件路径
     */
    std::string get_ffmpeg_path() const;
    
    /**
     * @brief 设置 FFmpeg 路径
     * @param path FFmpeg 可执行文件路径
     */
    void set_ffmpeg_path(const std::string& path);
    
    /**
     * @brief 获取 FFprobe 路径
     * @return FFprobe 可执行文件路径
     */
    std::string get_ffprobe_path() const;
    
    /**
     * @brief 获取 FFmpeg 版本信息
     * @return 版本字符串
     */
    std::string get_version();
    
    // ==================== 回调设置 ====================
    
    /**
     * @brief 设置进度回调
     * @param callback 进度回调函数
     */
    void set_progress_callback(ProgressCallback callback);
    
    /**
     * @brief 设置输出回调
     * @param callback 输出回调函数
     */
    void set_output_callback(OutputCallback callback);
    
    /**
     * @brief 设置错误输出回调
     * @param callback 错误输出回调函数
     */
    void set_error_callback(OutputCallback callback);
    
    // ==================== 核心功能 ====================
    
    /**
     * @brief 视频转换
     * @param input 输入文件路径
     * @param output 输出文件路径
     * @param options 额外的 FFmpeg 参数
     * @return 任务结果
     * 
     * @code
     * // 基础转换
     * auto result = ffmpeg.convert_video("input.mp4", "output.avi");
     * 
     * // 指定编码器
     * auto result = ffmpeg.convert_video("input.mp4", "output.mkv",
     *     {"-c:v", "libx265", "-crf", "28"});
     * @endcode
     */
    TaskResult convert_video(
        const std::string& input,
        const std::string& output,
        const std::vector<std::string>& options = {}
    );
    
    /**
     * @brief 音频提取
     * @param input 输入视频文件路径
     * @param output 输出音频文件路径
     * @param codec 音频编码（默认自动检测）
     * @param bitrate 音频比特率（如 "192k"）
     * @return 任务结果
     * 
     * @code
     * // 提取为 MP3
     * auto result = ffmpeg.extract_audio("video.mp4", "audio.mp3", "libmp3lame", "192k");
     * 
     * // 提取为 AAC
     * auto result = ffmpeg.extract_audio("video.mp4", "audio.aac", "aac", "128k");
     * @endcode
     */
    TaskResult extract_audio(
        const std::string& input,
        const std::string& output,
        const std::string& codec = "",
        const std::string& bitrate = ""
    );
    
    /**
     * @brief 视频压缩
     * @param input 输入文件路径
     * @param output 输出文件路径
     * @param crf 压缩质量（0-51，默认23，值越小质量越高）
     * @param preset 编码预设（ultrafast, superfast, veryfast, faster, fast, medium, slow, slower, veryslow）
     * @return 任务结果
     * 
     * @code
     * // 使用默认参数压缩
     * auto result = ffmpeg.compress_video("input.mp4", "compressed.mp4");
     * 
     * // 高质量压缩
     * auto result = ffmpeg.compress_video("input.mp4", "compressed.mp4", 18, "slow");
     * @endcode
     */
    TaskResult compress_video(
        const std::string& input,
        const std::string& output,
        int crf = 23,
        const std::string& preset = "medium"
    );
    
    /**
     * @brief 视频裁剪
     * @param input 输入文件路径
     * @param output 输出文件路径
     * @param start_time 开始时间（秒）
     * @param duration 持续时间（秒）
     * @return 任务结果
     * 
     * @code
     * // 裁剪 10-30 秒的内容
     * auto result = ffmpeg.trim_video("input.mp4", "trimmed.mp4", 10.0, 20.0);
     * @endcode
     */
    TaskResult trim_video(
        const std::string& input,
        const std::string& output,
        double start_time,
        double duration
    );
    
    /**
     * @brief 视频缩放
     * @param input 输入文件路径
     * @param output 输出文件路径
     * @param width 目标宽度（-1 表示保持宽高比）
     * @param height 目标高度（-1 表示保持宽高比）
     * @return 任务结果
     * 
     * @code
     * // 缩放到 1280x720
     * auto result = ffmpeg.scale_video("input.mp4", "output.mp4", 1280, 720);
     * 
     * // 保持宽高比，高度设为 720
     * auto result = ffmpeg.scale_video("input.mp4", "output.mp4", -1, 720);
     * @endcode
     */
    TaskResult scale_video(
        const std::string& input,
        const std::string& output,
        int width,
        int height
    );
    
    /**
     * @brief 提取视频帧（截图）
     * @param input 输入文件路径
     * @param output 输出图片路径
     * @param time 截图时间点（秒）
     * @return 任务结果
     * 
     * @code
     * // 在第 5 秒截图
     * auto result = ffmpeg.take_screenshot("video.mp4", "screenshot.png", 5.0);
     * @endcode
     */
    TaskResult take_screenshot(
        const std::string& input,
        const std::string& output,
        double time = 0.0
    );
    
    /**
     * @brief 合并音视频
     * @param video 视频文件路径
     * @param audio 音频文件路径
     * @param output 输出文件路径
     * @return 任务结果
     * 
     * @code
     * auto result = ffmpeg.merge_audio_video("video.mp4", "audio.mp3", "output.mp4");
     * @endcode
     */
    TaskResult merge_audio_video(
        const std::string& video,
        const std::string& audio,
        const std::string& output
    );
    
    /**
     * @brief 执行自定义 FFmpeg 命令
     * @param args FFmpeg 参数列表
     * @return 任务结果
     * 
     * @code
     * // 自定义复杂滤镜
     * auto result = ffmpeg.execute({
     *     "-i", "input.mp4",
     *     "-vf", "drawtext=text='Hello':fontsize=24:fontcolor=white",
     *     "output.mp4"
     * });
     * @endcode
     */
    TaskResult execute(const std::vector<std::string>& args);
    
    // ==================== 媒体信息 ====================
    
    /**
     * @brief 获取媒体文件信息
     * @param file_path 媒体文件路径
     * @return 媒体信息（可选）
     * 
     * @code
     * auto info = ffmpeg.get_media_info("video.mp4");
     * if (info) {
     *     std::cout << "时长: " << info->duration << " 秒" << std::endl;
     *     std::cout << "分辨率: " << info->video_width << "x" << info->video_height << std::endl;
     * }
     * @endcode
     */
    std::optional<MediaInfo> get_media_info(const std::string& file_path);
    
    /**
     * @brief 获取视频时长
     * @param file_path 视频文件路径
     * @return 时长（秒），失败返回 0
     */
    double get_duration(const std::string& file_path);
    
    // ==================== 工具函数 ====================
    
    /**
     * @brief 检查文件是否为视频
     * @param file_path 文件路径
     * @return 是否为视频文件
     */
    bool is_video_file(const std::string& file_path);
    
    /**
     * @brief 检查文件是否为音频
     * @param file_path 文件路径
     * @return 是否为音频文件
     */
    bool is_audio_file(const std::string& file_path);
    
    /**
     * @brief 获取库版本
     * @return 版本字符串
     */
    static std::string version() { return "1.0.0"; }

private:
    /**
     * @brief 查找 FFmpeg 可执行文件
     * @param user_path 用户提供的路径
     * @return FFmpeg 路径，未找到返回空
     */
    std::string find_ffmpeg(const std::string& user_path = "");
    
    /**
     * @brief 查找 FFprobe 可执行文件
     * @return FFprobe 路径，未找到返回空
     */
    std::string find_ffprobe();
    
    /**
     * @brief 在 PATH 环境变量中查找可执行文件
     * @param exe_name 可执行文件名
     * @return 找到的路径，未找到返回空
     */
    std::string find_in_path(const std::string& exe_name);
    
    /**
     * @brief 在程序目录中查找可执行文件
     * @param exe_name 可执行文件名
     * @return 找到的路径，未找到返回空
     */
    std::string find_in_program_dir(const std::string& exe_name);
    
    /**
     * @brief 解析进度信息
     * @param line FFmpeg 输出行
     * @param total_duration 总时长（用于计算百分比）
     * @return 解析出的进度信息
     */
    std::optional<ProgressInfo> parse_progress(
        const std::string& line,
        double total_duration = 0.0
    );
    
    /**
     * @brief 解析时间字符串（HH:MM:SS.ms）
     * @param time_str 时间字符串
     * @return 时间（秒）
     */
    double parse_time(const std::string& time_str);
    
    /**
     * @brief 执行 FFprobe 命令
     * @param args FFprobe 参数
     * @return 输出结果
     */
    std::string execute_ffprobe(const std::vector<std::string>& args);
    
    /**
     * @brief 执行任务并监控进度
     * @param args FFmpeg 参数
     * @param input_file 输入文件（用于获取时长）
     * @return 任务结果
     */
    TaskResult execute_with_progress(
        const std::vector<std::string>& args,
        const std::string& input_file = ""
    );
    
    std::string ffmpeg_path_;            ///< FFmpeg 可执行文件路径
    std::string ffprobe_path_;           ///< FFprobe 可执行文件路径
    std::mutex mutex_;                   ///< 互斥锁
    std::atomic<bool> cancel_flag_{false}; ///< 取消标志
    
    ProgressCallback progress_callback_; ///< 进度回调
    OutputCallback output_callback_;     ///< 输出回调
    OutputCallback error_callback_;      ///< 错误回调
};

namespace detail {

/**
 * @brief 获取路径分隔符
 * @return 路径分隔符
 */
char get_path_separator();

/**
 * @brief 检查可执行文件是否存在
 * @param path 文件路径
 * @return 是否存在
 */
bool is_executable_exists(const std::filesystem::path& path);

/**
 * @brief 格式化时间字符串
 * @param seconds 秒数
 * @return 时间字符串（HH:MM:SS.ms）
 */
std::string format_time(double seconds);

/**
 * @brief 转义路径（处理空格等特殊字符）
 * @param path 原始路径
 * @return 转义后的路径
 */
std::string escape_path(const std::string& path);

} // namespace detail

} // namespace ffmpeg
