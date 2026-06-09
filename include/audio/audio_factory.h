#pragma once

/**
 * @file audio_factory.h
 * @brief 音频后端工厂与注册中心
 *
 * 实现基于单例的音频后端注册中心（audio_backend_registry），
 * 以及通过静态全局对象自动注册后端的辅助类（audio_backend_auto_register）。
 *
 * ## 工作流程
 *
 * 1. 各后端在各自的 .cpp 源文件中定义静态 audio_backend_auto_register 全局实例
 * 2. 程序启动时，静态初始化阶段自动调用注册函数
 * 3. audio_factory 通过 audio_backend_registry 查询并创建对应后端的 audio_system 实例
 *
 * 此机制使得新增后端只需添加源文件，无需修改注册中心代码。
 *
 * @see audio::audio_backend_registry
 * @see audio::audio_backend_auto_register
 * @see audio::audio_factory
 */

#include "audio_types.h"
#include "audio_interface.h"
#include <memory>
#include <unordered_map>
#include <functional>
#include <mutex>

namespace audio {

    // ========== 音频后端注册中心 ==========

    /**
     * @brief 音频后端注册中心（单例）
     *
     * 管理音频后端的自动注册和创建。各后端（SDL2、OpenAL等）通过
     * audio_backend_auto_register 的静态全局实例自动注册到此类中。
     *
     * @warning clear() 方法会移除所有已注册的后端工厂，通常在进程退出
     * 时由静态析构调用。在运行时调用 clear() 将导致所有后端创建失败，
     * 除非重新注册。
     */
    class audio_backend_registry {
    public:
        // 音频系统创建器类型
        using audio_system_creator = std::function<std::unique_ptr<audio_system>()>;

        /**
         * @brief 获取单例实例
         */
        static audio_backend_registry& instance() {
            static audio_backend_registry registry;
            return registry;
        }

        /**
         * @brief 注册一个音频后端工厂
         * @param type    后端类型（sdl2、openal 等）
         * @param creator 该后端的 audio_system 工厂函数
         *
         * 同一后端类型只能注册一次，重复注册将被忽略。
         * 通常由 audio_backend_auto_register 的静态全局实例自动调用。
         */
        void register_backend(audio_backend_type type, audio_system_creator creator) {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_creators.find(type) == m_creators.end()) {
                m_creators[type] = std::move(creator);
            }
        }

