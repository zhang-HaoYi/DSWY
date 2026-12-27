#pragma once

/**
 * @file audio_factory.h
 * @brief 音频后端工厂与注册中心
 *
 * 实现基于单例的音频后端注册中心（audio_backend_registry），
 * 以及通过静态全局对象自动注册后端的辅助类（audio_backend_auto_register）。
 *
 * 工作流程：
 * 1. 各后端在各自的实现文件中定义静态 audio_backend_auto_register 全局实例，
 *    或提供显式登记函数（SDL2 后端的登记函数为 register_sdl2_audio_backend）；
 * 2. 程序启动时，静态初始化阶段自动调用注册函数；首次访问注册中心时
 *    本库还会惰性登记随库编译进来的内置后端，静态库链接下同样可靠；
 * 3. audio_factory 通过 audio_backend_registry 查询并创建对应后端的 audio_system 实例。
 *
 * 此机制使得新增后端只需添加实现文件，无需修改注册中心代码。
 *
 * @see audio::audio_backend_registry
 * @see audio::audio_backend_auto_register
 * @see audio::audio_factory
 * @see audio::register_builtin_backends
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../config.hpp"
#include "audio_interface.h"
#include "audio_types.h"

#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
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
// 内置后端登记
// ------------------------------------------------------------------------------

/**
 * @brief 登记随本库编译进来的内置音频后端
 *
 * 当前仅 SDL2 后端（构建时找到 SDL2 与 SDL2_mixer 才编入）。
 * 幂等：已登记时 register_backend 忽略重复登记；可重复调用。
 * 未编入任何内置后端时为空操作，工厂创建将抛出 audio_error。
 * 用于 audio_backend_registry::clear() 之后手工恢复内置后端。
 */
DSWY_API void register_builtin_backends();

// ------------------------------------------------------------------------------
// 音频后端注册中心
// ------------------------------------------------------------------------------

/**
 * @brief 音频后端注册中心（单例）
 *
 * 管理音频后端的自动注册和创建。各后端（SDL2、OpenAL 等）通过
 * audio_backend_auto_register 的静态全局实例或显式登记函数自动注册到此类中。
 * 注册中心首次被用于查询或创建时，会惰性登记本库内置后端。
 *
 * 注意：clear() 方法会移除所有已注册的后端工厂。在运行时调用 clear() 将导致
 * 所有后端创建失败，除非重新登记（内置后端可调用 register_builtin_backends() 恢复）。
 */
class DSWY_API audio_backend_registry {
public:
    // 音频系统创建器类型
    using audio_system_creator = std::function<std::unique_ptr<audio_system>()>;

    /**
     * @brief 获取单例实例
     */
    static audio_backend_registry& instance();

    /**
     * @brief 注册一个音频后端工厂
     * @param type    后端类型（sdl2、openal 等）
     * @param creator 该后端的 audio_system 工厂函数
     *
     * 同一后端类型只能注册一次，重复注册将被忽略。
     * 通常由 audio_backend_auto_register 的静态全局实例自动调用。
     */
    void register_backend(audio_backend_type type, audio_system_creator creator);

    /**
     * @brief 检查指定后端是否已注册
     * @param type 后端类型
     * @return true 已注册；false 未注册
     */
    bool is_backend_registered(audio_backend_type type) const;

    /**
     * @brief 创建指定后端的音频系统
     * @param type 后端类型
     * @return 新创建的 audio_system 实例（未初始化）
     * @throws audio_error 若指定后端未注册或工厂函数为空
     */
    std::unique_ptr<audio_system> create_system(audio_backend_type type);

    /**
     * @brief 获取所有已注册的后端类型列表
     * @return 包含所有已注册后端类型的 vector（顺序未作保证）
     */
    std::vector<audio_backend_type> get_registered_types() const;

    /**
     * @brief 清空所有已注册的后端工厂
     *
     * 此操作会销毁所有已注册的后端工厂，此后所有 create_system() 调用将抛异常，
     * 除非重新注册。通常在进程退出时由静态析构调用，不建议在运行时调用。
     */
    void clear();

private:
    audio_backend_registry() = default;
    ~audio_backend_registry() = default;
    audio_backend_registry(const audio_backend_registry&) = delete;
    audio_backend_registry& operator=(const audio_backend_registry&) = delete;

