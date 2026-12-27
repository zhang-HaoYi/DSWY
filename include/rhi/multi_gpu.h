#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file multi_gpu.h
 * @brief 多GPU适配器管理及计算着色器高级调度
 *
 * 提供多GPU环境下的适配器枚举、GPU选择策略（默认/手动/最佳性能/最大显存等）、
 * 多GPU负载均衡与任务调度（AFR交替帧渲染、负载均衡、优先级调度）。
 * 同时包含 compute_shader_advanced 类用于多GPU场景下的计算着色器调度。
 */

#include "types.h"
#include "device.h"
#include "../message/print.hpp"
#include <vector>
#include <memory>
#include <string>
#include <functional>
#include <mutex>
#include <atomic>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    enum class gpu_vendor {
        unknown,
        nvidia,
        amd,
        intel,
        microsoft,
        qualcomm,
        arm,
        broadcom
    };

    struct gpu_adapter_info {
        std::string name;
        std::string description;
        gpu_vendor vendor = gpu_vendor::unknown;
        uint32_t vendor_id = 0;
        uint32_t device_id = 0;
        size_t dedicated_video_memory = 0;
        size_t dedicated_system_memory = 0;
        size_t shared_system_memory = 0;
        uint64_t adapter_luid = 0;
        bool is_software = false;
        bool supports_raytracing = false;
        bool supports_mesh_shader = false;
        uint32_t compute_units = 0;
        uint32_t max_work_group_size = 0;
    };

    enum class multi_gpu_mode {
        disabled,
        explicit_afr,
        implicit_sfr,
        load_balancing,
        priority_based
    };

    enum class gpu_priority {
        low = 0,
        medium = 1,
        high = 2,
        ultra = 3
    };

    enum class gpu_selection_mode {
        default_gpu,
        manual,
        best_performance,
        most_memory,
        prefer_discrete,
        prefer_integrated
    };

    struct gpu_selection_config {
        gpu_selection_mode mode = gpu_selection_mode::default_gpu;
        uint32_t selected_gpu_index = 0;
        uint64_t selected_adapter_luid = 0;
        std::string selected_gpu_name;
        bool allow_fallback = true;
        bool enable_multi_gpu_compat = true;
    };

    struct gpu_selection_result {
        bool success = false;
        uint32_t selected_index = 0;
        std::string selected_name;
        std::string message;
    };

    struct gpu_work_item {
        uint32_t group_count_x = 1;
        uint32_t group_count_y = 1;
        uint32_t group_count_z = 1;
        uint32_t target_gpu_index = 0;
        gpu_priority priority = gpu_priority::medium;
        void* user_data = nullptr;
        std::function<void(void*, bool)> completion_callback;
    };

    struct multi_gpu_config {
        multi_gpu_mode mode = multi_gpu_mode::disabled;
        bool enable_load_balancing = true;
        bool enable_affinity_mask = false;
        uint32_t affinity_mask = 0xFFFFFFFF;
        float gpu_load_threshold = 0.8f;
        uint32_t max_queued_items = 1024;
        bool enable_priority_scheduling = true;
    };

    struct multi_gpu_statistics {
        uint32_t active_gpu_count = 0;
        std::vector<float> gpu_utilizations;
        std::vector<uint32_t> queued_work_items;
        std::vector<uint32_t> completed_work_items;
        std::vector<uint64_t> total_execution_time_us;
        uint64_t total_items_processed = 0;
        uint64_t items_per_second = 0;
    };

    class gpu_adapter {
    public:
        virtual ~gpu_adapter() = default;

        virtual const gpu_adapter_info& get_info() const = 0;
        virtual std::unique_ptr<device> create_device() = 0;
        virtual bool is_valid() const = 0;
        virtual backend_type get_backend_type() const = 0;
    };

    class gpu_selector {
    public:
        static gpu_selector& instance() {
            static gpu_selector selector;
            return selector;
        }

        void set_config(const gpu_selection_config& config) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_config = config;
            m_selection_cached = false;
            // 配置信息已折入 <DX12_Context> "GPU选择信息"块，降级为 _log（写盘保留可追溯）
            print(MES::_log, "<GPU_Selector> 配置已更新，模式: " + selection_mode_to_string(config.mode));
        }

        const gpu_selection_config& get_config() const {
            return m_config;
        }

        gpu_selection_result select_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) {
            std::lock_guard<std::mutex> lock(m_mutex);

            gpu_selection_result result;

            if (adapters.empty()) {
                result.message = "没有可用的GPU适配器";
                print(MES::_err, "<GPU_Selector> " + result.message);
                return result;
            }

            if (m_selection_cached && m_cached_result.success) {
                return m_cached_result;
            }

            switch (m_config.mode) {
                case gpu_selection_mode::default_gpu:
                    result = select_default_gpu(adapters);
                    break;
                case gpu_selection_mode::manual:
                    result = select_manual_gpu(adapters);
                    break;
                case gpu_selection_mode::best_performance:
                    result = select_best_performance_gpu(adapters);
                    break;
                case gpu_selection_mode::most_memory:
                    result = select_most_memory_gpu(adapters);
                    break;
                case gpu_selection_mode::prefer_discrete:
                    result = select_prefer_discrete_gpu(adapters);
                    break;
                case gpu_selection_mode::prefer_integrated:
                    result = select_prefer_integrated_gpu(adapters);
                    break;
                default:
                    result = select_default_gpu(adapters);
                    break;
            }

            if (result.success) {
                m_selection_cached = true;
                m_cached_result = result;
                // 选择结果已折入 <DX12_Context> "GPU选择信息"块，降级为 _log（写盘保留可追溯）
                print(MES::_log, "<GPU_Selector> 选择GPU: " + result.selected_name + 
                      " (索引: " + std::to_string(result.selected_index) + ")");
            }

            return result;
        }

        void clear_cache() {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_selection_cached = false;
        }

        bool is_gpu_selected() const {
            return m_selection_cached && m_cached_result.success;
        }

        uint32_t get_selected_gpu_index() const {
            return m_cached_result.selected_index;
        }

    private:
        gpu_selector() = default;
        ~gpu_selector() = default;
        gpu_selector(const gpu_selector&) = delete;
        gpu_selector& operator=(const gpu_selector&) = delete;

        gpu_selection_result select_default_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) {
            gpu_selection_result result;
            result.selected_index = 0;
            result.selected_name = adapters[0]->get_info().name;
            result.success = true;
            result.message = "使用默认GPU";
            return result;
        }

        gpu_selection_result select_manual_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) {
            gpu_selection_result result;

            if (m_config.selected_gpu_index < adapters.size()) {
                result.selected_index = m_config.selected_gpu_index;
                result.selected_name = adapters[m_config.selected_gpu_index]->get_info().name;
                result.success = true;
                result.message = "手动选择GPU成功";
                return result;
            }

            if (m_config.selected_adapter_luid != 0) {
                for (size_t i = 0; i < adapters.size(); ++i) {
                    if (adapters[i]->get_info().adapter_luid == m_config.selected_adapter_luid) {
                        result.selected_index = static_cast<uint32_t>(i);
                        result.selected_name = adapters[i]->get_info().name;
                        result.success = true;
                        result.message = "通过LUID选择GPU成功";
                        return result;
                    }
                }
            }

            if (!m_config.selected_gpu_name.empty()) {
                for (size_t i = 0; i < adapters.size(); ++i) {
                    if (adapters[i]->get_info().name.find(m_config.selected_gpu_name) != std::string::npos) {
                        result.selected_index = static_cast<uint32_t>(i);
                        result.selected_name = adapters[i]->get_info().name;
                        result.success = true;
                        result.message = "通过名称选择GPU成功";
                        return result;
                    }
                }
            }

            if (m_config.allow_fallback) {
                return select_default_gpu(adapters);
            }

            result.message = "手动选择GPU失败，未找到匹配的GPU";
            return result;
        }

        gpu_selection_result select_best_performance_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) {
            gpu_selection_result result;

            size_t best_idx = 0;
            uint32_t best_score = 0;

            for (size_t i = 0; i < adapters.size(); ++i) {
                const auto& info = adapters[i]->get_info();
                uint32_t score = calculate_performance_score(info);

                if (score > best_score) {
                    best_score = score;
                    best_idx = i;
                }
            }

            result.selected_index = static_cast<uint32_t>(best_idx);
            result.selected_name = adapters[best_idx]->get_info().name;
            result.success = true;
            result.message = "选择最佳性能GPU";
            return result;
        }

        gpu_selection_result select_most_memory_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) {
            gpu_selection_result result;

            size_t best_idx = 0;
            size_t max_memory = 0;

            for (size_t i = 0; i < adapters.size(); ++i) {
                const auto& info = adapters[i]->get_info();
                size_t total_memory = info.dedicated_video_memory + info.dedicated_system_memory;

                if (total_memory > max_memory) {
                    max_memory = total_memory;
                    best_idx = i;
                }
            }

            result.selected_index = static_cast<uint32_t>(best_idx);
            result.selected_name = adapters[best_idx]->get_info().name;
            result.success = true;
            result.message = "选择最大显存GPU";
            return result;
        }

        gpu_selection_result select_prefer_discrete_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) {
            gpu_selection_result result;

            for (size_t i = 0; i < adapters.size(); ++i) {
                const auto& info = adapters[i]->get_info();
                if (info.vendor == gpu_vendor::nvidia || info.vendor == gpu_vendor::amd) {
                    if (!info.is_software && info.dedicated_video_memory > 0) {
                        result.selected_index = static_cast<uint32_t>(i);
                        result.selected_name = info.name;
                        result.success = true;
                        result.message = "选择独立GPU";
                        return result;
                    }
                }
            }

            if (m_config.allow_fallback) {
                return select_best_performance_gpu(adapters);
            }

            result.message = "未找到独立GPU";
            return result;
        }

        gpu_selection_result select_prefer_integrated_gpu(const std::vector<std::unique_ptr<gpu_adapter>>& adapters) {
            gpu_selection_result result;

            for (size_t i = 0; i < adapters.size(); ++i) {
                const auto& info = adapters[i]->get_info();
                if (info.vendor == gpu_vendor::intel) {
                    if (info.dedicated_video_memory == 0 || info.dedicated_video_memory < 512 * 1024 * 1024) {
                        result.selected_index = static_cast<uint32_t>(i);
                        result.selected_name = info.name;
                        result.success = true;
                        result.message = "选择集成GPU";
                        return result;
                    }
                }
            }

            if (m_config.allow_fallback) {
                return select_default_gpu(adapters);
            }

            result.message = "未找到集成GPU";
            return result;
        }

        uint32_t calculate_performance_score(const gpu_adapter_info& info) {
            uint32_t score = 0;

            if (info.vendor == gpu_vendor::nvidia) score += 100;
            else if (info.vendor == gpu_vendor::amd) score += 90;
            else if (info.vendor == gpu_vendor::intel) score += 50;

            score += static_cast<uint32_t>(info.dedicated_video_memory / (1024 * 1024 * 100));

            if (info.supports_raytracing) score += 20;
            if (info.supports_mesh_shader) score += 15;
            if (!info.is_software) score += 30;

            return score;
        }

    public:
        std::string selection_mode_to_string(gpu_selection_mode mode) {
            switch (mode) {
                case gpu_selection_mode::default_gpu: return "默认";
                case gpu_selection_mode::manual: return "手动";
                case gpu_selection_mode::best_performance: return "最佳性能";
                case gpu_selection_mode::most_memory: return "最大显存";
                case gpu_selection_mode::prefer_discrete: return "优先独立";
                case gpu_selection_mode::prefer_integrated: return "优先集成";
                default: return "未知";
            }
        }

    private:
        gpu_selection_config m_config;
        gpu_selection_result m_cached_result;
        bool m_selection_cached = false;
        mutable std::mutex m_mutex;
    };

    class multi_gpu_manager {
    public:
        static multi_gpu_manager& instance() {
            static multi_gpu_manager mgr;
            return mgr;
        }

        bool initialize(backend_type backend) {
            std::lock_guard<std::mutex> lock(m_mutex);
            
            if (m_initialized) {
                print(MES::_war, "<MultiGPU> 管理器已初始化");
                return true;
            }

            m_backend = backend;
            m_adapters.clear();
            m_devices.clear();

            print(MES::_inf, "<MultiGPU> 初始化多GPU管理器，后端: " + backend_type_to_string(backend));
            m_initialized = true;
            return true;
        }

        void shutdown() {
            std::lock_guard<std::mutex> lock(m_mutex);
            
            if (!m_initialized) return;

            m_devices.clear();
            m_adapters.clear();
            m_initialized = false;
            m_config.mode = multi_gpu_mode::disabled;

            print(MES::_inf, "<MultiGPU> 多GPU管理器已关闭");
        }

        void register_adapter(std::unique_ptr<gpu_adapter> adapter) {
            if (!adapter || !adapter->is_valid()) {
                print(MES::_err, "<MultiGPU> 无效的适配器");
                return;
            }

            std::lock_guard<std::mutex> lock(m_mutex);
            m_adapters.push_back(std::move(adapter));
            print(MES::_inf, "<MultiGPU> 注册GPU适配器: " + std::to_string(m_adapters.size()));
        }

        uint32_t get_adapter_count() const {
            return static_cast<uint32_t>(m_adapters.size());
        }

        const gpu_adapter_info* get_adapter_info(uint32_t index) const {
            if (index >= m_adapters.size()) return nullptr;
            return &m_adapters[index]->get_info();
        }

        bool create_devices() {
            std::lock_guard<std::mutex> lock(m_mutex);
            
            m_devices.clear();
            for (auto& adapter : m_adapters) {
                auto device = adapter->create_device();
                if (device) {
                    m_devices.push_back(std::move(device));
                }
            }

            print(MES::_inf, "<MultiGPU> 创建设备数量: " + std::to_string(m_devices.size()));
            return !m_devices.empty();
        }

        bool create_device_with_selection() {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (m_adapters.empty()) {
                print(MES::_err, "<MultiGPU> 没有可用的GPU适配器");
                return false;
            }

            auto& selector = gpu_selector::instance();
            auto selection_result = selector.select_gpu(m_adapters);

            if (!selection_result.success) {
                print(MES::_err, "<MultiGPU> GPU选择失败: " + selection_result.message);
                return false;
            }

            m_primary_gpu_index = selection_result.selected_index;

            if (selection_result.selected_index >= m_adapters.size()) {
                print(MES::_err, "<MultiGPU> 选择的GPU索引超出范围");
                return false;
            }

            auto device = m_adapters[selection_result.selected_index]->create_device();
            if (!device) {
                print(MES::_err, "<MultiGPU> 创建选中GPU设备失败");
                return false;
            }

            m_devices.clear();
            m_devices.push_back(std::move(device));

            print(MES::_inf, "<MultiGPU> 创建选中GPU设备: " + selection_result.selected_name);
            return true;
        }

        bool create_devices_for_crossfire() {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (m_adapters.empty()) {
                print(MES::_err, "<MultiGPU> 没有可用的GPU适配器");
                return false;
            }

            auto& selector = gpu_selector::instance();
            const auto& sel_config = selector.get_config();

            m_devices.clear();

            if (sel_config.enable_multi_gpu_compat && m_config.mode != multi_gpu_mode::disabled) {
                for (auto& adapter : m_adapters) {
                    auto device = adapter->create_device();
                    if (device) {
                        m_devices.push_back(std::move(device));
                    }
                }
                print(MES::_inf, "<MultiGPU> 交火模式创建设备数量: " + std::to_string(m_devices.size()));
            } else {
                auto selection_result = selector.select_gpu(m_adapters);
                if (!selection_result.success) {
                    print(MES::_err, "<MultiGPU> GPU选择失败: " + selection_result.message);
                    return false;
                }

                m_primary_gpu_index = selection_result.selected_index;
                auto device = m_adapters[selection_result.selected_index]->create_device();
                if (!device) {
                    print(MES::_err, "<MultiGPU> 创建选中GPU设备失败");
                    return false;
                }

                m_devices.push_back(std::move(device));
                print(MES::_inf, "<MultiGPU> 单GPU模式创建设备: " + selection_result.selected_name);
            }

            return !m_devices.empty();
        }

        gpu_adapter* get_selected_adapter() {
            auto& selector = gpu_selector::instance();
            if (!selector.is_gpu_selected()) {
                return nullptr;
            }

            uint32_t idx = selector.get_selected_gpu_index();
            if (idx >= m_adapters.size()) {
                return nullptr;
            }

            return m_adapters[idx].get();
        }

        uint32_t get_primary_gpu_index() const {
            return m_primary_gpu_index;
        }

        void set_primary_gpu_index(uint32_t index) {
            if (index < m_devices.size()) {
                m_primary_gpu_index = index;
                print(MES::_inf, "<MultiGPU> 设置主GPU索引: " + std::to_string(index));
            }
        }

        device* get_device(uint32_t index) {
            if (index >= m_devices.size()) return nullptr;
            return m_devices[index].get();
        }

        uint32_t get_device_count() const {
            return static_cast<uint32_t>(m_devices.size());
        }

        void set_config(const multi_gpu_config& config) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_config = config;
            print(MES::_inf, "<MultiGPU> 配置已更新，模式: " + std::to_string(static_cast<int>(config.mode)));
        }

        const multi_gpu_config& get_config() const {
            return m_config;
        }

        multi_gpu_statistics get_statistics() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_statistics;
        }

        void reset_statistics() {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_statistics = multi_gpu_statistics{};
            m_statistics.active_gpu_count = static_cast<uint32_t>(m_devices.size());
            m_statistics.gpu_utilizations.resize(m_devices.size(), 0.0f);
            m_statistics.queued_work_items.resize(m_devices.size(), 0);
            m_statistics.completed_work_items.resize(m_devices.size(), 0);
            m_statistics.total_execution_time_us.resize(m_devices.size(), 0);
        }

        uint32_t select_optimal_gpu(const gpu_work_item& item) {
            if (m_devices.empty()) return 0;
            if (m_devices.size() == 1) return 0;

            switch (m_config.mode) {
                case multi_gpu_mode::explicit_afr:
                    return select_afr_gpu();
                case multi_gpu_mode::load_balancing:
                    return select_load_balanced_gpu();
                case multi_gpu_mode::priority_based:
                    return select_priority_gpu(item);
                default:
                    return 0;
            }
        }

        bool is_initialized() const { return m_initialized; }
        backend_type get_backend() const { return m_backend; }

    private:
        multi_gpu_manager() = default;
        ~multi_gpu_manager() = default;
        multi_gpu_manager(const multi_gpu_manager&) = delete;
        multi_gpu_manager& operator=(const multi_gpu_manager&) = delete;

        uint32_t select_afr_gpu() {
            uint32_t selected = m_afr_index % m_devices.size();
            m_afr_index++;
            return selected;
        }

        uint32_t select_load_balanced_gpu() {
            if (m_statistics.gpu_utilizations.empty()) return 0;

            uint32_t min_idx = 0;
            float min_load = m_statistics.gpu_utilizations[0];
            
            for (size_t i = 1; i < m_statistics.gpu_utilizations.size(); ++i) {
                if (m_statistics.gpu_utilizations[i] < min_load) {
                    min_load = m_statistics.gpu_utilizations[i];
                    min_idx = static_cast<uint32_t>(i);
                }
            }
            
            return min_idx;
        }

        uint32_t select_priority_gpu(const gpu_work_item& item) {
            if (item.target_gpu_index < m_devices.size()) {
                return item.target_gpu_index;
            }
            return select_load_balanced_gpu();
        }

        std::string backend_type_to_string(backend_type type) {
            switch (type) {
                case backend_type::opengl: return "OpenGL";
                case backend_type::directx12: return "DirectX 12";
                case backend_type::vulkan: return "Vulkan";
                case backend_type::metal: return "Metal";
                default: return "Unknown";
            }
        }

        bool m_initialized = false;
        backend_type m_backend = backend_type::none;
        std::vector<std::unique_ptr<gpu_adapter>> m_adapters;
        std::vector<std::unique_ptr<device>> m_devices;
        multi_gpu_config m_config;
        multi_gpu_statistics m_statistics;
        mutable std::mutex m_mutex;
        std::atomic<uint32_t> m_afr_index{0};
        uint32_t m_primary_gpu_index = 0;
    };

    class compute_shader_advanced {
    public:
        compute_shader_advanced() = default;
        ~compute_shader_advanced() { shutdown(); }

        bool initialize(std::shared_ptr<device> dev, uint32_t gpu_index = 0) {
            if (!dev) {
                print(MES::_err, "<ComputeShaderAdvanced> 设备为空");
                return false;
            }

            m_device = dev;
            m_gpu_index = gpu_index;
            m_command_pool = m_device->create_command_pool();

            if (!m_command_pool) {
                print(MES::_err, "<ComputeShaderAdvanced> 创建命令池失败");
                return false;
            }

            m_initialized = true;
            print(MES::_inf, "<ComputeShaderAdvanced> 初始化成功，GPU索引: " + std::to_string(gpu_index));
            return true;
        }

        void shutdown() {
            m_pipeline.reset();
            m_layout.reset();
            m_shader.reset();
            m_command_pool.reset();
            m_device.reset();
            m_initialized = false;
        }

        bool set_shader(const std::string& source, const std::string& entry_point = "main") {
            if (!m_device) return false;

            m_shader = m_device->create_shader(source, entry_point);
            if (!m_shader) {
                print(MES::_err, "<ComputeShaderAdvanced> 创建着色器失败");
                return false;
            }

            m_layout = m_device->create_pipeline_layout();
            if (!m_layout) {
                print(MES::_err, "<ComputeShaderAdvanced> 创建管线布局失败");
                return false;
            }

            m_pipeline = m_device->create_compute_pipeline(m_shader.get(), m_layout.get());
            if (!m_pipeline) {
                print(MES::_err, "<ComputeShaderAdvanced> 创建计算管线失败");
                return false;
            }

            return true;
        }

        void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1) {
            if (!m_initialized || !m_command_pool) return;

            auto cmd = m_command_pool->create_command_buffer();
            if (!cmd) return;

            cmd->begin();
            cmd->dispatch(x, y, z);
            cmd->end();
        }

        void dispatch_async(uint32_t x, uint32_t y, uint32_t z, 
                           std::function<void(bool)> callback = nullptr) {
            if (!m_initialized) {
                if (callback) callback(false);
                return;
            }

            dispatch(x, y, z);
            if (callback) callback(true);
        }

        void dispatch_multi_gpu(const std::vector<gpu_work_item>& items) {
            auto& manager = multi_gpu_manager::instance();
            
            for (const auto& item : items) {
                uint32_t gpu_idx = manager.select_optimal_gpu(item);
                auto* dev = manager.get_device(gpu_idx);
                
                if (dev) {
                    dispatch(item.group_count_x, item.group_count_y, item.group_count_z);
                }
            }
        }

        std::unique_ptr<buffer> create_storage_buffer(size_t size) {
            if (!m_device) return nullptr;
            return m_device->create_buffer(size, buffer_type::storage, 
                                          buffer_usage::storage_buffer, 
                                          memory_property::device_local);
        }

        bool is_initialized() const { return m_initialized; }
        device* get_device() const { return m_device.get(); }
        uint32_t get_gpu_index() const { return m_gpu_index; }

    private:
        bool m_initialized = false;
        std::shared_ptr<device> m_device;
        std::unique_ptr<command_pool> m_command_pool;
        std::shared_ptr<shader> m_shader;
        std::unique_ptr<pipeline_layout> m_layout;
        std::unique_ptr<compute_pipeline> m_pipeline;
        uint32_t m_gpu_index = 0;
    };

}
