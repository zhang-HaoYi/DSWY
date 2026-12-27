#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file asset_manager.h
 * @deprecated 模型解析与共享缓存职责已移交 engine::asset 模型层（engine::asset::modelDispatcher
 * 懒加载共享缓存分发器 + engine 自研 glTF/GLB/OBJ/PMX 解析，见
 * docs/开发手册/engine/asset/model/）。本头保留不删不迁；「rhi/asset 退役/回归后端抽象层」
 * 另立 backlog（D11，2026-10-23 用户裁决），勿在新代码使用。本次仅加注，代码逻辑零改动。
 */

#include "mesh_data.h"
#include "material_data.h"
#include "gltf_loader.h"
#include "../../file/path.hpp"
#include "../../file/file.hpp"
#include "../../message/print.hpp"
#include <string>
#include <vector>
#include <memory>
#include <unordered_map>
#include <functional>
#include <mutex>
#include <future>
#include <queue>
#include <thread>
#include <condition_variable>
#include <filesystem>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
    namespace asset {

        // 资源状态
        enum class asset_state {
            unloaded,       // 未加载
            loading,        // 加载中
            loaded,         // 已加载
            failed,         // 加载失败
            unloading       // 卸载中
        };

        // 资源类型
        enum class asset_type {
            mesh,           // 网格
            material,       // 材质
            texture,        // 纹理
            model,          // 模型（包含网格和材质）
            shader          // 着色器
        };

        // 资源句柄基类
        class asset_handle_base {
        public:
            virtual ~asset_handle_base() = default;
            virtual asset_type get_type() const = 0;
            virtual asset_state get_state() const = 0;
            virtual const std::string& get_path() const = 0;
            virtual size_t get_memory_usage() const = 0;
        };

        // 模板资源句柄
        template<typename T>
        class asset_handle : public asset_handle_base {
        public:
            using ptr = std::shared_ptr<asset_handle<T>>;

            asset_handle(const std::string& path, asset_type type)
                : m_path(path)
                , m_type(type)
                , m_state(asset_state::unloaded)
                , m_ref_count(0) {}

            ~asset_handle() override = default;

            asset_type get_type() const override { return m_type; }
            asset_state get_state() const override { return m_state; }
            const std::string& get_path() const override { return m_path; }

            size_t get_memory_usage() const override {
                return m_data ? sizeof(T) : 0;
            }

            // 获取资源数据
            std::shared_ptr<T> get_data() const {
                std::lock_guard<std::mutex> lock(m_mutex);
                return m_data;
            }

            // 设置资源数据
            void set_data(std::shared_ptr<T> data) {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_data = data;
                m_state = data ? asset_state::loaded : asset_state::failed;
            }

            // 设置状态
            void set_state(asset_state state) {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_state = state;
            }

            // 引用计数
            void add_ref() { ++m_ref_count; }
            void release() { --m_ref_count; }
            size_t get_ref_count() const { return m_ref_count; }

        private:
            std::string m_path;
            asset_type m_type;
            asset_state m_state;
            std::shared_ptr<T> m_data;
            std::atomic<size_t> m_ref_count;
            mutable std::mutex m_mutex;
        };

        // 网格句柄
        using mesh_handle = asset_handle<mesh_data>;
        // 材质句柄
        using material_handle = asset_handle<material_data>;

        // 加载进度回调
        using load_progress_callback = std::function<void(float progress, const std::string& message)>;

        // 资源文件信息
        struct asset_file_info {
            std::string path;               // 文件完整路径
            std::string name;               // 文件名
            std::string extension;          // 扩展名
            asset_type type;                // 资源类型
            uintmax_t size;                 // 文件大小（字节）
            bool is_loaded;                 // 是否已加载

            asset_file_info()
                : type(asset_type::mesh)
                , size(0)
                , is_loaded(false) {}
        };

        // 资源目录扫描结果
        struct scan_result {
            std::string res_directory;              // 资源目录路径
            std::vector<asset_file_info> models;    // 模型文件列表
            std::vector<asset_file_info> textures;  // 纹理文件列表
            std::vector<asset_file_info> shaders;   // 着色器文件列表
            size_t total_files;                     // 总文件数
            size_t total_size;                      // 总大小

            scan_result() : total_files(0), total_size(0) {}
        };

        // 资源管理器配置
        struct asset_manager_config {
            size_t max_memory_usage;        // 最大内存使用量（字节）
            size_t max_concurrent_loads;     // 最大并发加载数
            bool enable_hot_reload;         // 是否启用热重载
            bool enable_async_loading;      // 是否启用异步加载

            asset_manager_config()
                : max_memory_usage(512 * 1024 * 1024)  // 512MB
                , max_concurrent_loads(4)
                , enable_hot_reload(false)
                , enable_async_loading(true) {}
        };

        // 资源管理器
        // 提供统一的资源加载、缓存、异步加载、引用计数等功能
        class asset_manager {
        public:
            using ptr = std::shared_ptr<asset_manager>;

            // 构造函数
            explicit asset_manager(const asset_manager_config& config = asset_manager_config())
                : m_config(config)
                , m_total_memory_usage(0)
                , m_running(true) {
                if (m_config.enable_async_loading) {
                    start_loader_threads();
                }
            }

            // 析构函数
            ~asset_manager() {
                shutdown();
            }

            // 禁用拷贝
            asset_manager(const asset_manager&) = delete;
            asset_manager& operator=(const asset_manager&) = delete;

            // ==================== 同步加载 ====================

            // 加载glTF模型
            std::vector<std::shared_ptr<mesh_data>> load_gltf_model(
                const std::string& file_path,
                const gltf_loader::load_config& config = gltf_loader::load_config()
            ) {
                gltf_loader loader;
                auto result = loader.load(file_path, config);

                if (!result.success) {
                    return {};
                }

                // 缓存网格
                std::vector<std::shared_ptr<mesh_data>> meshes;
                for (auto& mesh : result.meshes) {
                    auto mesh_ptr = std::make_shared<mesh_data>(std::move(mesh));
                    meshes.push_back(mesh_ptr);

                    // 添加到缓存
                    std::string cache_key = file_path + ":" + mesh_ptr->name;
                    cache_mesh(cache_key, mesh_ptr);
                }

                return meshes;
            }

            // 加载单个网格
            std::shared_ptr<mesh_data> load_mesh(const std::string& file_path) {
                // 检查缓存
                auto cached = get_cached_mesh(file_path);
                if (cached) {
                    return cached;
                }

                // 加载
                auto meshes = load_gltf_model(file_path);
                if (!meshes.empty()) {
                    return meshes[0];
                }

                return nullptr;
            }

            // ==================== 异步加载 ====================

            // 异步加载模型
            std::future<std::vector<std::shared_ptr<mesh_data>>> load_gltf_model_async(
                const std::string& file_path,
                const gltf_loader::load_config& config = gltf_loader::load_config(),
                load_progress_callback callback = nullptr
            ) {
                return std::async(std::launch::async, [this, file_path, config, callback]() {
                    if (callback) {
                        callback(0.0f, "开始加载: " + file_path);
                    }

                    auto meshes = load_gltf_model(file_path, config);

                    if (callback) {
                        callback(1.0f, "加载完成: " + file_path);
                    }

                    return meshes;
                });
            }

            // ==================== 资源缓存 ====================

            // 缓存网格
            void cache_mesh(const std::string& key, std::shared_ptr<mesh_data> mesh) {
                std::lock_guard<std::mutex> lock(m_cache_mutex);

                m_mesh_cache[key] = mesh;
                m_total_memory_usage += mesh->get_vertex_data_size() + mesh->get_index_data_size();
            }

            // 获取缓存的网格
            std::shared_ptr<mesh_data> get_cached_mesh(const std::string& key) {
                std::lock_guard<std::mutex> lock(m_cache_mutex);

                auto it = m_mesh_cache.find(key);
                if (it != m_mesh_cache.end()) {
                    return it->second;
                }
                return nullptr;
            }

            // 缓存材质
            void cache_material(const std::string& key, std::shared_ptr<material_data> material) {
                std::lock_guard<std::mutex> lock(m_cache_mutex);
                m_material_cache[key] = material;
            }

            // 获取缓存的材质
            std::shared_ptr<material_data> get_cached_material(const std::string& key) {
                std::lock_guard<std::mutex> lock(m_cache_mutex);

                auto it = m_material_cache.find(key);
                if (it != m_material_cache.end()) {
                    return it->second;
                }
                return nullptr;
            }

            // ==================== 资源卸载 ====================

            // 卸载指定资源
            void unload_mesh(const std::string& key) {
                std::lock_guard<std::mutex> lock(m_cache_mutex);

                auto it = m_mesh_cache.find(key);
                if (it != m_mesh_cache.end()) {
                    m_total_memory_usage -= it->second->get_vertex_data_size() + it->second->get_index_data_size();
                    m_mesh_cache.erase(it);
                }
            }

            // 卸载所有未使用的资源
            void unload_unused() {
                std::lock_guard<std::mutex> lock(m_cache_mutex);

                // 卸载未使用的网格
                for (auto it = m_mesh_cache.begin(); it != m_mesh_cache.end(); ) {
                    if (it->second.use_count() == 1) {
                        m_total_memory_usage -= it->second->get_vertex_data_size() + it->second->get_index_data_size();
                        it = m_mesh_cache.erase(it);
                    } else {
                        ++it;
                    }
                }

                // 卸载未使用的材质
                for (auto it = m_material_cache.begin(); it != m_material_cache.end(); ) {
                    if (it->second.use_count() == 1) {
                        it = m_material_cache.erase(it);
                    } else {
                        ++it;
                    }
                }
            }

            // 清空所有缓存
            void clear_cache() {
                std::lock_guard<std::mutex> lock(m_cache_mutex);
                m_mesh_cache.clear();
                m_material_cache.clear();
                m_total_memory_usage = 0;
            }

            // ==================== 资源查询 ====================

            // 获取内存使用量
            size_t get_memory_usage() const {
                return m_total_memory_usage;
            }

            // 获取缓存资源数量
            size_t get_cached_count() const {
                return m_mesh_cache.size() + m_material_cache.size();
            }

            // 检查资源是否存在
            bool has_mesh(const std::string& key) const {
                std::lock_guard<std::mutex> lock(m_cache_mutex);
                return m_mesh_cache.find(key) != m_mesh_cache.end();
            }

            bool has_material(const std::string& key) const {
                std::lock_guard<std::mutex> lock(m_cache_mutex);
                return m_material_cache.find(key) != m_material_cache.end();
            }

            // ==================== 预加载 ====================

            // 预加载资源列表
            void preload_models(
                const std::vector<std::string>& file_paths,
                load_progress_callback callback = nullptr
            ) {
                float total = static_cast<float>(file_paths.size());
                float current = 0.0f;

                for (const auto& path : file_paths) {
                    load_gltf_model(path);

                    current += 1.0f;
                    if (callback) {
                        callback(current / total, "预加载: " + path);
                    }
                }
            }

            // ==================== 热重载 ====================

            // 重新加载资源
            bool reload_mesh(const std::string& key) {
                // 从key中提取文件路径
                size_t colon_pos = key.find(':');
                if (colon_pos == std::string::npos) {
                    return false;
                }

                std::string file_path = key.substr(0, colon_pos);

                // 先卸载
                unload_mesh(key);

                // 重新加载
                auto meshes = load_gltf_model(file_path);
                return !meshes.empty();
            }

            // ==================== 资源目录扫描 ====================

            // 获取程序所在目录下的 res 目录路径
            static std::string get_res_directory() {
                namespace sf = std::filesystem;
                
                // 获取可执行文件路径
                sf::path exe_path = file::get_executable_path();
                sf::path exe_dir = exe_path.parent_path();
                
                // 检查 exe 目录下的 res
                sf::path res_path = exe_dir / "res";
                if (sf::exists(res_path) && sf::is_directory(res_path)) {
                    return res_path.string();
                }
                
                // 检查当前工作目录下的 res
                sf::path cwd_res = sf::current_path() / "res";
                if (sf::exists(cwd_res) && sf::is_directory(cwd_res)) {
                    return cwd_res.string();
                }
                
                return "";
            }

            // 扫描资源目录
            scan_result scan_res_directory(bool recursive = true) {
                scan_result result;
                
                std::string res_dir = get_res_directory();
                if (res_dir.empty()) {
                    print(MES::_inf, "[asset_manager] 未找到 res 目录");
                    return result;
                }
                
                result.res_directory = res_dir;
                
                namespace sf = std::filesystem;
                
                // 支持的模型扩展名
                static const std::vector<std::string> model_extensions = {
                    ".gltf", ".glb", ".obj", ".fbx", ".dae"
                };
                
                // 支持的纹理扩展名
                static const std::vector<std::string> texture_extensions = {
                    ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".hdr"
                };
                
                // 支持的着色器扩展名
                static const std::vector<std::string> shader_extensions = {
                    ".vert", ".frag", ".glsl", ".hlsl", ".shader"
                };
                
                auto check_extension = [](const std::string& ext, const std::vector<std::string>& list) -> bool {
                    std::string lower_ext = ext;
                    for (char& c : lower_ext) c = static_cast<char>(std::tolower(c));
                    for (const auto& e : list) {
                        if (lower_ext == e) return true;
                    }
                    return false;
                };
                
                try {
                    if (recursive) {
                        for (const auto& entry : sf::recursive_directory_iterator(res_dir)) {
                            if (!entry.is_regular_file()) continue;
                            
                            asset_file_info info;
                            info.path = entry.path().string();
                            info.name = entry.path().filename().string();
                            info.extension = entry.path().extension().string();
                            info.size = entry.file_size();
                            info.is_loaded = has_mesh(info.path);
                            
                            if (check_extension(info.extension, model_extensions)) {
                                info.type = asset_type::model;
                                result.models.push_back(info);
                                result.total_size += info.size;
                            } else if (check_extension(info.extension, texture_extensions)) {
                                info.type = asset_type::texture;
                                result.textures.push_back(info);
                                result.total_size += info.size;
                            } else if (check_extension(info.extension, shader_extensions)) {
                                info.type = asset_type::shader;
                                result.shaders.push_back(info);
                                result.total_size += info.size;
                            }
                        }
                    } else {
                        for (const auto& entry : sf::directory_iterator(res_dir)) {
                            if (!entry.is_regular_file()) continue;
                            
                            asset_file_info info;
                            info.path = entry.path().string();
                            info.name = entry.path().filename().string();
                            info.extension = entry.path().extension().string();
                            info.size = entry.file_size();
                            info.is_loaded = has_mesh(info.path);
                            
                            if (check_extension(info.extension, model_extensions)) {
                                info.type = asset_type::model;
                                result.models.push_back(info);
                                result.total_size += info.size;
                            } else if (check_extension(info.extension, texture_extensions)) {
                                info.type = asset_type::texture;
                                result.textures.push_back(info);
                                result.total_size += info.size;
                            } else if (check_extension(info.extension, shader_extensions)) {
                                info.type = asset_type::shader;
                                result.shaders.push_back(info);
                                result.total_size += info.size;
                            }
                        }
                    }
                    
                    result.total_files = result.models.size() + result.textures.size() + result.shaders.size();
                    
                    print(MES::_inf, "[asset_manager] 扫描完成: " + std::to_string(result.total_files) + " 个资源文件");
                    
                } catch (const std::exception& e) {
                    print(MES::_err, "[asset_manager] 扫描失败: " + std::string(e.what()));
                }
                
                return result;
            }

            // 扫描并预加载所有模型
            void scan_and_preload_models(load_progress_callback callback = nullptr) {
                auto scan = scan_res_directory(true);
                
                if (scan.models.empty()) {
                    print(MES::_inf, "[asset_manager] 未找到模型文件");
                    return;
                }
                
                std::vector<std::string> model_paths;
                for (const auto& info : scan.models) {
                    model_paths.push_back(info.path);
                }
                
                preload_models(model_paths, callback);
            }

            // 获取扫描结果摘要
            std::string get_scan_summary(const scan_result& result) const {
                std::string summary;
                summary += "资源目录: " + result.res_directory + "\n";
                summary += "模型文件: " + std::to_string(result.models.size()) + " 个\n";
                summary += "纹理文件: " + std::to_string(result.textures.size()) + " 个\n";
                summary += "着色器文件: " + std::to_string(result.shaders.size()) + " 个\n";
                summary += "总计: " + std::to_string(result.total_files) + " 个文件, ";
                
                // 格式化文件大小
                double size_mb = static_cast<double>(result.total_size) / (1024.0 * 1024.0);
                if (size_mb >= 1.0) {
                    summary += std::to_string(static_cast<size_t>(size_mb)) + " MB";
                } else {
                    double size_kb = static_cast<double>(result.total_size) / 1024.0;
                    summary += std::to_string(static_cast<size_t>(size_kb)) + " KB";
                }
                
                return summary;
            }

        private:
            asset_manager_config m_config;
            std::atomic<size_t> m_total_memory_usage;
            std::atomic<bool> m_running;

            // 缓存
            mutable std::mutex m_cache_mutex;
            std::unordered_map<std::string, std::shared_ptr<mesh_data>> m_mesh_cache;
            std::unordered_map<std::string, std::shared_ptr<material_data>> m_material_cache;

            // 异步加载线程
            std::vector<std::thread> m_loader_threads;
            std::queue<std::function<void()>> m_load_queue;
            std::mutex m_queue_mutex;
            std::condition_variable m_queue_cv;

            // 启动加载线程
            void start_loader_threads() {
                for (size_t i = 0; i < m_config.max_concurrent_loads; ++i) {
                    m_loader_threads.emplace_back([this]() {
                        while (m_running) {
                            std::function<void()> task;

                            {
                                std::unique_lock<std::mutex> lock(m_queue_mutex);
                                m_queue_cv.wait(lock, [this]() {
                                    return !m_load_queue.empty() || !m_running;
                                });

                                if (!m_running) break;

                                if (!m_load_queue.empty()) {
                                    task = std::move(m_load_queue.front());
                                    m_load_queue.pop();
                                }
                            }

                            if (task) {
                                task();
                            }
                        }
                    });
                }
            }

            // 关闭
            void shutdown() {
                m_running = false;
                m_queue_cv.notify_all();

                for (auto& thread : m_loader_threads) {
                    if (thread.joinable()) {
                        thread.join();
                    }
                }

                clear_cache();
            }
        };

    }
}
