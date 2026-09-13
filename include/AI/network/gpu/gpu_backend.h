// gpu_device_manager.h - GPU 计算后端声明
// 提供 GPU 加速的神经网络计算
//
// 功能：
// - 矩阵乘法
// - 逐元素运算
// - 激活函数
// - 卷积运算
// - 性能基准测试

#pragma once

// RHI 精确依赖（仅计算着色器相关核心，避免拉入整个渲染管线）
#include "../../../rhi/context.h"
#include "../../../rhi/compute_shader.h"
#include "../../../rhi/descriptor_set.h"
#include "../core/parallel.h"
#include "../core/error.h"
#include "../../../message/print.hpp"
#include "shaders/shader_registry.h"  // 双后端统一 getter（GLSL/HLSL）；gpu_backend_type 定义于其顶层命名空间
#include <memory>
#include <vector>
#include <string>
#include <functional>
#include <chrono>
#include <unordered_map>
#include <random>
#include <cstring>

// RHI 显存缓冲池前向声明（完整定义仅在实现文件中需要，避免 AI→RHI 头循环）
namespace rhi { class buffer_pool; }

namespace AI {
namespace network {
namespace gpu {

// ═══════════════════════════════════════════════════════════════════════════
// GPU/CPU对拍调试开关
// ═══════════════════════════════════════════════════════════════════════════
// 使用方式：
//   AI::network::gpu::set_gpu_cpu_debug(true);   // 开启调试对拍
//   AI::network::gpu::set_gpu_cpu_debug(false);  // 关闭调试对拍（默认）
//
// 开启后，GPU路径每个算子运算完成后会立即进行CPU运算对拍，
// 输出max_diff和mean_diff日志，max_diff应在2以下。

inline bool& gpu_cpu_debug_enabled() {
    static bool enabled = false;
    return enabled;
}

inline void set_gpu_cpu_debug(bool enabled) {
    gpu_cpu_debug_enabled() = enabled;
}

inline bool is_gpu_cpu_debug_enabled() {
    return gpu_cpu_debug_enabled();
}

// 计算后端类型
enum class compute_backend {
    CPU,
    GPU
};

// GPU 设备信息
struct gpu_device_info {
    gpu_backend_type backend = gpu_backend_type::none;
    std::string device_name;
    size_t vram_mb = 0;
    uint32_t compute_units = 0;
    uint32_t max_work_group_size = 0;
    bool is_initialized = false;
};

// ========== P1 扩展：后端选择工具函数 ==========

// 获取当前平台的后端优先级列表
inline std::vector<gpu_backend_type> get_platform_priority() {
#if defined(_WIN32) || defined(_WIN64)
    return {gpu_backend_type::directx12, gpu_backend_type::opengl};
#elif defined(__APPLE__)
    return {gpu_backend_type::metal, gpu_backend_type::opengl};
#else
    return {gpu_backend_type::vulkan, gpu_backend_type::opengl};
#endif
}

// 检查指定后端类型是否可用
inline bool is_backend_available(gpu_backend_type type) {
    switch (type) {
        case gpu_backend_type::directx12:
#if defined(_WIN32) || defined(_WIN64)
            return true;  // Windows 始终可用
#else
            return false;
#endif
        case gpu_backend_type::opengl:
            return true;  // 兼容性最广，始终可用
        case gpu_backend_type::vulkan:
        case gpu_backend_type::metal:
        default:
            return false;  // 需要额外运行时检测
    }
}

// 选择当前平台最佳的可用后端
inline gpu_backend_type select_best_backend() {
    auto priority = get_platform_priority();
    for (auto backend : priority) {
        if (is_backend_available(backend)) {
            return backend;
        }
    }
    return gpu_backend_type::none;
}

// ═══════════════════════════════════════════════════════════════════════════
// 驻留状态（惰性传输模型，见 docs/compose/specs/2026-09-12-gl-lazy-residency-batch-submit-design.md）
// 核心原则：设备一致性 + 最小传输
// ═══════════════════════════════════════════════════════════════════════════
enum class residency {
    host_only,    // 仅 host_data 有效（初始状态，上传前/写回后）
    device_only,  // 仅 GPU 侧有效（算子刚写出，未回读；host_data 是旧值）
    synced        // 两侧一致
};

// GPU 缓冲区
// 使用 shared_ptr 支持共享 GPU buffer（forward 保存到 cache，backward 直接使用）
class gpu_tensor {
public:
    std::shared_ptr<rhi::buffer> buffer;
    size_t element_count = 0;
    std::vector<float> host_data;
    // 驻留状态：标记数据当前在哪侧有效，惰性上传/回读的判定依据
    residency state = residency::host_only;
    // host 侧内容版本号：写入 host_data 时递增，用于权重更新后触发重传
    uint64_t version = 0;

