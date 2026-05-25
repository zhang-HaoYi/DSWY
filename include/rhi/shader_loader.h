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
        bool initialize(const shader_loader_config& config, std::shared_ptr<device> device) {
            std::unique_lock<std::shared_mutex> lock(mutex_);

            if (initialized_) {
                print(MES::_war, "<ShaderLoader> 已初始化，将重新初始化");
                shutdown_internal();
            }

            config_ = config;
            device_ = device;

            // 从配置文件读取参数
            load_config_from_file();

            // 检查着色器目录是否存在
            if (!sf::exists(config_.shader_directory)) {
                print(MES::_err, "<ShaderLoader> 着色器目录不存在: " + config_.shader_directory);
                return false;
            }

            // 扫描着色器文件
            if (!scan_shader_directory()) {
                print(MES::_err, "<ShaderLoader> 扫描着色器目录失败");
                return false;
            }

            // 启动热重载监视线程
            if (config_.enable_hot_reload) {
                start_watch_thread();
            }

            initialized_ = true;
            print(MES::_inf, "<ShaderLoader> 初始化成功，发现 " + std::to_string(shader_infos_.size()) + " 个着色器文件");
            return true;
        }

        /**
         * @brief 关闭着色器加载器
         */
        void shutdown() {
            std::unique_lock<std::shared_mutex> lock(mutex_);
            shutdown_internal();
        }

        /**
         * @brief 检查是否已初始化
         */
        bool is_initialized() const {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            return initialized_;
        }

        /**
         * @brief 异步加载着色器
         * @param shader_name 着色器名称
         * @param callback 完成回调（可选）
         * @return true 成功提交加载任务
         */
        bool load_shader_async(const std::string& shader_name,
                              std::function<void(bool, const std::string&)> callback = nullptr) {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!initialized_) {
                print(MES::_err, "<ShaderLoader> 未初始化");
                return false;
            }

            auto it = shader_infos_.find(shader_name);
            if (it == shader_infos_.end()) {
                print(MES::_err, "<ShaderLoader> 着色器不存在: " + shader_name);
                return false;
            }

            // 提交异步加载任务
            if (config_.enable_async_load && thread::thread_pool::get_instance().is_initialized()) {
                thread::thread_pool::get_instance().submit([this, shader_name, callback]() {
                    bool success = load_shader_internal(shader_name);
                    if (callback) {
                        callback(success, shader_name);
                    }
                });
            } else {
                bool success = load_shader_internal(shader_name);
                if (callback) {
                    callback(success, shader_name);
                }
            }

            return true;
        }

        /**
         * @brief 同步加载着色器
         * @param shader_name 着色器名称
         * @return std::shared_ptr<shader> 着色器对象（失败返回nullptr）
         */
        std::shared_ptr<shader> load_shader_sync(const std::string& shader_name) {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            if (!initialized_) {
                print(MES::_err, "<ShaderLoader> 未初始化");
                return nullptr;
            }

            if (!load_shader_internal(shader_name)) {
                return nullptr;
            }

            auto it = shader_infos_.find(shader_name);
            return it != shader_infos_.end() ? it->second.shader_ptr : nullptr;
        }

        /**
         * @brief 获取已加载的着色器
         * @param shader_name 着色器名称
         * @return std::shared_ptr<shader> 着色器对象（未加载返回nullptr）
         */
        std::shared_ptr<shader> get_shader(const std::string& shader_name) {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            auto it = shader_infos_.find(shader_name);
            if (it != shader_infos_.end() && it->second.state == shader_load_state::success) {
                it->second.ref_count++;
                return it->second.shader_ptr;
            }

            return nullptr;
        }

        /**
         * @brief 释放着色器引用
         * @param shader_name 着色器名称
         */
        void release_shader(const std::string& shader_name) {
            std::unique_lock<std::shared_mutex> lock(mutex_);

            auto it = shader_infos_.find(shader_name);
            if (it != shader_infos_.end() && it->second.ref_count > 0) {
                it->second.ref_count--;

                // 引用计数为0且缓存已满，卸载着色器
                if (it->second.ref_count == 0 && should_unload_from_cache()) {
                    unload_shader_internal(shader_name);
                }
            }
        }

        /**
         * @brief 重新加载着色器
         * @param shader_name 着色器名称
         * @return true 重载成功
         */
        bool reload_shader(const std::string& shader_name) {
            std::unique_lock<std::shared_mutex> lock(mutex_);

            auto it = shader_infos_.find(shader_name);
            if (it == shader_infos_.end()) {
                print(MES::_err, "<ShaderLoader> 着色器不存在: " + shader_name);
                return false;
            }

            // 重新读取文件
            if (!read_shader_file(shader_name)) {
                return false;
            }

            // 重新编译
            return compile_shader_internal(shader_name);
        }

        /**
         * @brief 重新加载所有着色器
         */
        void reload_all_shaders() {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            for (auto& [name, info] : shader_infos_) {
                reload_shader(name);
            }
        }

        /**
         * @brief 添加加载监听器
         * @param listener 监听器指针
         */
        void add_listener(shader_load_listener* listener) {
            std::unique_lock<std::shared_mutex> lock(mutex_);
            listeners_.insert(listener);
        }

        /**
         * @brief 移除加载监听器
         * @param listener 监听器指针
         */
        void remove_listener(shader_load_listener* listener) {
            std::unique_lock<std::shared_mutex> lock(mutex_);
            listeners_.erase(listener);
        }

        /**
         * @brief 获取所有着色器名称
         */
        std::vector<std::string> get_all_shader_names() const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            std::vector<std::string> names;
            names.reserve(shader_infos_.size());
            for (const auto& [name, info] : shader_infos_) {
                names.push_back(name);
            }
            return names;
        }

        /**
         * @brief 获取着色器信息
         * @param shader_name 着色器名称
         * @return const shader_info* 着色器信息（不存在返回nullptr）
         */
        const shader_info* get_shader_info(const std::string& shader_name) const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            auto it = shader_infos_.find(shader_name);
            return it != shader_infos_.end() ? &it->second : nullptr;
        }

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

        load_statistics get_statistics() const {
            std::shared_lock<std::shared_mutex> lock(mutex_);

            load_statistics stats{};
            stats.total_shaders = shader_infos_.size();

            for (const auto& [name, info] : shader_infos_) {
                switch (info.state) {
                    case shader_load_state::success:
                        stats.loaded_shaders++;
                        break;
                    case shader_load_state::failed:
                        stats.failed_shaders++;
                        break;
                    case shader_load_state::pending:
                        stats.pending_shaders++;
                        break;
                    default:
                        break;
                }
            }

            stats.cache_size = cache_order_.size();
            return stats;
        }

    private:
        shader_loader() : initialized_(false), stop_watch_(false) {}

        ~shader_loader() {
            shutdown_internal();
        }

        /**
         * @brief 内部关闭实现
         */
        void shutdown_internal() {
            // 停止监视线程
            if (watch_thread_.joinable()) {
                stop_watch_ = true;
                watch_cv_.notify_all();
                watch_thread_.join();
            }

            // 清理所有着色器
            for (auto& [name, info] : shader_infos_) {
                info.shader_ptr.reset();
            }
            shader_infos_.clear();
            cache_order_.clear();

            device_.reset();
            initialized_ = false;

            print(MES::_inf, "<ShaderLoader> 已关闭");
        }

        /**
         * @brief 从配置文件加载参数
         */
        void load_config_from_file() {
            if (!config::get_config().is_loaded()) {
                return;
            }

            // 读取着色器目录
            std::string dir = config::config_get_string("shader.directory", "");
            if (!dir.empty()) {
                config_.shader_directory = dir;
            }

            // 读取热重载开关
            if (config::config_has("shader.enable_hot_reload")) {
                config_.enable_hot_reload = config::config_get_bool("shader.enable_hot_reload", true);
            }

            // 读取异步加载开关
            if (config::config_has("shader.enable_async_load")) {
                config_.enable_async_load = config::config_get_bool("shader.enable_async_load", true);
            }

            // 读取监视间隔
            if (config::config_has("shader.watch_interval_ms")) {
                config_.watch_interval_ms = config::config_get_int("shader.watch_interval_ms", 1000);
            }

            // 读取最大缓存大小
            if (config::config_has("shader.max_cache_size")) {
                config_.max_cache_size = config::config_get_int("shader.max_cache_size", 100);
            }
        }

        /**
         * @brief 扫描着色器目录
         */
        bool scan_shader_directory() {
            try {
                for (const auto& entry : sf::recursive_directory_iterator(config_.shader_directory)) {
                    if (!entry.is_regular_file()) {
                        continue;
                    }

                    std::string file_path = entry.path().string();
                    shader_file_type file_type = detect_shader_type(file_path);

                    if (file_type == shader_file_type::unknown) {
                        continue;
                    }

                    // 创建着色器信息
                    shader_info info;
                    info.name = generate_shader_name(file_path);
                    info.file_path = file_path;
                    info.file_type = file_type;
                    info.stage = file_type_to_stage(file_type);
                    info.entry_point = "main";
                    info.state = shader_load_state::pending;
                    info.last_modified = sf::last_write_time(file_path);
                    info.auto_reload = true;

                    shader_infos_[info.name] = info;

                    print(MES::_log, "<ShaderLoader> 发现着色器: " + info.name + " (" + file_path + ")");
                }

                return true;
            }
            catch (const std::exception& e) {
                print(MES::_err, "<ShaderLoader> 扫描目录失败: " + std::string(e.what()));
                return false;
            }
        }

        /**
         * @brief 检测着色器类型
         */
        shader_file_type detect_shader_type(const std::string& file_path) const {
            std::string ext = sf::path(file_path).extension().string();

            // 转换为小写
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

            if (ext == ".vert" || ext == ".vs") {
                return shader_file_type::vertex;
            }
            else if (ext == ".frag" || ext == ".fs") {
                return shader_file_type::fragment;
            }
            else if (ext == ".geom" || ext == ".gs") {
                return shader_file_type::geometry;
            }
            else if (ext == ".comp" || ext == ".cs") {
                return shader_file_type::compute;
            }
            else if (ext == ".tesc" || ext == ".tcs") {
                return shader_file_type::tess_control;
            }
            else if (ext == ".tese" || ext == ".tes") {
                return shader_file_type::tess_evaluation;
            }
            else if (ext == ".glsl") {
                return shader_file_type::combined;
            }

            return shader_file_type::unknown;
        }

        /**
         * @brief 文件类型转换为着色器阶段
         */
        shader_stage file_type_to_stage(shader_file_type file_type) const {
            switch (file_type) {
                case shader_file_type::vertex:
                    return shader_stage::vertex;
                case shader_file_type::fragment:
                    return shader_stage::fragment;
                case shader_file_type::geometry:
                    return shader_stage::geometry;
                case shader_file_type::compute:
                    return shader_stage::compute;
                case shader_file_type::tess_control:
                    return shader_stage::tess_control;
                case shader_file_type::tess_evaluation:
                    return shader_stage::tess_evaluation;
                case shader_file_type::combined:
                    return shader_stage::vertex; // 组合着色器默认返回vertex
                default:
                    return shader_stage::vertex;
            }
        }

        /**
         * @brief 生成着色器名称
         */
        std::string generate_shader_name(const std::string& file_path) const {
            sf::path p(file_path);
            std::string name = p.stem().string();

            // 如果是组合着色器，添加后缀区分
            if (detect_shader_type(file_path) == shader_file_type::combined) {
                name += "_combined";
            }

            return name;
        }

        /**
         * @brief 读取着色器文件
         */
        bool read_shader_file(const std::string& shader_name) {
            auto it = shader_infos_.find(shader_name);
            if (it == shader_infos_.end()) {
                return false;
            }

            try {
                // 使用标准库读取文件（UTF-8编码）
                std::ifstream file(it->second.file_path, std::ios::binary);
                if (!file.is_open()) {
                    it->second.state = shader_load_state::failed;
                    it->second.error_message = "无法打开文件: " + it->second.file_path;
                    print(MES::_err, "<ShaderLoader> " + it->second.error_message);
                    notify_error(shader_name, it->second.error_message);
                    return false;
                }

                // 读取文件内容
                std::ostringstream oss;
                oss << file.rdbuf();
                it->second.source_code = oss.str();
                file.close();

                if (it->second.source_code.empty()) {
                    it->second.state = shader_load_state::failed;
                    it->second.error_message = "文件内容为空: " + it->second.file_path;
                    print(MES::_err, "<ShaderLoader> " + it->second.error_message);
                    notify_error(shader_name, it->second.error_message);
                    return false;
                }

                auto file_validation = shader_validator::validate_file_content(
                    it->second.source_code, it->second.file_path);
                if (!file_validation.valid) {
                    it->second.state = shader_load_state::failed;
                    it->second.error_message = file_validation.errors.empty() ? "文件验证失败" : file_validation.errors[0];
                    print(MES::_err, "<ShaderLoader> " + it->second.error_message);
                    notify_error(shader_name, it->second.error_message);
                    return false;
                }
                for (const auto& w : file_validation.warnings) {
                    print(MES::_war, "<ShaderLoader> 文件验证警告: " + w);
                }

                auto source_validation = shader_validator::validate_source(
                    it->second.source_code, it->second.stage);
                if (!source_validation.valid) {
                    it->second.state = shader_load_state::failed;
                    it->second.error_message = source_validation.errors.empty() ? "源代码验证失败" : source_validation.errors[0];
                    print(MES::_err, "<ShaderLoader> " + it->second.error_message);
                    notify_error(shader_name, it->second.error_message);
                    return false;
                }
                for (const auto& w : source_validation.warnings) {
                    print(MES::_war, "<ShaderLoader> 源代码验证警告: " + w);
                }

                it->second.last_modified = sf::last_write_time(it->second.file_path);

                print(MES::_log, "<ShaderLoader> 成功读取着色器文件: " + shader_name + 
                               " (" + std::to_string(it->second.source_code.size()) + " 字节)");
                return true;
            }
            catch (const std::exception& e) {
                it->second.state = shader_load_state::failed;
                it->second.error_message = "读取文件失败: " + std::string(e.what());
                print(MES::_err, "<ShaderLoader> " + it->second.error_message);
                notify_error(shader_name, it->second.error_message);
                return false;
            }
        }

        /**
         * @brief 内部加载着色器实现
         */
        bool load_shader_internal(const std::string& shader_name) {
            auto it = shader_infos_.find(shader_name);
            if (it == shader_infos_.end()) {
                return false;
            }

            // 更新状态
            it->second.state = shader_load_state::loading;
            notify_progress(shader_name, shader_load_state::loading, 0.1f, "正在加载文件");

            // 读取文件
            if (!read_shader_file(shader_name)) {
                return false;
            }

            notify_progress(shader_name, shader_load_state::compiling, 0.5f, "正在编译着色器");

            // 编译着色器
            if (!compile_shader_internal(shader_name)) {
                return false;
            }

            // 更新缓存
            update_cache(shader_name);

            it->second.state = shader_load_state::success;
            notify_progress(shader_name, shader_load_state::success, 1.0f, "加载完成");
            notify_complete(shader_name, true, "着色器加载成功");

            return true;
        }

        /**
         * @brief 编译着色器
         */
        bool compile_shader_internal(const std::string& shader_name) {
            auto it = shader_infos_.find(shader_name);
            if (it == shader_infos_.end() || !device_) {
                return false;
            }

            try {
                // 创建着色器
                it->second.shader_ptr = device_->create_shader(
                    it->second.source_code,
                    it->second.entry_point
                );

                if (!it->second.shader_ptr) {
                    it->second.state = shader_load_state::failed;
                    it->second.error_message = "着色器编译失败";
                    print(MES::_err, "<ShaderLoader> " + it->second.error_message);
                    notify_error(shader_name, it->second.error_message);
                    return false;
                }

                return true;
            }
            catch (const std::exception& e) {
                it->second.state = shader_load_state::failed;
                it->second.error_message = "编译异常: " + std::string(e.what());
                print(MES::_err, "<ShaderLoader> " + it->second.error_message);
                notify_error(shader_name, it->second.error_message);
                return false;
            }
        }

        /**
         * @brief 卸载着色器
         */
        void unload_shader_internal(const std::string& shader_name) {
            auto it = shader_infos_.find(shader_name);
            if (it == shader_infos_.end()) {
                return;
            }

            it->second.shader_ptr.reset();
            it->second.state = shader_load_state::pending;

            // 从缓存中移除
            cache_order_.erase(shader_name);

            print(MES::_log, "<ShaderLoader> 卸载着色器: " + shader_name);
        }

        /**
         * @brief 检查是否应该从缓存卸载
         */
        bool should_unload_from_cache() const {
            return config_.enable_cache && cache_order_.size() >= config_.max_cache_size;
        }

        /**
         * @brief 更新缓存
         */
        void update_cache(const std::string& shader_name) {
            if (!config_.enable_cache) {
                return;
            }

            // 移除旧的缓存位置
            cache_order_.erase(shader_name);

            // 添加到缓存末尾
            cache_order_.insert(shader_name);

            // 如果缓存已满，移除最旧的
            while (cache_order_.size() > config_.max_cache_size) {
                std::string oldest = *cache_order_.begin();
                cache_order_.erase(cache_order_.begin());

                auto it = shader_infos_.find(oldest);
                if (it != shader_infos_.end() && it->second.ref_count == 0) {
                    unload_shader_internal(oldest);
                }
            }
        }

        /**
         * @brief 启动文件监视线程
         */
        void start_watch_thread() {
            watch_thread_ = std::thread(&shader_loader::watch_thread_func, this);
            print(MES::_inf, "<ShaderLoader> 热重载监视线程已启动");
        }

        /**
         * @brief 文件监视线程函数
         */
        void watch_thread_func() {
            while (!stop_watch_) {
                std::unique_lock<std::mutex> lock(watch_mutex_);
                watch_cv_.wait_for(lock, std::chrono::milliseconds(config_.watch_interval_ms), [this] {
                    return stop_watch_.load();
                });

                if (stop_watch_) {
                    break;
                }

                // 检查文件变化
                check_file_changes();
            }
        }

        /**
         * @brief 检查文件变化
         */
        void check_file_changes() {
            std::vector<std::pair<std::string, std::filesystem::file_time_type>> shaders_to_reload;

            {
                std::shared_lock<std::shared_mutex> lock(mutex_);

                for (auto& [name, info] : shader_infos_) {
                    if (!info.auto_reload) {
                        continue;
                    }

                    try {
                        auto current_modified = sf::last_write_time(info.file_path);

                        if (current_modified != info.last_modified) {
                            print(MES::_inf, "<ShaderLoader> 检测到文件变化: " + name);
                            shaders_to_reload.emplace_back(name, current_modified);
                        }
                    }
                    catch (const std::exception& e) {
                        print(MES::_err, "<ShaderLoader> 检查文件变化失败: " + std::string(e.what()));
                    }
                }
            }

            for (const auto& [name, new_time] : shaders_to_reload) {
                {
                    std::unique_lock<std::shared_mutex> lock(mutex_);
                    auto it = shader_infos_.find(name);
                    if (it != shader_infos_.end()) {
                        it->second.last_modified = new_time;
                    }
                }

                load_shader_async(name, [this, name](bool success, const std::string& shader_name) {
                    notify_reloaded(shader_name, success);
                });
            }
        }

        /**
         * @brief 通知进度更新
         */
        void notify_progress(const std::string& shader_name, shader_load_state state,
                           float progress, const std::string& message) {
            shader_load_progress prog;
            prog.shader_name = shader_name;
            prog.state = state;
            prog.progress = progress;
            prog.message = message;

            auto it = shader_infos_.find(shader_name);
            if (it != shader_infos_.end()) {
                prog.file_path = it->second.file_path;
            }

            for (auto* listener : listeners_) {
                listener->on_load_progress(prog);
            }
        }

        /**
         * @brief 通知加载完成
         */
        void notify_complete(const std::string& shader_name, bool success, const std::string& message) {
            for (auto* listener : listeners_) {
                listener->on_load_complete(shader_name, success, message);
            }
        }

        /**
         * @brief 通知着色器重载
         */
        void notify_reloaded(const std::string& shader_name, bool success) {
            for (auto* listener : listeners_) {
                listener->on_shader_reloaded(shader_name, success);
            }
        }

        /**
         * @brief 通知错误
         */
        void notify_error(const std::string& shader_name, const std::string& error) {
            for (auto* listener : listeners_) {
                listener->on_error(shader_name, error);
            }
        }

    private:
        shader_loader_config config_;
        std::shared_ptr<device> device_;
        std::unordered_map<std::string, shader_info> shader_infos_;
        std::unordered_set<std::string> cache_order_;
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
