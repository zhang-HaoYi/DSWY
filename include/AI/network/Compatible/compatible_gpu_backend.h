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

namespace AI {
namespace network {
namespace compatible {

// 使用gpu命名空间中的类型
using ::AI::network::gpu::gpu_backend_type;
using ::AI::network::gpu::gpu_backend;
using ::AI::network::gpu::gpu_buffer;
using ::AI::network::gpu::gpu_compute_manager;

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

        // 初始化GPU dispatch helper
        auto device = m_gpu_backend.get_device();
        if (device) {
            m_dispatch_helper = std::make_unique<gpu_dispatch_helper>();
            if (!m_dispatch_helper->initialize(device)) {
                print(MES::_war, "<Compatible_GPU> GPU dispatch初始化失败，将使用CPU回退");
                m_dispatch_helper.reset();
            } else {
                print(MES::_inf, "<Compatible_GPU> GPU dispatch初始化成功");
            }
        }

        m_initialized = true;

        print(MES::_inf, "<Compatible_GPU> GPU后端初始化成功: " +
              gpu_backend_type_to_string(m_gpu_backend.get_backend_type()));

        return true;
    }
    
    void shutdown() {
        if (!m_initialized) return;

        m_dispatch_helper.reset();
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
    
    // ========== 缓冲区管理 ==========
    
    gpu_buffer create_buffer(size_t element_count) {
        // 尝试从池中获取
        auto it = m_buffer_pool.find(element_count);
        if (it != m_buffer_pool.end() && !it->second.empty()) {
            gpu_buffer buf = std::move(it->second.back());
            it->second.pop_back();
            return buf;
        }
        
        // 创建新缓冲区
        return m_gpu_backend.create_buffer(element_count);
    }
    
    void return_buffer(gpu_buffer&& buf) {
        if (m_buffer_pool.size() < m_config.max_buffer_pool_size) {
            m_buffer_pool[buf.element_count].push_back(std::move(buf));
        }
    }
    
    bool upload(gpu_buffer& buf) {
        return m_gpu_backend.upload_to_gpu(buf);
    }
    
    bool download(gpu_buffer& buf) {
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
    bool run_max_pool_same(const std::vector<float>& input, std::vector<float>& output,
                           int batch_size, int channels, int height, int width, int pool_size) {
        m_stats.total_ops++;

        if (!m_gpu_available) {
            m_stats.cpu_fallbacks++;
            return run_max_pool_cpu(input, output, batch_size, channels, height, width, pool_size);
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_dispatch_helper && m_dispatch_helper->is_initialized();
        bool success = false;

        if (use_gpu) {
            success = m_dispatch_helper->dispatch_max_pool2d_same(
                input, output, batch_size, channels, height, width, pool_size,
                m_gpu_backend.get_backend_type()
            );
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

        return success;
    }
    
    // 拼接操作（GPU加速）
    bool run_concat_2(const std::vector<float>& tensor_a, const std::vector<float>& tensor_b,
                      std::vector<float>& output, int batch_size,
                      int channels_a, int channels_b, int height, int width) {
        m_stats.total_ops++;

        if (!m_gpu_available) {
            m_stats.cpu_fallbacks++;
            return run_concat_2_cpu(tensor_a, tensor_b, output,
                                   batch_size, channels_a, channels_b, height, width);
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_dispatch_helper && m_dispatch_helper->is_initialized();
        bool success = false;

        if (use_gpu) {
            success = m_dispatch_helper->dispatch_concat_2(
                tensor_a, tensor_b, output,
                batch_size, channels_a, channels_b, height, width,
                m_gpu_backend.get_backend_type()
            );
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

        return success;
    }
    
    // DFL解码操作（GPU加速）
    bool run_dfl_decode(const std::vector<float>& feature_map, std::vector<float>& decoded,
                        int batch_size, int height, int width, int channels,
                        int reg_max, int stride) {
        m_stats.total_ops++;

        if (!m_gpu_available) {
            m_stats.cpu_fallbacks++;
            return run_dfl_decode_cpu(feature_map, decoded,
                                     batch_size, height, width, channels, reg_max, stride);
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_dispatch_helper && m_dispatch_helper->is_initialized();
        bool success = false;

        if (use_gpu) {
            success = m_dispatch_helper->dispatch_dfl_decode(
                feature_map, decoded,
                batch_size, height, width, channels, reg_max, stride,
                m_gpu_backend.get_backend_type()
            );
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

        return success;
    }
    
    // Sigmoid激活函数（GPU加速）
    bool run_sigmoid(const std::vector<float>& input, std::vector<float>& output) {
        m_stats.total_ops++;

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_gpu_available && m_dispatch_helper && m_dispatch_helper->is_initialized();
        bool success = false;

        if (use_gpu) {
            success = m_dispatch_helper->dispatch_activation(
                input, output,
                gpu::shader_type::SIGMOID,
                m_gpu_backend.get_backend_type()
            );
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

        return success;
    }
    
    // SiLU激活函数（GPU加速）
    bool run_silu(const std::vector<float>& input, std::vector<float>& output) {
        m_stats.total_ops++;

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_gpu_available && m_dispatch_helper && m_dispatch_helper->is_initialized();
        bool success = false;

        if (use_gpu) {
            success = m_dispatch_helper->dispatch_activation(
                input, output,
                gpu::shader_type::SILU,
                m_gpu_backend.get_backend_type()
            );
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

        return success;
    }
    
    // 逐元素加法（残差连接，GPU加速）
    bool run_elementwise_add(const std::vector<float>& a, const std::vector<float>& b,
                             std::vector<float>& output) {
        m_stats.total_ops++;

        auto start = std::chrono::high_resolution_clock::now();

        // 尝试GPU dispatch
        bool use_gpu = m_gpu_available && m_dispatch_helper && m_dispatch_helper->is_initialized();
        bool success = false;

        if (use_gpu) {
            success = m_dispatch_helper->dispatch_elementwise_add(
                a, b, output,
                m_gpu_backend.get_backend_type()
            );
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

        return success;
    }
    
    // ========== 性能测试 ==========
    
    std::string benchmark() {
        std::ostringstream oss;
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
    gpu_backend m_gpu_backend;
    gpu_op_stats m_stats;
    std::unique_ptr<gpu_dispatch_helper> m_dispatch_helper;  // GPU dispatch辅助类

    // 缓冲区池
    std::map<size_t, std::vector<gpu_buffer>> m_buffer_pool;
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
