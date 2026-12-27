#pragma once

/**
 * @file sdl2_audio.h
 * @brief SDL2 音频后端实现声明
 *
 * 声明基于 SDL2 与 SDL2_mixer 的音频后端类：
 * - sdl2_audio_clip：SDL2 音频片段实现
 * - sdl2_audio_device：SDL2 音频设备实现
 * - sdl2_audio_mixer：SDL2 混音器实现
 * - sdl2_audio_system：SDL2 音频系统实现
 *
 * 实现位于 src/audio/sdl2/sdl2_audio.cpp，仅当构建时同时找到 SDL2 与
 * SDL2_mixer 才编入 dswy_audio，并公开定义 DSWY_AUDIO_HAS_SDL2=1。
 * 本头文件依赖 SDL2 与 SDL2_mixer 头文件；未编入 SDL2 后端时不要包含它。
 *
 * 兼容性说明：
 * - SDL2 窗口：原生支持，SDL_Init 已包含 SDL_INIT_AUDIO
 * - GLFW 窗口：需要单独初始化 SDL 音频子系统
 * - 无窗口：独立初始化 SDL 音频子系统
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"
#include "../audio_interface.h"
#include "../audio_factory.h"

#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// 模块条件宏：DSWY_AUDIO_HAS_SDL2 为规范名；旧名 MYLIB_AUDIO_HAS_SDL2 可反向启用
#if defined(MYLIB_AUDIO_HAS_SDL2) && !defined(DSWY_AUDIO_HAS_SDL2)
#  define DSWY_AUDIO_HAS_SDL2 1
#endif
#if defined(DSWY_AUDIO_HAS_SDL2) && !defined(MYLIB_AUDIO_HAS_SDL2)
#  define MYLIB_AUDIO_HAS_SDL2 1
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace audio {

/**
 * @brief 登记 SDL2 音频后端工厂（幂等）
 *
 * 由音频后端自动注册静态实例、register_builtin_backends() 与注册中心
 * 惰性登记路径调用；register_backend 对重复登记直接忽略。
 */
DSWY_API void register_sdl2_audio_backend();

// ------------------------------------------------------------------------------
// SDL2 音频片段实现
// ------------------------------------------------------------------------------

/**
 * @brief SDL2 音频片段实现
 *
 * 封装 SDL_mixer 的 Mix_Chunk 和 Mix_Music。
 */
class DSWY_API sdl2_audio_clip : public audio_clip {
public:
    sdl2_audio_clip();
    ~sdl2_audio_clip() override;

    bool load_from_file(const std::string& file_path) override;
    bool load_from_data(const audio_data& data) override;
    bool load_from_callback(audio_data_callback callback, const audio_spec& spec) override;

    double get_duration() const override;
    double get_position() const override;
    void set_position(double position) override;
    audio_spec get_spec() const override;
    float get_volume() const override;
    void set_volume(float volume) override;
    int get_id() const override;
    bool is_valid() const override;

    void play() override;
    void pause() override;
    void stop() override;
    audio_state get_state() const override;
    bool is_playing() const override;
    void set_loop(bool loop) override;
    bool is_looping() const override;
    void set_complete_callback(playback_complete_callback callback) override;

    // SDL2 特有方法

    /**
     * @brief 获取 SDL_mixer 音效指针
     */
    Mix_Chunk* get_chunk() const { return chunk_; }

    /**
     * @brief 获取 SDL_mixer 音乐指针
     */
    Mix_Music* get_music() const { return music_; }

    /**
     * @brief 获取播放通道
     */
    int get_channel() const { return channel_; }

    /**
     * @brief 检查是否为音乐类型
     */
    bool is_music() const { return is_music_; }

    /**
     * @brief 触发播放完成回调
     */
    void on_playback_complete();

private:
    /**
     * @brief 计算音效时长
     */
    static double calculate_chunk_duration(Mix_Chunk* chunk);

    int id_ = -1;                               // 音频片段 ID
    Mix_Chunk* chunk_ = nullptr;                // SDL_mixer 音效
    Mix_Music* music_ = nullptr;                // SDL_mixer 音乐
    int channel_ = -1;                          // 播放通道
    bool is_music_ = false;                     // 是否为音乐类型
    bool loop_ = false;                         // 是否循环播放
    float volume_ = 1.0f;                       // 音量
    double duration_ = 0.0;                     // 时长
    audio_state state_ = audio_state::stopped;  // 播放状态
    audio_spec spec_;                           // 音频规格
    playback_complete_callback complete_callback_;  // 播放完成回调
};

