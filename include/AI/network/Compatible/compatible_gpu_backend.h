// compatible_gpu_backend.h - 兼容模块GPU后端管理器
// 为YOLOv8等兼容层提供统一的GPU加速接口
//
// 功能：
// - 统一管理兼容模块的GPU后端
// - 提供YOLOv8专用GPU操作（池化、拼接、DFL解码等）
// - CPU/GPU自动回退机制
// - GPU缓冲区生命周期管理
// - RHI调度器集成（已完成）

#pragma once

#include "../gpu/gpu_backend.h"
#include "../gpu/gpu_backward_dispatcher.h"
#include "../gpu/gpu_forward_dispatcher.h"
#include "gpu/compatible_shaders.h"
#include "gpu_dispatch.h"
#include "../../../message/print.hpp"
#include <memory>
#include <vector>
#include <string>
#include <map>
#include <chrono>
#include <sstream>
#include <algorithm>
#include <mutex>

namespace AI {
namespace network {
namespace compatible {

// 使用gpu命名空间中的类型
using ::AI::network::gpu::gpu_backend_type;
using ::AI::network::gpu::gpu_device_manager;
using ::AI::network::gpu::gpu_tensor;
using ::AI::network::gpu::gpu_compute_manager;
using ::AI::network::gpu::gpu_backward_dispatcher;
using ::AI::network::gpu::gpu_forward_dispatcher;

// GPU后端类型转字符串
inline std::string gpu_backend_type_to_string(gpu_backend_type type) {
    switch (type) {
        case gpu_backend_type::none: return "none";
        case gpu_backend_type::opengl: return "OpenGL";
        case gpu_backend_type::directx12: return "DirectX12";
        case gpu_backend_type::vulkan: return "Vulkan";
        case gpu_backend_type::metal: return "Metal";
        default: return "unknown";
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// GPU/CPU对拍调试API（实现在gpu_dispatch.h中）
// ═══════════════════════════════════════════════════════════════════════════
// 使用方式：
//   set_gpu_cpu_debug(true);   // 开启调试对拍
//   set_gpu_cpu_debug(false);  // 关闭调试对拍（默认）
//
// 开启后，GPU路径每个算子运算完成后会立即进行CPU运算对拍，
// 输出max_diff和mean_diff日志，max_diff应在2以下。
//
// 函数声明位于 gpu_dispatch.h 中：
//   void set_gpu_cpu_debug(bool enabled);
//   bool is_gpu_cpu_debug_enabled();

// 兼容模块GPU配置
struct compatible_gpu_config {
    gpu_backend_type preferred_backend = gpu_backend_type::none;
    bool auto_fallback = true;           // GPU不可用时自动回退CPU
    bool enable_profiling = false;       // 启用性能分析
    size_t max_buffer_pool_size = 64;    // 缓冲池最大大小
};

// GPU操作统计
struct gpu_op_stats {
    int total_ops = 0;
    int gpu_ops = 0;
    int cpu_fallbacks = 0;
    float total_gpu_time_ms = 0.0f;
    float total_cpu_time_ms = 0.0f;
    
    void reset() {
        total_ops = 0;
        gpu_ops = 0;
        cpu_fallbacks = 0;
        total_gpu_time_ms = 0.0f;
        total_cpu_time_ms = 0.0f;
    }
    
    float gpu_ratio() const {
        return total_ops > 0 ? static_cast<float>(gpu_ops) / total_ops : 0.0f;
    }
};

// 兼容模块GPU后端管理器（单例）
class compatible_gpu_manager {
public:
    static compatible_gpu_manager& instance() {
        static compatible_gpu_manager mgr;
        return mgr;
    }
    
    // ========== 初始化与关闭 ==========

    bool initialize(const compatible_gpu_config& config = compatible_gpu_config{}) {
        if (m_initialized) {
            print(MES::_war, "<Compatible_GPU> GPU后端已初始化");
            return true;
        }

        m_config = config;

        // 初始化GPU后端
        if (!m_gpu_backend.initialize(config.preferred_backend)) {
            if (config.auto_fallback) {
                print(MES::_war, "<Compatible_GPU> GPU不可用，将使用CPU回退");
                m_gpu_available = false;
                m_initialized = true;
                return true;
            }
            return false;
        }

        m_gpu_available = true;

        // 初始化GPU dispatcher
        auto device = m_gpu_backend.get_device();
        if (device) {
            m_dispatcher = std::make_unique<gpu_dispatcher>();
            if (!m_dispatcher->initialize(m_gpu_backend)) {
                print(MES::_war, "<Compatible_GPU> GPU dispatcher初始化失败，将使用CPU回退");
                m_dispatcher.reset();
            } else {
                print(MES::_inf, "<Compatible_GPU> GPU dispatcher初始化成功");
            }
            
            // 初始化backward dispatcher
            if (m_backward_dispatcher.initialize(m_gpu_backend)) {
                print(MES::_inf, "<Compatible_GPU> backward GPU加速已启用");
            } else {
                print(MES::_war, "<Compatible_GPU> backward GPU加速初始化失败，使用CPU回退");
            }
            
            // 初始化forward dispatcher
            if (m_forward_dispatcher.initialize(m_gpu_backend)) {
                print(MES::_inf, "<Compatible_GPU> forward GPU加速已启用");
            } else {
                print(MES::_war, "<Compatible_GPU> forward GPU加速初始化失败，使用CPU回退");
            }
        }

        m_initialized = true;

        print(MES::_inf, "<Compatible_GPU> GPU后端初始化成功: " +
              gpu_backend_type_to_string(m_gpu_backend.get_backend_type()));

        return true;
    }
    
    void shutdown() {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        if (!m_initialized) return;

        m_dispatcher.reset();
        m_gpu_backend.shutdown();
        m_buffer_pool.clear();
        m_initialized = false;
        m_gpu_available = false;

        print(MES::_inf, "<Compatible_GPU> GPU后端已关闭");
    }
    
    // ========== 状态查询 ==========
    
    bool is_initialized() const { return m_initialized; }
    bool is_gpu_available() const { return m_gpu_available; }
    
    gpu_backend_type get_backend_type() const {
        return m_gpu_available ? m_gpu_backend.get_backend_type() 
                               : gpu_backend_type::none;
    }
    
    gpu_backend& get_backend() { return m_gpu_backend; }
    
    const gpu_op_stats& get_stats() const { return m_stats; }
    void reset_stats() { m_stats.reset(); }

    // backward GPU 加速器（供 backward_dag 直接调用）
    gpu_backward_dispatcher& get_backward_dispatcher() { return m_backward_dispatcher; }
    
    // forward GPU 加速器（供 forward_gpu_sequential 调用）
    gpu_forward_dispatcher& get_forward_dispatcher() { return m_forward_dispatcher; }
    
    // ========== 缓冲区管理 ==========
    
    gpu_tensor create_buffer(size_t element_count) {
        // 尝试从池中获取
        auto it = m_buffer_pool.find(element_count);
        if (it != m_buffer_pool.end() && !it->second.empty()) {
            gpu_tensor buf = std::move(it->second.back());
            it->second.pop_back();
            return buf;
        }
        
        // 创建新缓冲区
        return m_gpu_backend.create_buffer(element_count);
    }
    
    void return_buffer(gpu_tensor&& buf) {
        if (m_buffer_pool.size() < m_config.max_buffer_pool_size) {
            m_buffer_pool[buf.element_count].push_back(std::move(buf));
        }
    }
    
    result<void> upload(gpu_tensor& buf) {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        return m_gpu_backend.upload_to_gpu(buf);
    }

    result<void> download(gpu_tensor& buf) {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        return m_gpu_backend.download_from_gpu(buf);
    }
    
    // ========== YOLOv8专用GPU操作 ==========

    // 注意：GPU着色器已在 gpu/compatible_shaders.h 中定义
    // RHI调度器已集成，现在使用真正的GPU dispatch
    //
    // GPU加速状态：
    // 1. ✅ GPU着色器定义（pooling_shaders.h, concat_shaders.h, dfl_decode_shaders.h）
    // 2. ✅ RHI调度器集成（gpu_dispatch.h）
    // 3. ✅ GPU dispatch实现（当前状态）
    // 4. ⏳ 性能优化与测试
    //
    // 预期加速比：10-50倍（相比CPU实现）

    // 池化操作（GPU加速）
    result<void> run_max_pool_same(const std::vector<float>& input, std::vector<float>& output,
                           int batch_size, int channels, int height, int width, int pool_size) {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        m_stats.total_ops++;

        if (!m_gpu_available) {
            m_stats.cpu_fallbacks++;
            if (!run_max_pool_cpu(input, output, batch_size, channels, height, width, pool_size)) {
                return result<void>::failure(
                    network_error::gpu_error, "MaxPool CPU回退失败");
            }
            return result<void>::success();
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_dispatcher && m_dispatcher->is_ready();
        bool success = false;

        if (use_gpu) {
            auto r = m_dispatcher->dispatch_max_pool2d_same(
                input, output, batch_size, channels, height, width, pool_size
            );
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> MaxPool GPU dispatch失败: " + r.error_string());
            }
        }

        if (!success) {
            // GPU失败，回退到CPU
            m_stats.cpu_fallbacks++;
            success = run_max_pool_cpu(input, output, batch_size, channels, height, width, pool_size);
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        if (!success) {
            return result<void>::failure(
                network_error::gpu_error, "MaxPool执行失败（CPU回退也失败）");
        }
        return result<void>::success();
    }
    
    // 拼接操作（GPU加速）
    result<void> run_concat_2(const std::vector<float>& tensor_a, const std::vector<float>& tensor_b,
                      std::vector<float>& output, int batch_size,
                      int channels_a, int channels_b, int height, int width) {
        m_stats.total_ops++;

        if (!m_gpu_available) {
            m_stats.cpu_fallbacks++;
            if (!run_concat_2_cpu(tensor_a, tensor_b, output,
                                 batch_size, channels_a, channels_b, height, width)) {
                return result<void>::failure(
                    network_error::gpu_error, "Concat2 CPU回退失败");
            }
            return result<void>::success();
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_dispatcher && m_dispatcher->is_ready();
        bool success = false;

        if (use_gpu) {
            auto r = m_dispatcher->dispatch_concat_2(
                tensor_a, tensor_b, output,
                batch_size, channels_a, channels_b, height, width
            );
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> Concat2 GPU dispatch失败: " + r.error_string());
            }
        }

        if (!success) {
            // GPU失败，回退到CPU
            m_stats.cpu_fallbacks++;
            success = run_concat_2_cpu(tensor_a, tensor_b, output,
                                      batch_size, channels_a, channels_b, height, width);
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        if (!success) {
            return result<void>::failure(
                network_error::gpu_error, "Concat2执行失败（CPU回退也失败）");
        }
        return result<void>::success();
    }
    
    // DFL解码操作（GPU加速）
    result<void> run_dfl_decode(const std::vector<float>& feature_map, std::vector<float>& decoded,
                        int batch_size, int height, int width, int channels,
                        int reg_max, int stride) {
         if (!m_gpu_available) {
            m_stats.cpu_fallbacks++;
            if (!run_dfl_decode_cpu(feature_map, decoded,
                                   batch_size, height, width, channels, reg_max, stride)) {
                return result<void>::failure(
                    network_error::gpu_error, "DFL解码 CPU回退失败");
            }
            return result<void>::success();
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_dispatcher && m_dispatcher->is_ready();
        bool success = false;

        if (use_gpu) {
            auto r = m_dispatcher->dispatch_dfl_decode(
                feature_map, decoded,
                batch_size, height, width, channels, reg_max, stride
            );
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> DFL解码 GPU dispatch失败: " + r.error_string());
            }
        }

        if (!success) {
            // GPU失败，回退到CPU
            m_stats.cpu_fallbacks++;
            success = run_dfl_decode_cpu(feature_map, decoded,
                                        batch_size, height, width, channels, reg_max, stride);
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        if (!success) {
            return result<void>::failure(
                network_error::gpu_error, "DFL解码执行失败（CPU回退也失败）");
        }
        return result<void>::success();
    }
    
    // Sigmoid激活函数（GPU加速）
    result<void> run_sigmoid(const std::vector<float>& input, std::vector<float>& output) {
        m_stats.total_ops++;

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_gpu_available && m_dispatcher && m_dispatcher->is_ready();
        bool success = false;

        if (use_gpu) {
            auto r = m_dispatcher->dispatch_sigmoid(input, output);
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> Sigmoid GPU dispatch失败: " + r.error_string());
            }
        }

        if (!success) {
            // GPU失败，回退到CPU
            m_stats.cpu_fallbacks++;
            output.resize(input.size());
            for (size_t i = 0; i < input.size(); ++i) {
                output[i] = 1.0f / (1.0f + std::exp(-input[i]));
            }
            success = true;
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        return result<void>::success();
    }
    
    // SiLU激活函数（GPU加速）
    result<void> run_silu(const std::vector<float>& input, std::vector<float>& output) {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        m_stats.total_ops++;

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_gpu_available && m_dispatcher && m_dispatcher->is_ready();
        bool success = false;

        if (use_gpu) {
            auto r = m_dispatcher->dispatch_silu(input, output);
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> SiLU GPU dispatch失败: " + r.error_string());
            }
        }

        if (!success) {
            // GPU失败，回退到CPU
            m_stats.cpu_fallbacks++;
            output.resize(input.size());
            for (size_t i = 0; i < input.size(); ++i) {
                float x = input[i];
                output[i] = x / (1.0f + std::exp(-x));
            }
            success = true;
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        return result<void>::success();
    }
    
    // 逐元素加法（残差连接，GPU加速）
    result<void> run_elementwise_add(const std::vector<float>& a, const std::vector<float>& b,
                             std::vector<float>& output) {
       auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_gpu_available && m_dispatcher && m_dispatcher->is_ready();
        bool success = false;

        if (use_gpu) {
            auto r = m_dispatcher->dispatch_elementwise_add(a, b, output);
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> ElementwiseAdd GPU dispatch失败: " + r.error_string());
            }
        }

        if (!success) {
            // GPU失败，回退到CPU
            m_stats.cpu_fallbacks++;
            output.resize(a.size());
            for (size_t i = 0; i < a.size(); ++i) {
                output[i] = a[i] + b[i];
            }
            success = true;
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        return result<void>::success();
    }

    // ========== 反向传播操作 ==========

    // Conv2d 反向传播
    result<void> run_conv2d_backward(
        const std::vector<float>& input,
        const std::vector<float>& weights,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        std::vector<float>& grad_weights,
        std::vector<float>& grad_bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    ) {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        m_stats.total_ops++;

        auto start = std::chrono::high_resolution_clock::now();

        bool use_gpu = m_gpu_available && m_backward_dispatcher.is_ready();
        bool success = false;

        if (use_gpu) {
            auto r = m_backward_dispatcher.dispatch_conv2d_backward(
                input, weights, grad_output,
                grad_input, grad_weights, grad_bias,
                batch, in_channels, out_channels, height, width,
                kernel_size, stride, padding, out_height, out_width);
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> Conv2d backward GPU失败: {}", r.error_string());
            }
        }

        if (!success) {
            // GPU失败，回退到CPU
            m_stats.cpu_fallbacks++;
            grad_input.assign(input.size(), 0.0f);
            grad_weights.assign(weights.size(), 0.0f);
            grad_bias.assign(out_channels, 0.0f);
            
            for (int b = 0; b < batch; b++) {
                for (int oc = 0; oc < out_channels; oc++) {
                    for (int oy = 0; oy < out_height; oy++) {
                        for (int ox = 0; ox < out_width; ox++) {
                            int go_idx = ((b * out_channels + oc) * out_height + oy) * out_width + ox;
                            float g = grad_output[go_idx];
                            
                            // grad_bias
                            grad_bias[oc] += g;
                            
                            for (int ic = 0; ic < in_channels; ic++) {
                                for (int ky = 0; ky < kernel_size; ky++) {
                                    for (int kx = 0; kx < kernel_size; kx++) {
                                        int in_y = oy * stride + ky - padding;
                                        int in_x = ox * stride + kx - padding;
                                        if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                                            int in_idx = ((b * in_channels + ic) * height + in_y) * width + in_x;
                                            int w_idx = ((oc * in_channels + ic) * kernel_size + ky) * kernel_size + kx;
                                            grad_input[in_idx] += g * weights[w_idx];
                                            grad_weights[w_idx] += input[in_idx] * g;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            success = true;
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        return result<void>::success();
    }

    // Conv2d 反向传播（batched，一次处理整个 batch，可传入预缓存的 weights buffer）
    result<void> run_conv2d_backward_batched(
        const std::vector<float>& input,
        const std::vector<float>& weights,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        std::vector<float>& grad_weights,
        std::vector<float>& grad_bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width,
        const gpu_tensor* cached_weights_buf = nullptr
    ) {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        m_stats.total_ops++;

        auto start = std::chrono::high_resolution_clock::now();

        bool use_gpu = m_gpu_available && m_backward_dispatcher.is_ready()
                       && cached_weights_buf && cached_weights_buf->buffer;
        bool success = false;

        if (use_gpu) {
            auto r = m_backward_dispatcher.dispatch_conv2d_backward_batched(
                *cached_weights_buf,
                input, weights, grad_output,
                grad_input, grad_weights, grad_bias,
                batch, in_channels, out_channels, height, width,
                kernel_size, stride, padding, out_height, out_width);
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> Conv2d batched backward GPU失败: {}", r.error_string());
            }
        }

        if (!success) {
            // 无缓存或 GPU 失败，回退到 CPU
            m_stats.cpu_fallbacks++;
            grad_input.assign(input.size(), 0.0f);
            grad_weights.assign(weights.size(), 0.0f);
            grad_bias.assign(out_channels, 0.0f);

            for (int b = 0; b < batch; b++) {
                for (int oc = 0; oc < out_channels; oc++) {
                    for (int oy = 0; oy < out_height; oy++) {
                        for (int ox = 0; ox < out_width; ox++) {
                            int go_idx = ((b * out_channels + oc) * out_height + oy) * out_width + ox;
                            float g = grad_output[go_idx];
                            grad_bias[oc] += g;
                            for (int ic = 0; ic < in_channels; ic++) {
                                for (int ky = 0; ky < kernel_size; ky++) {
                                    for (int kx = 0; kx < kernel_size; kx++) {
                                        int in_y = oy * stride + ky - padding;
                                        int in_x = ox * stride + kx - padding;
                                        if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                                            int in_idx = ((b * in_channels + ic) * height + in_y) * width + in_x;
                                            int w_idx = ((oc * in_channels + ic) * kernel_size + ky) * kernel_size + kx;
                                            grad_input[in_idx] += g * weights[w_idx];
                                            grad_weights[w_idx] += input[in_idx] * g;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        return result<void>::success();
    }

    // MaxPool2d 反向传播
    result<void> run_maxpool_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    ) {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        m_stats.total_ops++;

        auto start = std::chrono::high_resolution_clock::now();

        bool use_gpu = m_gpu_available && m_backward_dispatcher.is_ready();
        bool success = false;

        if (use_gpu) {
            auto r = m_backward_dispatcher.dispatch_maxpool_backward(
                input, grad_output, grad_input,
                channels, height, width, pool_size, stride, out_height, out_width);
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> MaxPool backward GPU失败: {}", r.error_string());
            }
        }

        if (!success) {
            // GPU失败，回退到CPU
            m_stats.cpu_fallbacks++;
            grad_input.assign(input.size(), 0.0f);
            for (int c = 0; c < channels; c++) {
                for (int oy = 0; oy < out_height; oy++) {
                    for (int ox = 0; ox < out_width; ox++) {
                        float max_val = -1e38f;
                        int max_idx = -1;
                        for (int py = 0; py < pool_size; py++) {
                            for (int px = 0; px < pool_size; px++) {
                                int in_y = oy * stride + py;
                                int in_x = ox * stride + px;
                                if (in_y >= 0 && in_y < height && in_x >= 0 && in_x < width) {
                                    int in_idx = (c * height + in_y) * width + in_x;
                                    if (input[in_idx] > max_val) {
                                        max_val = input[in_idx];
                                        max_idx = in_idx;
                                    }
                                }
                            }
                        }
                        if (max_idx >= 0) {
                            grad_input[max_idx] += grad_output[(c * out_height + oy) * out_width + ox];
                        }
                    }
                }
            }
            success = true;
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        return result<void>::success();
    }

    // Activation 反向传播
    result<void> run_activation_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int element_count, int act_type, float alpha = 0.01f
    ) {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        m_stats.total_ops++;

        auto start = std::chrono::high_resolution_clock::now();

        bool use_gpu = m_gpu_available && m_backward_dispatcher.is_ready();
        bool success = false;

        if (use_gpu) {
            auto r = m_backward_dispatcher.dispatch_activation_backward(
                input, grad_output, grad_input, element_count, act_type, alpha);
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> Activation backward GPU失败: {}", r.error_string());
            }
        }

        if (!success) {
            // GPU失败，回退到CPU
            m_stats.cpu_fallbacks++;
            grad_input.resize(element_count);
            for (int i = 0; i < element_count; i++) {
                float x = input[i];
                float g = grad_output[i];
                float grad = g;
                if (act_type == 0) grad = (x > 0) ? g : 0;
                else if (act_type == 3) grad = (x > 0) ? g : alpha * g;
                else if (act_type == 6) { float s = 1.0f/(1.0f+exp(-x)); grad = s*(1-s)*g; }
                else if (act_type == 2) { float t = tanh(x); grad = (1-t*t)*g; }
                grad_input[i] = grad;
            }
            success = true;
        } else {
            m_stats.gpu_ops++;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed = std::chrono::duration<float, std::milli>(end - start).count();

        if (success && use_gpu) {
            m_stats.total_gpu_time_ms += elapsed;
        } else {
            m_stats.total_cpu_time_ms += elapsed;
        }

        return result<void>::success();
    }

    // ========== 性能测试 ==========
    
    std::string benchmark() {
        std::ostringstream oss;
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        oss << "=== 兼容模块GPU性能测试 ===\n";
        
        if (!m_gpu_available) {
            oss << "GPU不可用，跳过测试\n";
            return oss.str();
        }
        
        // 测试矩阵乘法
        float matmul_time = m_gpu_backend.benchmark_matmul(512, 10);
        oss << "矩阵乘法(512x512): " << matmul_time << " ms\n";
        
        return oss.str();
    }
    
    // 获取状态报告
    std::string get_status() const {
        std::lock_guard<std::recursive_mutex> lock(mtx_);
        std::ostringstream oss;
        oss << "=== 兼容模块GPU状态 ===\n";
        oss << "初始化: " << (m_initialized ? "是" : "否") << "\n";
        oss << "GPU可用: " << (m_gpu_available ? "是" : "否") << "\n";
        
        if (m_gpu_available) {
            oss << "后端类型: " << gpu_backend_type_to_string(m_gpu_backend.get_backend_type()) << "\n";
        }
        
        oss << "\n操作统计:\n";
        oss << "  总操作数: " << m_stats.total_ops << "\n";
        oss << "  GPU操作数: " << m_stats.gpu_ops << "\n";
        oss << "  CPU回退数: " << m_stats.cpu_fallbacks << "\n";
        oss << "  GPU使用率: " << (m_stats.gpu_ratio() * 100.0f) << "%\n";
        oss << "  GPU耗时: " << m_stats.total_gpu_time_ms << " ms\n";
        oss << "  CPU耗时: " << m_stats.total_cpu_time_ms << " ms\n";
        
        return oss.str();
    }

private:
    compatible_gpu_manager() = default;
    ~compatible_gpu_manager() { shutdown(); }
    compatible_gpu_manager(const compatible_gpu_manager&) = delete;
    compatible_gpu_manager& operator=(const compatible_gpu_manager&) = delete;
    
    // CPU回退实现
    bool run_max_pool_cpu(const std::vector<float>& input, std::vector<float>& output,
                          int batch_size, int channels, int height, int width, int pool_size) {
        output.resize(input.size());
        int pad = pool_size / 2;
        int spatial_size = height * width;
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < channels; ++c) {
                for (int h = 0; h < height; ++h) {
                    for (int w = 0; w < width; ++w) {
                        float max_val = -1e30f;
                        
                        for (int kh = 0; kh < pool_size; ++kh) {
                            for (int kw = 0; kw < pool_size; ++kw) {
                                int ih = std::max(0, std::min(h + kh - pad, height - 1));
                                int iw = std::max(0, std::min(w + kw - pad, width - 1));
                                
                                int idx = b * channels * spatial_size +
                                         c * spatial_size +
                                         ih * width + iw;
                                max_val = std::max(max_val, input[idx]);
                            }
                        }
                        
                        int out_idx = b * channels * spatial_size +
                                     c * spatial_size +
                                     h * width + w;
                        output[out_idx] = max_val;
                    }
                }
            }
        }
        
        return true;
    }
    
    bool run_concat_2_cpu(const std::vector<float>& tensor_a, const std::vector<float>& tensor_b,
                          std::vector<float>& output, int batch_size, 
                          int channels_a, int channels_b, int height, int width) {
        int total_channels = channels_a + channels_b;
        int spatial_size = height * width;
        output.resize(batch_size * total_channels * spatial_size);
        
        for (int b = 0; b < batch_size; ++b) {
            for (int c = 0; c < total_channels; ++c) {
                for (int s = 0; s < spatial_size; ++s) {
                    int out_idx = b * total_channels * spatial_size + c * spatial_size + s;
                    int src_idx = b * (c < channels_a ? channels_a : channels_b) * spatial_size +
                                 (c % (c < channels_a ? channels_a : channels_b)) * spatial_size + s;
                    
                    output[out_idx] = (c < channels_a) ? tensor_a[src_idx] : tensor_b[src_idx];
                }
            }
        }
        
        return true;
    }
    
    bool run_dfl_decode_cpu(const std::vector<float>& feature_map, std::vector<float>& decoded,
                            int batch_size, int height, int width, int channels, 
                            int reg_max, int stride) {
        int spatial_size = height * width;
        int num_boxes = batch_size * spatial_size;
        decoded.resize(num_boxes * 4);
        
        for (int b = 0; b < batch_size; ++b) {
            for (int h = 0; h < height; ++h) {
                for (int w = 0; w < width; ++w) {
                    int spatial_idx = b * spatial_size + h * width + w;
                    
                    for (int box_dim = 0; box_dim < 4; ++box_dim) {
                        // Softmax + 期望值计算
                        float max_val = -1e30f;
                        for (int i = 0; i < reg_max; ++i) {
                            int fm_idx = b * channels * spatial_size +
                                        (box_dim * reg_max + i) * spatial_size +
                                        h * width + w;
                            max_val = std::max(max_val, feature_map[fm_idx]);
                        }
                        
                        float sum_exp = 0.0f;
                        float weighted_sum = 0.0f;
                        for (int i = 0; i < reg_max; ++i) {
                            int fm_idx = b * channels * spatial_size +
                                        (box_dim * reg_max + i) * spatial_size +
                                        h * width + w;
                            float exp_val = std::exp(feature_map[fm_idx] - max_val);
                            sum_exp += exp_val;
                            weighted_sum += exp_val * static_cast<float>(i);
                        }
                        
                        float value = weighted_sum / sum_exp;
                        
                        // 坐标转换
                        if (box_dim >= 2) {
                            value = std::exp(value) * stride;
                        } else {
                            value = (value + (box_dim == 0 ? w : h)) * stride;
                        }
                        
                        decoded[spatial_idx * 4 + box_dim] = value;
                    }
                }
            }
        }
        
        return true;
    }
    
    bool m_initialized = false;
    bool m_gpu_available = false;
    compatible_gpu_config m_config;
    gpu_device_manager m_gpu_backend;
    gpu_op_stats m_stats;
    std::unique_ptr<gpu_dispatcher> m_dispatcher;  // GPU dispatcher辅助类
    gpu_backward_dispatcher m_backward_dispatcher;  // backward分块调度器
    gpu_forward_dispatcher m_forward_dispatcher;    // forward分块调度器

    // 缓冲区池
    std::map<size_t, std::vector<gpu_tensor>> m_buffer_pool;

    mutable std::recursive_mutex mtx_;
};

// 便捷函数
inline bool initialize_compatible_gpu(const compatible_gpu_config& config = compatible_gpu_config{}) {
    return compatible_gpu_manager::instance().initialize(config);
}

inline void shutdown_compatible_gpu() {
    compatible_gpu_manager::instance().shutdown();
}

inline bool is_compatible_gpu_available() {
    return compatible_gpu_manager::instance().is_gpu_available();
}

} // namespace compatible
} // namespace network
} // namespace AI
