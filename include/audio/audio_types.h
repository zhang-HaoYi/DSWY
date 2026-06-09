#pragma once

/**
 * @file audio_types.h
 * @brief 音频模块类型定义
 *
 * 定义音频模块使用的枚举类型、结构体和异常类。
 * 支持多种音频后端（SDL2、OpenAL等）和多种音频格式。
 */

#include <string>
#include <vector>
#include <cstdint>
#include <stdexcept>

namespace audio {

    // ========== 音频后端类型枚举 ==========

    /**
     * @brief 音频后端类型
     *
     * 定义支持的音频后端实现类型。
     * 不同后端可能有不同的初始化要求和兼容性。
     */
    enum class audio_backend_type {
        none,       // 未指定/未知
        sdl2,       // SDL2 音频后端（优先实现）
        openal,     // OpenAL 音频后端（预留）
        wasapi,     // Windows WASAPI（预留）
        coreaudio,  // macOS CoreAudio（预留）
        pulseaudio  // Linux PulseAudio（预留）
    };

    /**
     * @brief 将音频后端类型转换为字符串
     */
    inline std::string to_string(audio_backend_type type) {
        switch (type) {
        case audio_backend_type::sdl2:       return "sdl2";
        case audio_backend_type::openal:     return "openal";
        case audio_backend_type::wasapi:     return "wasapi";
        case audio_backend_type::coreaudio:  return "coreaudio";
        case audio_backend_type::pulseaudio: return "pulseaudio";
        default:                             return "none";
        }
    }

    /**
     * @brief 从字符串解析音频后端类型
     */
    inline audio_backend_type backend_from_string(const std::string& str) {
        if (str == "sdl2")       return audio_backend_type::sdl2;
        if (str == "openal")     return audio_backend_type::openal;
        if (str == "wasapi")     return audio_backend_type::wasapi;
        if (str == "coreaudio")  return audio_backend_type::coreaudio;
        if (str == "pulseaudio") return audio_backend_type::pulseaudio;
        return audio_backend_type::none;
    }

    // ========== 音频格式枚举 ==========

    /**
     * @brief 音频采样格式
     */
    enum class audio_format {
        unknown,    // 未知格式
        u8,         // 8位无符号整数
        s8,         // 8位有符号整数
        u16,        // 16位无符号整数（小端）
        s16,        // 16位有符号整数（小端）
        u16_be,     // 16位无符号整数（大端）
        s16_be,     // 16位有符号整数（大端）
        s32,        // 32位有符号整数（小端）
        s32_be,     // 32位有符号整数（大端）
        f32,        // 32位浮点数（小端）
        f32_be      // 32位浮点数（大端）
    };

    /**
     * @brief 音频文件格式
     */
    enum class audio_file_format {
        unknown,    // 未知格式
        wav,        // WAV 格式
        mp3,        // MP3 格式
        ogg,        // OGG Vorbis 格式
        flac,       // FLAC 格式
        aac,        // AAC 格式
        pcm         // 原始 PCM 数据
    };

    // ========== 音频状态枚举 ==========

    /**
     * @brief 音频播放状态
     */
    enum class audio_state {
        stopped,    // 已停止
        playing,    // 正在播放
        paused      // 已暂停
    };

    // ========== 窗口框架兼容性枚举 ==========

    /**
     * @brief 窗口框架类型（用于兼容性检查）
     *
     * 音频模块需要与不同的窗口框架协同工作，
     * 某些后端可能需要特定的初始化顺序。
     */
    enum class window_framework {
        none,       // 无窗口/独立运行
        sdl2,       // SDL2 窗口框架
        glfw,       // GLFW 窗口框架
        native      // 原生窗口框架
    };

    // ========== 音频配置结构体 ==========

    /**
     * @brief 音频设备规格
     *
     * 描述音频设备的采样率、声道数、采样格式等参数。
     */
    struct audio_spec {
        int sample_rate = 44100;        // 采样率（Hz）
        int channels = 2;               // 声道数（1=单声道，2=立体声）
        audio_format format = audio_format::s16;  // 采样格式
        int buffer_size = 4096;         // 缓冲区大小（字节）