// ------------------------------------------------------------------------------
// SDL2 音频设备实现
// ------------------------------------------------------------------------------

/**
 * @brief SDL2 音频设备实现
 */
class DSWY_API sdl2_audio_device : public audio_device {
public:
    sdl2_audio_device() = default;
    ~sdl2_audio_device() override;

    bool initialize(const audio_config& config) override;
    void shutdown() override;
    bool is_initialized() const override;
    audio_backend_type get_backend_type() const override;
    window_framework get_window_framework() const override;

    std::vector<audio_device_info> get_output_devices() override;
    std::vector<audio_device_info> get_input_devices() override;
    audio_device_info get_current_output_device() const override;
    bool set_output_device(const std::string& device_name) override;

    std::unique_ptr<audio_clip> create_clip() override;
    std::unique_ptr<audio_clip> create_clip_from_file(const std::string& file_path) override;

    float get_master_volume() const override;
    void set_master_volume(float volume) override;
    void pause_all() override;
    void resume_all() override;
    void stop_all() override;

    audio_spec get_output_spec() const override;
    bool is_spec_supported(const audio_spec& spec) const override;

private:
    /**
     * @brief SDL 采样格式转音频格式
     */
    static audio_format sdl_format_to_audio_format(Uint16 sdl_format);

    /**
     * @brief 通道播放完成回调
     */
    static void channel_finished_callback(int channel);

    /**
     * @brief 音乐播放完成回调
     */
    static void music_finished_callback();

    bool initialized_ = false;
    bool owns_sdl_audio_ = false;
    audio_config config_;
    window_framework window_framework_ = window_framework::none;
    float master_volume_ = 1.0f;
};

// ------------------------------------------------------------------------------
// SDL2 混音器实现
// ------------------------------------------------------------------------------

/**
 * @brief SDL2 混音器实现
 */
class DSWY_API sdl2_audio_mixer : public audio_mixer {
public:
    sdl2_audio_mixer() = default;
    ~sdl2_audio_mixer() override;

    int create_track() override;
    void remove_track(int track_id) override;
    int get_track_count() const override;

    bool play_on_track(int track_id, audio_clip* clip) override;
    void pause_track(int track_id) override;
    void resume_track(int track_id) override;
    void stop_track(int track_id) override;
    void set_track_volume(int track_id, float volume) override;
    float get_track_volume(int track_id) const override;
    bool is_track_playing(int track_id) const override;

    void set_global_volume(float volume) override;
    float get_global_volume() const override;
    void pause_all() override;
    void resume_all() override;
    void stop_all() override;

private:
    // 轨道信息
    struct TrackInfo {
        audio_clip* clip_ = nullptr;  // 当前播放的音频片段
        float volume_ = 1.0f;         // 轨道音量
        bool playing_ = false;        // 是否正在播放
    };

    mutable std::mutex mutex_;
    std::unordered_map<int, TrackInfo> tracks_;
    int next_track_id_ = 0;
    float global_volume_ = 1.0f;
};

// ------------------------------------------------------------------------------
// SDL2 音频系统实现
// ------------------------------------------------------------------------------

/**
 * @brief SDL2 音频系统实现
 *
 * 整合设备、混音器，提供顶层音频管理。
 */
class DSWY_API sdl2_audio_system : public audio_system {
public:
    sdl2_audio_system();
    ~sdl2_audio_system() override;

    bool initialize(const audio_config& config) override;
    void shutdown() override;
    bool is_initialized() const override;

    audio_device* get_device() override;
    audio_mixer* get_mixer() override;

    int play_sound(const std::string& file_path, float volume, bool loop) override;
    void stop_sound(int clip_id) override;
    void set_master_volume(float volume) override;
    float get_master_volume() const override;

    audio_backend_type get_backend_type() const override;
    window_framework get_window_framework() const override;

private:
    /**
     * @brief 停止所有活动音频
     */
    void stop_all_sounds();

    bool initialized_ = false;
    audio_config config_;
    std::unique_ptr<sdl2_audio_device> device_;
    std::unique_ptr<sdl2_audio_mixer> mixer_;

    mutable std::mutex mutex_;
    std::unordered_map<int, std::unique_ptr<audio_clip>> active_clips_;
};

} // namespace audio
