#pragma once

/**
 * @file audio_interface.h
 * @brief 音频模块抽象接口
 *
 * 定义音频系统的抽象接口，包括：
 * - audio_clip：音频片段接口（加载、存储音频数据）
 * - audio_device：音频设备接口（播放、录音）
 * - audio_mixer：音频混音器接口（多轨道混音）
 * - audio_system：音频系统顶层接口
 *
 * 设计原则：
 * - 高内聚低耦合：各接口职责单一
 * - 黑盒调用：用户无需了解具体实现细节
 * - 工厂模式：通过工厂创建具体实现实例
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../config.hpp"
#include "audio_types.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace audio {

// ------------------------------------------------------------------------------
// 前向声明
// ------------------------------------------------------------------------------

class audio_clip;
class audio_device;
class audio_mixer;

// ------------------------------------------------------------------------------
// 回调类型定义
// ------------------------------------------------------------------------------

/**
 * @brief 音频播放完成回调
 * @param clip_id 音频片段 ID
 */
using playback_complete_callback = std::function<void(int clip_id)>;

/**
 * @brief 音频数据请求回调（用于流式播放）
 * @param buffer 输出缓冲区
 * @param requested_bytes 请求的字节数
 * @return 实际写入的字节数
 */
using audio_data_callback = std::function<size_t(uint8_t* buffer, size_t requested_bytes)>;

// ------------------------------------------------------------------------------
// 音频片段接口
// ------------------------------------------------------------------------------

/**
 * @brief 音频片段抽象接口
 *
 * 代表一段可播放的音频数据。
 * 支持从文件加载、从内存数据创建或从回调流式创建。
 */
class DSWY_API audio_clip {
public:
    virtual ~audio_clip() = default;

    // 加载与创建

    /**
     * @brief 从文件加载音频
     * @param file_path 音频文件路径
     * @return 加载是否成功
     */
    virtual bool load_from_file(const std::string& file_path) = 0;

    /**
     * @brief 从内存数据创建音频
     * @param data 音频数据
     * @return 创建是否成功
     */
    virtual bool load_from_data(const audio_data& data) = 0;

    /**
     * @brief 从回调函数创建流式音频
     * @param callback 数据请求回调
     * @param spec 音频规格
     * @return 创建是否成功
     */
    virtual bool load_from_callback(audio_data_callback callback, const audio_spec& spec) = 0;

    // 属性访问

    /**
     * @brief 获取音频时长（秒）
     */
    virtual double get_duration() const = 0;

    /**
     * @brief 获取当前播放位置（秒）
     */
    virtual double get_position() const = 0;

    /**
     * @brief 设置播放位置
     * @param position 目标位置（秒）
     */
    virtual void set_position(double position) = 0;

    /**
     * @brief 获取音频规格
     */
    virtual audio_spec get_spec() const = 0;

    /**
     * @brief 获取音量（0.0 ~ 1.0）
     */
    virtual float get_volume() const = 0;

    /**
     * @brief 设置音量
     * @param volume 音量值（0.0 ~ 1.0）
     */
    virtual void set_volume(float volume) = 0;

    /**
     * @brief 获取音频片段 ID
     */
    virtual int get_id() const = 0;

    /**
     * @brief 检查是否有效
     */
    virtual bool is_valid() const = 0;

    // 播放控制

    /**
     * @brief 播放
     */
    virtual void play() = 0;

    /**
     * @brief 暂停
     */
    virtual void pause() = 0;

    /**
     * @brief 停止
     */
    virtual void stop() = 0;

    /**
     * @brief 获取播放状态
     */
    virtual audio_state get_state() const = 0;

    /**
     * @brief 检查是否正在播放
     */
    virtual bool is_playing() const = 0;

    /**
     * @brief 设置循环播放
     * @param loop 是否循环
     */
    virtual void set_loop(bool loop) = 0;

    /**
     * @brief 检查是否循环播放
     */
    virtual bool is_looping() const = 0;

    /**
     * @brief 设置播放完成回调
     */
    virtual void set_complete_callback(playback_complete_callback callback) = 0;
};

// ------------------------------------------------------------------------------
// 音频设备接口
// ------------------------------------------------------------------------------

/**
 * @brief 音频设备抽象接口
 *
 * 代表音频输出或输入设备，负责音频的播放和录音。
 */
class DSWY_API audio_device {
public:
    virtual ~audio_device() = default;

    // 初始化与关闭

    /**
     * @brief 初始化音频设备
     * @param config 音频配置
     * @return 初始化是否成功
     */
    virtual bool initialize(const audio_config& config) = 0;

    /**
     * @brief 关闭音频设备
     */
    virtual void shutdown() = 0;

    /**
     * @brief 检查是否已初始化
     */
    virtual bool is_initialized() const = 0;

    /**
     * @brief 获取后端类型
     */
    virtual audio_backend_type get_backend_type() const = 0;

    /**
     * @brief 获取关联的窗口框架
     */
    virtual window_framework get_window_framework() const = 0;

    // 设备信息

    /**
     * @brief 获取所有可用输出设备
     */
    virtual std::vector<audio_device_info> get_output_devices() = 0;

    /**
     * @brief 获取所有可用输入设备
     */
    virtual std::vector<audio_device_info> get_input_devices() = 0;

    /**
     * @brief 获取当前输出设备信息
     */
    virtual audio_device_info get_current_output_device() const = 0;

    /**
     * @brief 设置输出设备
     * @param device_name 设备名称
     * @return 设置是否成功
     */
    virtual bool set_output_device(const std::string& device_name) = 0;