    gpu_tensor() = default;
    ~gpu_tensor() = default;

    gpu_tensor(gpu_tensor&& other) noexcept
        : buffer(std::move(other.buffer)),
          element_count(other.element_count),
          host_data(std::move(other.host_data)),
          state(other.state),
          version(other.version)
    {
        other.element_count = 0;
    }

    gpu_tensor& operator=(gpu_tensor&& other) noexcept {
        if (this != &other) {
            buffer = std::move(other.buffer);
            element_count = other.element_count;
            host_data = std::move(other.host_data);
            state = other.state;
            version = other.version;
            other.element_count = 0;
        }
        return *this;
    }

    gpu_tensor(const gpu_tensor& other) noexcept
        : buffer(other.buffer),
          element_count(other.element_count),
          host_data(other.host_data),
          state(other.state),
          version(other.version)
    {
    }

    gpu_tensor& operator=(const gpu_tensor& other) noexcept {
        if (this != &other) {
            buffer = other.buffer;
            element_count = other.element_count;
            host_data = other.host_data;
            state = other.state;
            version = other.version;
        }
        return *this;
    }

    // 共享 GPU buffer（不复制 host_data）
    gpu_tensor share_buffer() const {
        gpu_tensor result;
        result.buffer = buffer;
        result.element_count = element_count;
        return result;
    }

    size_t size_bytes() const { return element_count * sizeof(float); }
};

// 着色器管线缓存条目
struct shader_pipeline_cache_entry {
    std::unique_ptr<rhi::shader> shader;
    std::unique_ptr<rhi::pipeline_layout> layout;
    std::unique_ptr<rhi::compute_pipeline> pipeline;
    std::vector<rhi::descriptor_binding> bindings;
    bool is_valid = false;
};

// GPU 后端
class gpu_device_manager {
public:
    gpu_device_manager() = default;
    ~gpu_device_manager() { shutdown(); }

    gpu_device_manager(const gpu_device_manager&) = delete;
    gpu_device_manager& operator=(const gpu_device_manager&) = delete;

    // 初始化 GPU 后端
    result<void> initialize(gpu_backend_type preferred = gpu_backend_type::none);

    // 关闭 GPU 后端
    void shutdown();

    // 状态查询（保持不变）
    bool is_initialized() const { return m_initialized; }
    gpu_backend_type get_backend_type() const { return m_backend_type; }
    // 获取设备指针
    rhi::device* get_device() const { return m_device.get(); }
    // 获取设备共享指针（供compute_shader_dispatcher使用）
    std::shared_ptr<rhi::device> get_device_shared() const { return m_device; }
    const gpu_device_info& get_device_info() const { return m_device_info; }

    // 创建缓冲区
    gpu_tensor create_buffer(size_t element_count);

    // 获取 RHI 显存缓冲池（GL 后端启用；DX12 等未接入后端返回 nullptr）
    // 池化缓冲生命周期：gpu_tensor 析构自动归还，retire_until 确认后复用
    std::shared_ptr<rhi::buffer_pool> get_buffer_pool() const { return m_buffer_pool; }

    // 数据传输
    result<void> upload_to_gpu(gpu_tensor& buf);
    result<void> download_from_gpu(gpu_tensor& buf);

    // 惰性驻留：确保缓冲数据已在 GPU 侧可用（设备一致性入口）
    // 仅当 GPU 数据不存在或 host 侧更新过（host_only）时触发一次上传；
    // synced / device_only 直接返回成功，不产生传输
    result<void> ensure_resident(gpu_tensor& buf);

    // 惰性回读：仅当数据仅存在于 GPU 侧（device_only）时下载一次；
    // synced / host_only 为空操作。下载时机应收敛到边界（loss 计算 / 推理输出）
    result<void> sync_to_host(gpu_tensor& buf);

