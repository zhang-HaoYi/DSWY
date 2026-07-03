/**
 * @file shader_loader.cpp
 * @brief RHI着色器加载器模块实现
 */

#include "rhi/shader_loader.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cctype>
#include <fstream>
#include <list>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace rhi {

    namespace sf = std::filesystem;

    // ==================== Pimpl 私有实现 ====================

    struct shader_loader::impl {
        shader_loader* owner = nullptr;

        shader_loader_config config_;
        std::shared_ptr<device> device_;
        std::unordered_map<std::string, shader_info> shader_infos_;
        std::list<std::string> cache_order_;                    // 前端=最近使用，后端=最久未用（真正LRU）
        std::unordered_map<std::string, std::list<std::string>::iterator> cache_map_; // LRU哈希索引
        std::unordered_set<shader_load_listener*> listeners_;

        mutable std::shared_mutex mutex_;
        std::atomic<bool> initialized_{false};
        std::atomic<bool> stop_watch_{false};

        std::thread watch_thread_;
        std::mutex watch_mutex_;
        std::condition_variable watch_cv_;

        // 内部关闭实现
        void shutdown_internal();

        // 从配置文件加载参数
        void load_config_from_file();

        // 扫描着色器目录
        bool scan_shader_directory();

        // 检测着色器类型
        shader_file_type detect_shader_type(const std::string& file_path) const;

        // 文件类型转换为着色器阶段
        shader_stage file_type_to_stage(shader_file_type file_type) const;

        // 生成着色器名称
        std::string generate_shader_name(const std::string& file_path) const;

        // 读取着色器文件
        bool read_shader_file(const std::string& shader_name);

        // 内部加载着色器实现
        bool load_shader_internal(const std::string& shader_name);

        // 编译着色器
        bool compile_shader_internal(const std::string& shader_name);

        // 卸载着色器
        void unload_shader_internal(const std::string& shader_name);

        // 检查是否应该从缓存卸载
        bool should_unload_from_cache() const;

        // 从LRU缓存中移除辅助方法
        void cache_remove(const std::string& shader_name);

        // 更新缓存
        void update_cache(const std::string& shader_name);

        // 启动文件监视线程
        void start_watch_thread();

        // 文件监视线程函数
        void watch_thread_func();

        // 检查文件变化
        void check_file_changes();

        // 通知进度更新
        void notify_progress(const std::string& shader_name, shader_load_state state,
                             float progress, const std::string& message);

        // 通知加载完成
        void notify_complete(const std::string& shader_name, bool success, const std::string& message);

        // 通知着色器重载
        void notify_reloaded(const std::string& shader_name, bool success);

        // 通知错误
        void notify_error(const std::string& shader_name, const std::string& error);
    };

    // ==================== 构造/析构 ====================

    shader_loader::shader_loader() : pimpl_(std::make_unique<impl>()) {
        pimpl_->owner = this;
    }

    shader_loader::~shader_loader() {
        pimpl_->shutdown_internal();
    }

    // ==================== 公共接口 ====================

    bool shader_loader::initialize(const shader_loader_config& config, std::shared_ptr<device> device) {
        std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_);

        if (pimpl_->initialized_) {
            print(MES::_war, "<ShaderLoader> 已初始化，将重新初始化");
            pimpl_->shutdown_internal();
        }

        pimpl_->config_ = config;
        pimpl_->device_ = device;

        // 从配置文件读取参数
        pimpl_->load_config_from_file();

        // 检查着色器目录是否存在
        if (!sf::exists(pimpl_->config_.shader_directory)) {
            print(MES::_err, "<ShaderLoader> 着色器目录不存在: " + pimpl_->config_.shader_directory);
            return false;
        }

        // 扫描着色器文件
        if (!pimpl_->scan_shader_directory()) {
            print(MES::_err, "<ShaderLoader> 扫描着色器目录失败");
            return false;
        }

        // 启动热重载监视线程
        if (pimpl_->config_.enable_hot_reload) {
            pimpl_->start_watch_thread();
        }

        pimpl_->initialized_ = true;
        print(MES::_inf, "<ShaderLoader> 初始化成功，发现 " + std::to_string(pimpl_->shader_infos_.size()) + " 个着色器文件");
        return true;
    }

    void shader_loader::shutdown() {
        std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_);
        pimpl_->shutdown_internal();
    }

    bool shader_loader::is_initialized() const {
        std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_);
        return pimpl_->initialized_;
    }

    bool shader_loader::load_shader_async(const std::string& shader_name,
                                          std::function<void(bool, const std::string&)> callback) {
        std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_);

        if (!pimpl_->initialized_) {
            print(MES::_err, "<ShaderLoader> 未初始化");
            return false;
        }

        auto it = pimpl_->shader_infos_.find(shader_name);
        if (it == pimpl_->shader_infos_.end()) {
            print(MES::_err, "<ShaderLoader> 着色器不存在: " + shader_name);
            return false;
        }

        // 提交异步加载任务
        if (pimpl_->config_.enable_async_load && thread::thread_pool::get_instance().is_initialized()) {
            thread::thread_pool::get_instance().submit([this, shader_name, callback]() {
                bool success = pimpl_->load_shader_internal(shader_name);
                if (callback) {
                    callback(success, shader_name);
                }
            });
        } else {
            bool success = pimpl_->load_shader_internal(shader_name);
            if (callback) {
                callback(success, shader_name);
            }
        }

        return true;
    }

    std::shared_ptr<shader> shader_loader::load_shader_sync(const std::string& shader_name) {
        std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_);

        if (!pimpl_->initialized_) {
            print(MES::_err, "<ShaderLoader> 未初始化");
            return nullptr;
        }

        if (!pimpl_->load_shader_internal(shader_name)) {
            return nullptr;
        }

        auto it = pimpl_->shader_infos_.find(shader_name);
        return it != pimpl_->shader_infos_.end() ? it->second.shader_ptr : nullptr;
    }

    std::shared_ptr<shader> shader_loader::get_shader(const std::string& shader_name) {
        std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_);

        auto it = pimpl_->shader_infos_.find(shader_name);
        if (it != pimpl_->shader_infos_.end() && it->second.state == shader_load_state::success) {
            it->second.ref_count++;
            return it->second.shader_ptr;
        }

        return nullptr;
    }

    void shader_loader::release_shader(const std::string& shader_name) {
        std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_);

        auto it = pimpl_->shader_infos_.find(shader_name);
        if (it != pimpl_->shader_infos_.end() && it->second.ref_count > 0) {
            it->second.ref_count--;

            // 引用计数为0且缓存已满，卸载着色器
            if (it->second.ref_count == 0 && pimpl_->should_unload_from_cache()) {
                pimpl_->unload_shader_internal(shader_name);
            }
        }
    }

    bool shader_loader::reload_shader(const std::string& shader_name) {
        std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_);

        auto it = pimpl_->shader_infos_.find(shader_name);
        if (it == pimpl_->shader_infos_.end()) {
            print(MES::_err, "<ShaderLoader> 着色器不存在: " + shader_name);
            return false;
        }

        // 重新读取文件
        if (!pimpl_->read_shader_file(shader_name)) {
            return false;
        }

        // 重新编译
        return pimpl_->compile_shader_internal(shader_name);
    }

    void shader_loader::reload_all_shaders() {
        // 先收集待重载列表（读锁）
        std::vector<std::string> to_reload;
        {
            std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_);
            to_reload.reserve(pimpl_->shader_infos_.size());
            for (const auto& [name, info] : pimpl_->shader_infos_) {
                to_reload.push_back(name);
            }
        }
        // 释放读锁后逐个重载（每次获取写锁）
        for (const auto& name : to_reload) {
            reload_shader(name);
        }
    }

    void shader_loader::add_listener(shader_load_listener* listener) {
        std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_);
        pimpl_->listeners_.insert(listener);
    }

    void shader_loader::remove_listener(shader_load_listener* listener) {
        std::unique_lock<std::shared_mutex> lock(pimpl_->mutex_);
        pimpl_->listeners_.erase(listener);
    }

    std::vector<std::string> shader_loader::get_all_shader_names() const {
        std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_);

        std::vector<std::string> names;
        names.reserve(pimpl_->shader_infos_.size());
        for (const auto& [name, info] : pimpl_->shader_infos_) {
            names.push_back(name);
        }
        return names;
    }

    const shader_info* shader_loader::get_shader_info(const std::string& shader_name) const {
        std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_);

        auto it = pimpl_->shader_infos_.find(shader_name);
        return it != pimpl_->shader_infos_.end() ? &it->second : nullptr;
    }

    shader_loader::load_statistics shader_loader::get_statistics() const {
        std::shared_lock<std::shared_mutex> lock(pimpl_->mutex_);

        load_statistics stats{};
        stats.total_shaders = pimpl_->shader_infos_.size();

        for (const auto& [name, info] : pimpl_->shader_infos_) {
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

        stats.cache_size = pimpl_->cache_order_.size();
        return stats;
    }

    // ==================== 私有辅助方法（Pimpl） ====================

    void shader_loader::impl::shutdown_internal() {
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
        cache_map_.clear();

        device_.reset();
        initialized_ = false;

        print(MES::_inf, "<ShaderLoader> 已关闭");
    }

    void shader_loader::impl::load_config_from_file() {
        if (!config::get_config().is_loaded()) {
            return;
        }

        // 读取着色器目录
        if (auto dir_result = config::config_get_string("shader.directory"); dir_result.ok() && !dir_result.value().empty()) {
            config_.shader_directory = dir_result.value();
        }

        // 读取热重载开关
        if (auto hot_reload_result = config::config_get_bool("shader.enable_hot_reload"); hot_reload_result.ok()) {
            config_.enable_hot_reload = hot_reload_result.value();
        }

        // 读取异步加载开关
        if (auto async_load_result = config::config_get_bool("shader.enable_async_load"); async_load_result.ok()) {
            config_.enable_async_load = async_load_result.value();
        }

        // 读取监视间隔
        if (auto watch_interval_result = config::config_get_int("shader.watch_interval_ms"); watch_interval_result.ok()) {
            config_.watch_interval_ms = watch_interval_result.value();
        }

        // 读取最大缓存大小
        if (auto max_cache_result = config::config_get_int("shader.max_cache_size"); max_cache_result.ok()) {
            config_.max_cache_size = max_cache_result.value();
        }
    }

    bool shader_loader::impl::scan_shader_directory() {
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

    shader_file_type shader_loader::impl::detect_shader_type(const std::string& file_path) const {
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

    shader_stage shader_loader::impl::file_type_to_stage(shader_file_type file_type) const {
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
                return shader_stage::vertex;
            default:
                return shader_stage::vertex;
        }
    }

    std::string shader_loader::impl::generate_shader_name(const std::string& file_path) const {
        sf::path p(file_path);
        std::string name = p.stem().string();

        // 如果是组合着色器，添加后缀区分
        if (detect_shader_type(file_path) == shader_file_type::combined) {
            name += "_combined";
        }

        return name;
    }

    bool shader_loader::impl::read_shader_file(const std::string& shader_name) {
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

    bool shader_loader::impl::load_shader_internal(const std::string& shader_name) {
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

    bool shader_loader::impl::compile_shader_internal(const std::string& shader_name) {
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

    void shader_loader::impl::unload_shader_internal(const std::string& shader_name) {
        auto it = shader_infos_.find(shader_name);
        if (it == shader_infos_.end()) {
            return;
        }

        it->second.shader_ptr.reset();
        it->second.state = shader_load_state::pending;

        // 从LRU缓存中移除
        cache_remove(shader_name);

        print(MES::_log, "<ShaderLoader> 卸载着色器: " + shader_name);
    }

    bool shader_loader::impl::should_unload_from_cache() const {
        return config_.enable_cache && cache_order_.size() >= config_.max_cache_size;
    }

    void shader_loader::impl::cache_remove(const std::string& shader_name) {
        auto map_it = cache_map_.find(shader_name);
        if (map_it != cache_map_.end()) {
            cache_order_.erase(map_it->second);
            cache_map_.erase(map_it);
        }
    }

    void shader_loader::impl::update_cache(const std::string& shader_name) {
        if (!config_.enable_cache) {
            return;
        }

        // 移除旧位置
        cache_remove(shader_name);

        // 插入到前端（最近使用）
        cache_order_.push_front(shader_name);
        cache_map_[shader_name] = cache_order_.begin();

        // 淘汰后端（最久未用）
        while (cache_order_.size() > config_.max_cache_size) {
            const std::string& oldest = cache_order_.back();
            auto it = shader_infos_.find(oldest);
            if (it != shader_infos_.end() && it->second.ref_count == 0) {
                unload_shader_internal(oldest);
            } else {
                // 仅从LRU索引移除，保留着色器数据（仍有引用）
                cache_map_.erase(oldest);
                cache_order_.pop_back();
            }
        }
    }

    void shader_loader::impl::start_watch_thread() {
        watch_thread_ = std::thread(&shader_loader::impl::watch_thread_func, this);
        print(MES::_inf, "<ShaderLoader> 热重载监视线程已启动");
    }

    void shader_loader::impl::watch_thread_func() {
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

    void shader_loader::impl::check_file_changes() {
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

            owner->load_shader_async(name, [this, name](bool success, const std::string& shader_name) {
                notify_reloaded(shader_name, success);
            });
        }
    }

    void shader_loader::impl::notify_progress(const std::string& shader_name, shader_load_state state,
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

    void shader_loader::impl::notify_complete(const std::string& shader_name, bool success, const std::string& message) {
        for (auto* listener : listeners_) {
            listener->on_load_complete(shader_name, success, message);
        }
    }

    void shader_loader::impl::notify_reloaded(const std::string& shader_name, bool success) {
        for (auto* listener : listeners_) {
            listener->on_shader_reloaded(shader_name, success);
        }
    }

    void shader_loader::impl::notify_error(const std::string& shader_name, const std::string& error) {
        for (auto* listener : listeners_) {
            listener->on_error(shader_name, error);
        }
    }

} // namespace rhi
