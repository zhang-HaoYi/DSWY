#pragma once

/**
 * @file shader_loader.h
 * @brief RHI着色器加载器模块
 * 
 * 提供着色器文件的扫描、异步加载、编译、缓存和热重载功能
 * 
 * 功能特性：
 * - 扫描指定目录及其子目录中的着色器文件
 * - 根据文件后缀名自动识别着色器类型
 * - 异步加载和编译着色器
 * - 着色器缓存和引用计数管理
 * - 加载状态监听和进度反馈
 * - 文件变化监视和热重载
 * - 完善的异常处理和错误输出
 */

#include "device.h"
#include "types.h"
#include "shader_validator.h"
#include "../file/file.hpp"
#include "../file/path.hpp"
#include "../message/print.hpp"
#include "../config/config.hpp"
#include "../thread/pool.hpp"
#include <filesystem>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <list>
#include <shared_mutex>
#include <atomic>
#include <functional>
#include <chrono>
#include <queue>
#include <condition_variable>
#include <thread>
#include <fstream>
#include <sstream>

namespace rhi {

    namespace sf = std::filesystem;

    /**
     * @brief 着色器文件类型枚举
     */
    enum class shader_file_type {
        vertex,                 // 顶点着色器 (.vert, .vs)
        fragment,               // 片段着色器 (.frag, .fs)
        geometry,               // 几何着色器 (.geom, .gs)
        compute,                // 计算着色器 (.comp, .cs)
        tess_control,           // 曲面细分控制着色器 (.tesc, .tcs)
        tess_evaluation,        // 曲面细分求值着色器 (.tese, .tes)
        combined,               // 组合着色器 (.glsl, 包含多个阶段)
        unknown                 // 未知类型
    };

    /**
     * @brief 着色器加载状态
     */
    enum class shader_load_state {
        pending,                // 等待加载
        loading,                // 正在加载
        compiling,              // 正在编译
        success,                // 加载成功
        failed,                 // 加载失败
        unloading               // 正在卸载
    };

    /**
     * @brief 着色器加载进度信息
     */
    struct shader_load_progress {
        std::string shader_name;        // 着色器名称
        std::string file_path;          // 文件路径
        shader_load_state state;        // 当前状态
        float progress;                 // 进度百分比 (0.0 - 1.0)
        std::string message;            // 状态消息
        std::string error;              // 错误信息（如果有）
    };

    /**
     * @brief 着色器信息结构
     */
    struct shader_info {
        std::string name;               // 着色器名称（唯一标识）
        std::string file_path;          // 文件路径
        shader_file_type file_type;     // 文件类型
        shader_stage stage;             // 着色器阶段
        std::string entry_point;        // 入口点函数名
        std::string source_code;        // 源代码
        std::shared_ptr<shader> shader_ptr; // 编译后的着色器对象
        shader_load_state state;        // 加载状态
        std::string error_message;      // 错误信息
        std::filesystem::file_time_type last_modified; // 最后修改时间
        size_t ref_count;               // 引用计数
        bool auto_reload;               // 是否自动重载

        shader_info() : file_type(shader_file_type::unknown),
                       stage(shader_stage::vertex),
                       state(shader_load_state::pending),
                       ref_count(0),
                       auto_reload(true) {}
    };

    /**
     * @brief 着色器加载配置
     */
    struct shader_loader_config {
        std::string shader_directory;   // 着色器根目录（默认：res/shader）
        bool enable_hot_reload;         // 启用热重载（默认：true）
        bool enable_async_load;         // 启用异步加载（默认：true）
        int watch_interval_ms;          // 文件监视间隔（毫秒，默认：1000）
        size_t max_cache_size;          // 最大缓存数量（默认：100）
        bool enable_cache;              // 启用缓存（默认：true）

        shader_loader_config()
            : shader_directory("res/shader"),
              enable_hot_reload(true),
              enable_async_load(true),
              watch_interval_ms(1000),
              max_cache_size(100),
              enable_cache(true) {}
    };

    /**
     * @brief 着色器加载监听器接口
     */
    class shader_load_listener {
    public:
        virtual ~shader_load_listener() = default;

        /**
         * @brief 加载进度回调
         * @param progress 进度信息
         */
        virtual void on_load_progress([[maybe_unused]] const shader_load_progress& progress) {}

        /**
         * @brief 加载完成回调
         * @param shader_name 着色器名称
         * @param success 是否成功
         * @param message 消息
         */
        virtual void on_load_complete([[maybe_unused]] const std::string& shader_name, [[maybe_unused]] bool success, [[maybe_unused]] const std::string& message) {}

        /**
         * @brief 着色器重载回调
         * @param shader_name 着色器名称
         * @param success 是否成功
         */
        virtual void on_shader_reloaded([[maybe_unused]] const std::string& shader_name, [[maybe_unused]] bool success) {}

        /**
         * @brief 错误回调
         * @param shader_name 着色器名称
         * @param error 错误信息
         */
        virtual void on_error([[maybe_unused]] const std::string& shader_name, [[maybe_unused]] const std::string& error) {}
    };

    /**
     * @brief 着色器加载器类（单例模式）
     * 
     * 负责着色器文件的扫描、加载、编译、缓存和热重载
     */
    class shader_loader {
    public:
        shader_loader(const shader_loader&) = delete;
        shader_loader& operator=(const shader_loader&) = delete;
        shader_loader(shader_loader&&) = delete;
        shader_loader& operator=(shader_loader&&) = delete;

        /**
         * @brief 获取单例实例
         */
        static shader_loader& get_instance() {
            static shader_loader instance;
            return instance;
        }