    // 矩阵乘法
    result<void> run_matmul(int M, int N, int K,
                   gpu_tensor& A, gpu_tensor& B, gpu_tensor& C);

    // 逐元素运算
    result<void> run_elementwise_add(size_t count, gpu_tensor& A, gpu_tensor& B, gpu_tensor& C);
    result<void> run_elementwise_mul(size_t count, gpu_tensor& A, gpu_tensor& B, gpu_tensor& C);

    // 激活函数
    result<void> run_activation(size_t count, gpu_tensor& input, gpu_tensor& output, int act_type);

    // 卷积运算
    result<void> run_conv2d(int batch, int in_channels, int out_channels,
                   int height, int width, int kernel_size, int stride, int padding,
                   gpu_tensor& input, gpu_tensor& weights, gpu_tensor& bias, gpu_tensor& output);

    // 性能基准测试
    float benchmark_matmul(int size, int iterations = 10);

    // 获取后端摘要
    std::string get_backend_summary() const;

    // 着色器缓存管理
    void clear_shader_cache();
    size_t get_shader_cache_size() const { return m_shader_cache.size(); }

private:
    // 着色器管线缓存相关
    std::string make_shader_cache_key(const std::string& name, 
                                       const std::vector<uint32_t>& push_constants = {}) const;
    result<void> get_or_create_shader_pipeline(const std::string& cache_key,
                                        const rhi::compute_shader_config& config,
                                        const std::vector<rhi::descriptor_binding>& bindings);
    result<void> ensure_shader_pipeline_ready(const std::string& cache_key);

    gpu_backend_type select_backend(gpu_backend_type preferred);
    bool is_dx12_available();
    bool is_opengl_available();
    std::unique_ptr<rhi::context> create_context(gpu_backend_type type);
    void update_device_info();
    static std::string backend_type_to_string(gpu_backend_type type);

    bool m_initialized = false;
    gpu_backend_type m_backend_type = gpu_backend_type::none;
    std::unique_ptr<rhi::context> m_context;
    std::shared_ptr<rhi::device> m_device;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_dispatcher;
    gpu_device_info m_device_info;

    // 着色器管线缓存（按名称索引）
    std::unordered_map<std::string, shader_pipeline_cache_entry> m_shader_cache;
    std::string m_current_pipeline_key;  // 当前激活的管线

    // RHI 显存缓冲池：create_buffer 优先走池复用，避免每次 dispatch 新建显存
    std::shared_ptr<rhi::buffer_pool> m_buffer_pool;
};

// GPU 层数据
class gpu_layer_data {
public:
    gpu_tensor weights;
    gpu_tensor bias;
    gpu_tensor input;
    gpu_tensor output;
    gpu_tensor gradients;
    gpu_tensor weight_gradients;
    gpu_tensor bias_gradients;

    size_t input_size = 0;
    size_t output_size = 0;
    size_t weight_size = 0;

    void upload_weights(gpu_device_manager& backend) {
        backend.upload_to_gpu(weights);
        if (bias.buffer) {
            backend.upload_to_gpu(bias);
        }
    }

    void download_output(gpu_device_manager& backend) {
        backend.download_from_gpu(output);
    }

    void download_gradients(gpu_device_manager& backend) {
        backend.download_from_gpu(weight_gradients);
        if (bias_gradients.buffer) {
            backend.download_from_gpu(bias_gradients);
        }
    }
};

// GPU 计算管理器（单例）
class gpu_compute_manager {
public:
    static gpu_compute_manager& instance() {
        static gpu_compute_manager mgr;
        return mgr;
    }

    result<void> initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();

    gpu_device_manager& get_backend() { return m_backend; }
    bool is_initialized() const { return m_initialized; }

    std::string get_info() const;
    float benchmark(int matmul_size = 1024, int iterations = 10);

private:
    gpu_compute_manager() = default;
    ~gpu_compute_manager() = default;
    gpu_compute_manager(const gpu_compute_manager&) = delete;
    gpu_compute_manager& operator=(const gpu_compute_manager&) = delete;

    gpu_device_manager m_backend;
    bool m_initialized = false;
};

// ========== 向后兼容别名 ==========
using gpu_backend [[deprecated("Use gpu_device_manager")]] = gpu_device_manager;
using gpu_buffer [[deprecated("Use gpu_tensor")]] = gpu_tensor;

}
}
}