    mutable std::mutex mutex_;
    std::unordered_map<audio_backend_type, audio_system_creator> creators_;
};

// ------------------------------------------------------------------------------
// 音频后端自动注册辅助类
// ------------------------------------------------------------------------------

/**
 * @brief 音频后端自动注册辅助类
 *
 * 使用静态全局实例实现后端的自动注册。在对应后端的实现文件中定义
 * 全局实例即可在程序启动时完成注册。示例：
 *
 * @code
 * static audio::audio_backend_auto_register sdl2_reg(
 *     audio::audio_backend_type::sdl2,
 *     []() -> std::unique_ptr<audio::audio_system> {
 *         return std::make_unique<audio::sdl2_audio_system>();
 *     });
 * @endcode
 */
class DSWY_API audio_backend_auto_register {
public:
    audio_backend_auto_register(audio_backend_type type, audio_backend_registry::audio_system_creator creator);
};

// ------------------------------------------------------------------------------
// 音频工厂类
// ------------------------------------------------------------------------------

/**
 * @brief 音频工厂类
 *
 * 提供统一的音频系统创建接口。支持根据配置自动选择合适的后端。
 */
class DSWY_API audio_factory {
public:
    /**
     * @brief 创建指定后端的音频系统（不初始化）
     * @param type 后端类型
     * @return 音频系统实例
     * @throws audio_error 若后端未注册
     */
    static std::unique_ptr<audio_system> create(audio_backend_type type);

    /**
     * @brief 根据配置创建并初始化音频系统
     * @param config 音频配置，config.backend 决定后端类型
     * @return 已初始化的音频系统实例
     * @throws audio_error 若后端未注册或初始化失败
     */
    static std::unique_ptr<audio_system> create(const audio_config& config);

    /**
     * @brief 创建默认音频系统（SDL2 后端，使用默认配置初始化）
     * @return 音频系统实例
     * @throws audio_error 若 SDL2 后端未注册或初始化失败
     */
    static std::unique_ptr<audio_system> create_default();

    /**
     * @brief 创建与 SDL2 窗口兼容的音频系统
     * @return 音频系统实例
     */
    static std::unique_ptr<audio_system> create_for_sdl2_window();

    /**
     * @brief 创建与 GLFW 窗口兼容的音频系统
     * @return 音频系统实例
     */
    static std::unique_ptr<audio_system> create_for_glfw_window();

    /**
     * @brief 检查指定后端是否可用
     * @param type 后端类型
     * @return true 可用；false 不可用
     */
    static bool is_backend_available(audio_backend_type type);

    /**
     * @brief 获取所有可用的后端类型
     * @return 后端类型列表
     */
    static std::vector<audio_backend_type> get_available_backends();
};

// ------------------------------------------------------------------------------
// 全局音频系统管理器
// ------------------------------------------------------------------------------

/**
 * @brief 全局音频系统管理器
 *
 * 提供全局音频系统实例的访问，适用于简单的单音频系统场景。
 */
class DSWY_API audio_manager {
public:
    /**
     * @brief 获取单例实例
     */
    static audio_manager& instance();

    /**
     * @brief 初始化全局音频系统
     * @param config 音频配置
     * @return 初始化是否成功
     */
    bool initialize(const audio_config& config);

    /**
     * @brief 使用默认配置初始化
     * @return 初始化是否成功
     */
    bool initialize_default();

    /**
     * @brief 关闭全局音频系统
     */
    void shutdown();

    /**
     * @brief 获取音频系统
     * @return 音频系统指针（可能为 nullptr）
     */
    audio_system* get_system();

    /**
     * @brief 检查是否已初始化
     */
    bool is_initialized() const;

    // 便捷方法（直接转发到 audio_system）

    /**
     * @brief 播放音频文件
     */
    int play_sound(const std::string& file_path, float volume = 1.0f, bool loop = false);

    /**
     * @brief 停止音频
     */
    void stop_sound(int clip_id);

    /**
     * @brief 设置主音量
     */
    void set_master_volume(float volume);

    /**
     * @brief 获取主音量
     */
    float get_master_volume() const;

private:
    audio_manager() = default;
    ~audio_manager() = default;
    audio_manager(const audio_manager&) = delete;
    audio_manager& operator=(const audio_manager&) = delete;

    std::unique_ptr<audio_system> system_;
};

} // namespace audio