    // 音频片段管理

    /**
     * @brief 创建音频片段
     * @return 音频片段指针
     */
    virtual std::unique_ptr<audio_clip> create_clip() = 0;

    /**
     * @brief 从文件创建音频片段
     * @param file_path 文件路径
     * @return 音频片段指针（失败返回 nullptr）
     */
    virtual std::unique_ptr<audio_clip> create_clip_from_file(const std::string& file_path) = 0;

    // 全局控制

    /**
     * @brief 获取主音量
     */
    virtual float get_master_volume() const = 0;

    /**
     * @brief 设置主音量
     * @param volume 音量值（0.0 ~ 1.0）
     */
    virtual void set_master_volume(float volume) = 0;

    /**
     * @brief 暂停所有音频
     */
    virtual void pause_all() = 0;

    /**
     * @brief 恢复所有音频
     */
    virtual void resume_all() = 0;

    /**
     * @brief 停止所有音频
     */
    virtual void stop_all() = 0;

    // 音频规格

    /**
     * @brief 获取输出音频规格
     */
    virtual audio_spec get_output_spec() const = 0;

    /**
     * @brief 检查是否支持指定音频规格
     * @param spec 音频规格
     */
    virtual bool is_spec_supported(const audio_spec& spec) const = 0;
};

// ------------------------------------------------------------------------------
// 音频混音器接口
// ------------------------------------------------------------------------------

/**
 * @brief 音频混音器抽象接口
 *
 * 支持多轨道音频混音播放。
 * 每个轨道可以独立控制音量、播放状态等。
 */
class DSWY_API audio_mixer {
public:
    virtual ~audio_mixer() = default;

    // 轨道管理

    /**
     * @brief 创建新轨道
     * @return 轨道 ID
     */
    virtual int create_track() = 0;

    /**
     * @brief 删除轨道
     * @param track_id 轨道 ID
     */
    virtual void remove_track(int track_id) = 0;

    /**
     * @brief 获取轨道数量
     */
    virtual int get_track_count() const = 0;

    // 轨道控制

    /**
     * @brief 在指定轨道播放音频
     * @param track_id 轨道 ID
     * @param clip 音频片段
     * @return 播放是否成功
     */
    virtual bool play_on_track(int track_id, audio_clip* clip) = 0;

    /**
     * @brief 暂停指定轨道
     */
    virtual void pause_track(int track_id) = 0;

    /**
     * @brief 恢复指定轨道
     */
    virtual void resume_track(int track_id) = 0;

    /**
     * @brief 停止指定轨道
     */
    virtual void stop_track(int track_id) = 0;

    /**
     * @brief 设置轨道音量
     * @param track_id 轨道 ID
     * @param volume 音量值（0.0 ~ 1.0）
     */
    virtual void set_track_volume(int track_id, float volume) = 0;

    /**
     * @brief 获取轨道音量
     */
    virtual float get_track_volume(int track_id) const = 0;

    /**
     * @brief 检查轨道是否正在播放
     */
    virtual bool is_track_playing(int track_id) const = 0;

    // 全局控制

    /**
     * @brief 设置全局音量
     */
    virtual void set_global_volume(float volume) = 0;

    /**
     * @brief 获取全局音量
     */
    virtual float get_global_volume() const = 0;

    /**
     * @brief 暂停所有轨道
     */
    virtual void pause_all() = 0;

    /**
     * @brief 恢复所有轨道
     */
    virtual void resume_all() = 0;

    /**
     * @brief 停止所有轨道
     */
    virtual void stop_all() = 0;
};

// ------------------------------------------------------------------------------
// 音频系统接口
// ------------------------------------------------------------------------------

/**
 * @brief 音频系统抽象接口
 *
 * 顶层音频系统接口，整合设备、混音器等功能，提供黑盒调用入口。
 */
class DSWY_API audio_system {
public:
    virtual ~audio_system() = default;

    // 初始化

    /**
     * @brief 初始化音频系统
     * @param config 音频配置
     * @return 初始化是否成功
     */
    virtual bool initialize(const audio_config& config) = 0;

    /**
     * @brief 关闭音频系统
     */
    virtual void shutdown() = 0;

    /**
     * @brief 检查是否已初始化
     */
    virtual bool is_initialized() const = 0;

    // 设备访问

    /**
     * @brief 获取音频设备
     */
    virtual audio_device* get_device() = 0;

    // 混音器访问

    /**
     * @brief 获取混音器
     */
    virtual audio_mixer* get_mixer() = 0;

    // 便捷方法

    /**
     * @brief 播放音频文件（快捷方式）
     * @param file_path 文件路径
     * @param volume 音量（默认 1.0）
     * @param loop 是否循环（默认 false）
     * @return 音频片段 ID（失败返回 -1）
     */
    virtual int play_sound(const std::string& file_path, float volume = 1.0f, bool loop = false) = 0;

    /**
     * @brief 停止指定音频
     * @param clip_id 音频片段 ID
     */
    virtual void stop_sound(int clip_id) = 0;

    /**
     * @brief 设置主音量
     */
    virtual void set_master_volume(float volume) = 0;

    /**
     * @brief 获取主音量
     */
    virtual float get_master_volume() const = 0;

    // 后端信息

    /**
     * @brief 获取后端类型
     */
    virtual audio_backend_type get_backend_type() const = 0;

    /**
     * @brief 获取关联的窗口框架
     */
    virtual window_framework get_window_framework() const = 0;
};

} // namespace audio