        /**
         * @brief 检查指定后端是否已注册
         * @param type 后端类型
         * @return true 已注册；false 未注册
         */
        bool is_backend_registered(audio_backend_type type) const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_creators.find(type) != m_creators.end();
        }

        /**
         * @brief 创建指定后端的音频系统
         * @param type 后端类型
         * @return 新创建的 audio_system 实例
         * @throws audio_error 若指定后端未注册
         */
        std::unique_ptr<audio_system> create_system(audio_backend_type type) {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_creators.find(type);
            if (it != m_creators.end()) {
                return it->second();
            }
            throw audio_error("未注册的音频后端类型: " + to_string(type));
        }

        /**
         * @brief 获取所有已注册的后端类型列表
         * @return 包含所有已注册后端类型的 vector
         */
        std::vector<audio_backend_type> get_registered_types() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            std::vector<audio_backend_type> types;
            types.reserve(m_creators.size());
            for (const auto& pair : m_creators) {
                types.push_back(pair.first);
            }
            return types;
        }

        /**
         * @brief 清空所有已注册的后端工厂
         * @warning 此操作会销毁所有已注册的后端工厂，此后所有
         *          create_system() 调用将抛异常，除非重新注册。
         *          通常在进程退出时由静态析构调用，不建议在运行时调用。
         */
        void clear() {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_creators.clear();
        }

    private:
        audio_backend_registry() = default;
        ~audio_backend_registry() = default;
        audio_backend_registry(const audio_backend_registry&) = delete;
        audio_backend_registry& operator=(const audio_backend_registry&) = delete;

        mutable std::mutex m_mutex;
        std::unordered_map<audio_backend_type, audio_system_creator> m_creators;
    };

    // ========== 音频后端自动注册辅助类 ==========

    /**
     * @brief 音频后端自动注册辅助类
     *
     * 使用静态全局实例实现后端的自动注册。在对应后端的源文件中定义
     * 全局实例即可在程序启动时完成注册：
     *
     * @code
     * // sdl2_audio.cpp
     * static audio_backend_auto_register sdl2_reg(audio_backend_type::sdl2,
     *     []() -> std::unique_ptr<audio_system> { return std::make_unique<sdl2_audio_system>(); });
     * @endcode
     */
    class audio_backend_auto_register {
    public:
        audio_backend_auto_register(audio_backend_type type, audio_backend_registry::audio_system_creator creator) {
            audio_backend_registry::instance().register_backend(type, std::move(creator));
        }
    };

    // ========== 音频工厂类 ==========

    /**
     * @brief 音频工厂类
     *
     * 提供统一的音频系统创建接口。
     * 支持根据配置自动选择合适的后端。
     */
    class audio_factory {
    public:
        /**
         * @brief 创建指定后端的音频系统
         * @param type 后端类型
         * @return 音频系统实例
         * @throws audio_error 若后端未注册
         */
        static std::unique_ptr<audio_system> create(audio_backend_type type) {
            return audio_backend_registry::instance().create_system(type);
        }

        /**
         * @brief 根据配置创建音频系统
         * @param config 音频配置
         * @return 音频系统实例
         * @throws audio_error 若后端未注册
         */
        static std::unique_ptr<audio_system> create(const audio_config& config) {
            auto system = audio_backend_registry::instance().create_system(config.backend);
            if (system && !system->initialize(config)) {
                throw audio_error("音频系统初始化失败", config.backend);
            }
            return system;
        }

        /**
         * @brief 创建默认音频系统（SDL2后端）
         * @return 音频系统实例
         * @throws audio_error 若SDL2后端未注册或初始化失败
         */
        static std::unique_ptr<audio_system> create_default() {
            audio_config config = audio_config::create_default();
            return create(config);
        }

        /**
         * @brief 创建与SDL2窗口兼容的音频系统
         * @return 音频系统实例
         */
        static std::unique_ptr<audio_system> create_for_sdl2_window() {
            audio_config config = audio_config::for_sdl2_window();
            return create(config);
        }

        /**
         * @brief 创建与GLFW窗口兼容的音频系统
         * @return 音频系统实例
         */
        static std::unique_ptr<audio_system> create_for_glfw_window() {
            audio_config config = audio_config::for_glfw_window();
            return create(config);
        }

        /**
         * @brief 检查指定后端是否可用
         * @param type 后端类型
         * @return true 可用；false 不可用
         */
        static bool is_backend_available(audio_backend_type type) {
            return audio_backend_registry::instance().is_backend_registered(type);
        }

        /**
         * @brief 获取所有可用的后端类型
         * @return 后端类型列表
         */
        static std::vector<audio_backend_type> get_available_backends() {
            return audio_backend_registry::instance().get_registered_types();
        }
    };

    // ========== 全局音频系统管理器 ==========

    /**
     * @brief 全局音频系统管理器
     *
     * 提供全局音频系统实例的访问。
     * 适用于简单的单音频系统场景。
     */
    class audio_manager {
    public:
        /**
         * @brief 获取单例实例
         */
        static audio_manager& instance() {
            static audio_manager mgr;
            return mgr;
        }

        /**
         * @brief 初始化全局音频系统
         * @param config 音频配置
         * @return 初始化是否成功
         */
        bool initialize(const audio_config& config) {
            if (m_system && m_system->is_initialized()) {
                return true;  // 已初始化
            }
            try {
                m_system = audio_factory::create(config);
                return m_system && m_system->is_initialized();
            } catch (const audio_error&) {
                return false;
            }
        }

        /**
         * @brief 使用默认配置初始化
         * @return 初始化是否成功
         */
        bool initialize_default() {
            return initialize(audio_config::create_default());
        }

        /**
         * @brief 关闭全局音频系统
         */
        void shutdown() {
            if (m_system) {
                m_system->shutdown();
                m_system.reset();
            }
        }

        /**
         * @brief 获取音频系统
         * @return 音频系统指针（可能为nullptr）
         */
        audio_system* get_system() {
            return m_system.get();
        }

        /**
         * @brief 检查是否已初始化
         */
        bool is_initialized() const {
            return m_system && m_system->is_initialized();
        }

        // ===== 便捷方法（直接转发到audio_system） =====

        /**
         * @brief 播放音频文件
         */
        int play_sound(const std::string& file_path, float volume = 1.0f, bool loop = false) {
            if (m_system) {
                return m_system->play_sound(file_path, volume, loop);
            }
            return -1;
        }

        /**
         * @brief 停止音频
         */
        void stop_sound(int clip_id) {
            if (m_system) {
                m_system->stop_sound(clip_id);
            }
        }

        /**
         * @brief 设置主音量
         */
        void set_master_volume(float volume) {
            if (m_system) {
                m_system->set_master_volume(volume);
            }
        }

        /**
         * @brief 获取主音量
         */
        float get_master_volume() const {
            if (m_system) {
                return m_system->get_master_volume();
            }
            return 0.0f;
        }

    private:
        audio_manager() = default;
        ~audio_manager() = default;
        audio_manager(const audio_manager&) = delete;
        audio_manager& operator=(const audio_manager&) = delete;

        std::unique_ptr<audio_system> m_system;
    };

} // namespace audio