        /**
         * @brief 初始化着色器加载器
         * @param config 配置参数
         * @param device RHI设备指针
         * @return true 初始化成功
         */
        bool initialize(const shader_loader_config& config, std::shared_ptr<device> device);

        /**
         * @brief 关闭着色器加载器
         */
        void shutdown();

        /**
         * @brief 检查是否已初始化
         */
        bool is_initialized() const;

        /**
         * @brief 异步加载着色器
         * @param shader_name 着色器名称
         * @param callback 完成回调（可选）
         * @return true 成功提交加载任务
         */
        bool load_shader_async(const std::string& shader_name,
                              std::function<void(bool, const std::string&)> callback = nullptr);

        /**
         * @brief 同步加载着色器
         * @param shader_name 着色器名称
         * @return std::shared_ptr<shader> 着色器对象（失败返回nullptr）
         */
        std::shared_ptr<shader> load_shader_sync(const std::string& shader_name);

        /**
         * @brief 获取已加载的着色器
         * @param shader_name 着色器名称
         * @return std::shared_ptr<shader> 着色器对象（未加载返回nullptr）
         */
        std::shared_ptr<shader> get_shader(const std::string& shader_name);

        /**
         * @brief 释放着色器引用
         * @param shader_name 着色器名称
         */
        void release_shader(const std::string& shader_name);

        /**
         * @brief 重新加载着色器
         * @param shader_name 着色器名称
         * @return true 重载成功
         */
        bool reload_shader(const std::string& shader_name);

        /**
         * @brief 重新加载所有着色器
         */
        void reload_all_shaders();

        /**
         * @brief 添加加载监听器
         * @param listener 监听器指针
         */
        void add_listener(shader_load_listener* listener);

        /**
         * @brief 移除加载监听器
         * @param listener 监听器指针
         */
        void remove_listener(shader_load_listener* listener);

        /**
         * @brief 获取所有着色器名称
         */
        std::vector<std::string> get_all_shader_names() const;

        /**
         * @brief 获取着色器信息
         * @param shader_name 着色器名称
         * @return const shader_info* 着色器信息（不存在返回nullptr）
         */
        const shader_info* get_shader_info(const std::string& shader_name) const;

        /**
         * @brief 获取加载统计信息
         */
        struct load_statistics {
            size_t total_shaders;       // 总着色器数
            size_t loaded_shaders;      // 已加载数
            size_t failed_shaders;      // 失败数
            size_t pending_shaders;     // 等待加载数
            size_t cache_size;          // 缓存大小
        };

        load_statistics get_statistics() const;

    private:
        shader_loader();
        ~shader_loader();

        /**
         * @brief 内部关闭实现
         */
        void shutdown_internal();

        /**
         * @brief 从配置文件加载参数
         */
        void load_config_from_file();

        /**
         * @brief 扫描着色器目录
         */
        bool scan_shader_directory();

        /**
         * @brief 检测着色器类型
         */
        shader_file_type detect_shader_type(const std::string& file_path) const;

        /**
         * @brief 文件类型转换为着色器阶段
         */
        shader_stage file_type_to_stage(shader_file_type file_type) const;

        /**
         * @brief 生成着色器名称
         */
        std::string generate_shader_name(const std::string& file_path) const;

        /**
         * @brief 读取着色器文件
         */
        bool read_shader_file(const std::string& shader_name);

        /**
         * @brief 内部加载着色器实现
         */
        bool load_shader_internal(const std::string& shader_name);

        /**
         * @brief 编译着色器
         */
        bool compile_shader_internal(const std::string& shader_name);

        /**
         * @brief 卸载着色器
         */
        void unload_shader_internal(const std::string& shader_name);

        /**
         * @brief 检查是否应该从缓存卸载
         */
        bool should_unload_from_cache() const;

        // 从LRU缓存中移除辅助方法
        void cache_remove(const std::string& shader_name);

        /**
         * @brief 更新缓存
         */
        void update_cache(const std::string& shader_name);

        /**
         * @brief 启动文件监视线程
         */
        void start_watch_thread();

        /**
         * @brief 文件监视线程函数
         */
        void watch_thread_func();

        /**
         * @brief 检查文件变化
         */
        void check_file_changes();

        /**
         * @brief 通知进度更新
         */
        void notify_progress(const std::string& shader_name, shader_load_state state,
                           float progress, const std::string& message);

        /**
         * @brief 通知加载完成
         */
        void notify_complete(const std::string& shader_name, bool success, const std::string& message);

        /**
         * @brief 通知着色器重载
         */
        void notify_reloaded(const std::string& shader_name, bool success);

        /**
         * @brief 通知错误
         */
        void notify_error(const std::string& shader_name, const std::string& error);

    private:
        shader_loader_config config_;
        std::shared_ptr<device> device_;
        std::unordered_map<std::string, shader_info> shader_infos_;
        std::list<std::string> cache_order_;                    // 前端=最近使用，后端=最久未用（真正LRU）
        std::unordered_map<std::string, std::list<std::string>::iterator> cache_map_; // LRU哈希索引
        std::unordered_set<shader_load_listener*> listeners_;

        mutable std::shared_mutex mutex_;
        std::atomic<bool> initialized_;
        std::atomic<bool> stop_watch_;

        std::thread watch_thread_;
        std::mutex watch_mutex_;
        std::condition_variable watch_cv_;
    };

    // 全局便捷访问
    inline shader_loader& g_shader_loader = shader_loader::get_instance();

} // namespace rhi