        /**
         * @brief 计算每帧的字节数
         */
        int bytes_per_frame() const {
            int bytes_per_sample = 2;  // 默认16位 = 2字节
            switch (format) {
            case audio_format::u8:
            case audio_format::s8:
                bytes_per_sample = 1;
                break;
            case audio_format::u16:
            case audio_format::s16:
            case audio_format::u16_be:
            case audio_format::s16_be:
                bytes_per_sample = 2;
                break;
            case audio_format::s32:
            case audio_format::s32_be:
            case audio_format::f32:
            case audio_format::f32_be:
                bytes_per_sample = 4;
                break;
            default:
                bytes_per_sample = 2;
                break;
            }
            return bytes_per_sample * channels;
        }

        /**
         * @brief 计算缓冲区可容纳的采样数
         */
        int samples_in_buffer() const {
            return buffer_size / bytes_per_frame();
        }
    };

    /**
     * @brief 音频初始化配置
     *
     * 用于配置音频系统的初始化参数。
     */
    struct audio_config {
        audio_backend_type backend = audio_backend_type::sdl2;  // 音频后端类型
        window_framework framework = window_framework::none;    // 关联的窗口框架
        audio_spec output_spec;                                  // 输出音频规格
        audio_spec input_spec;                                   // 输入音频规格（录音用）
        bool enable_input = false;                              // 是否启用录音功能
        std::string device_name;                                // 指定设备名称（空=默认设备）

        /**
         * @brief 创建默认配置
         */
        static audio_config create_default() {
            audio_config config;
            config.output_spec = audio_spec{};
            config.input_spec.sample_rate = 44100;
            config.input_spec.channels = 1;
            config.input_spec.format = audio_format::s16;
            return config;
        }

        /**
         * @brief 创建与SDL2窗口兼容的配置
         */
        static audio_config for_sdl2_window() {
            audio_config config;
            config.backend = audio_backend_type::sdl2;
            config.framework = window_framework::sdl2;
            return config;
        }

        /**
         * @brief 创建与GLFW窗口兼容的配置
         */
        static audio_config for_glfw_window() {
            audio_config config;
            config.backend = audio_backend_type::sdl2;  // GLFW可以使用SDL2音频
            config.framework = window_framework::glfw;
            return config;
        }
    };

    // ========== 音频数据结构体 ==========

    /**
     * @brief 音频数据容器
     *
     * 存储音频采样数据和元信息。
     */
    struct audio_data {
        std::vector<uint8_t> samples;   // 音频采样数据（原始字节）
        audio_spec spec;                // 音频规格
        double duration = 0.0;          // 时长（秒）
        audio_file_format format = audio_file_format::unknown;  // 原始文件格式

        /**
         * @brief 检查数据是否有效
         */
        bool is_valid() const {
            return !samples.empty() && spec.sample_rate > 0 && spec.channels > 0;
        }

        /**
         * @brief 获取采样总数
         */
        size_t total_samples() const {
            if (spec.bytes_per_frame() == 0) return 0;
            return samples.size() / spec.bytes_per_frame();
        }

        /**
         * @brief 清空数据
         */
        void clear() {
            samples.clear();
            duration = 0.0;
        }
    };

    // ========== 音频设备信息结构体 ==========

    /**
     * @brief 音频设备信息
     */
    struct audio_device_info {
        std::string name;               // 设备名称
        bool is_default = false;        // 是否为默认设备
        bool is_input = false;          // 是否为输入设备
        audio_spec spec;                // 设备支持的音频规格
    };

    // ========== 音频异常类 ==========

    /**
     * @brief 音频异常类
     */
    class audio_error : public std::runtime_error {
    public:
        explicit audio_error(const std::string& message)
            : std::runtime_error(message) {}

        audio_error(const std::string& message, audio_backend_type backend)
            : std::runtime_error("[" + to_string(backend) + "] " + message) {}
    };

} // namespace audio
