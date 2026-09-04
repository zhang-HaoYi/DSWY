// gguf_gpu_backend.h - GGUF GPU 后端管理器
// 为 GGUF 模型提供 GPU 加速的量化数据反量化和推理支持
//
// 功能：
// - GGUF 量化类型的 GPU 反量化（Q4_0, Q4_1, Q8_0）
// - 张量数据 GPU 上传/下载
// - CPU/GPU 自动回退机制
// - 与兼容层 GPU 后端集成

#pragma once

#include "gguf_parser.h"
#include "gguf_quant.h"
#include "../compatible_gpu_backend.h"
#include "../../../../message/print.hpp"
#include <memory>
#include <vector>
#include <string>
#include <map>
#include <chrono>
#include <sstream>

namespace AI {
namespace network {
namespace compatible {
namespace gguf {

// GGUF GPU 配置
struct gguf_gpu_config {
    gpu_backend_type preferred_backend = gpu_backend_type::none;
    bool auto_fallback = true;           // GPU 不可用时自动回退 CPU
    bool enable_profiling = false;       // 启用性能分析
    size_t max_tensor_cache_size = 128;  // 张量缓存最大数量
    bool preload_all_tensors = false;    // 预加载所有张量到 GPU
};

// GGUF GPU 操作统计
struct gguf_gpu_stats {
    int total_dequant_ops = 0;
    int gpu_dequant_ops = 0;
    int cpu_dequant_ops = 0;
    float total_gpu_time_ms = 0.0f;
    float total_cpu_time_ms = 0.0f;
    size_t gpu_memory_used = 0;
    size_t cpu_memory_used = 0;

    void reset() {
        total_dequant_ops = 0;
        gpu_dequant_ops = 0;
        cpu_dequant_ops = 0;
        total_gpu_time_ms = 0.0f;
        total_cpu_time_ms = 0.0f;
        gpu_memory_used = 0;
        cpu_memory_used = 0;
    }

    float gpu_ratio() const {
        return total_dequant_ops > 0
            ? static_cast<float>(gpu_dequant_ops) / total_dequant_ops
            : 0.0f;
    }
};

// GGUF GPU 后端管理器（单例）
class gguf_gpu_manager {
public:
    static gguf_gpu_manager& instance() {
        static gguf_gpu_manager mgr;
        return mgr;
    }

    // ========== 初始化与关闭 ==========

    bool initialize(const gguf_gpu_config& config = gguf_gpu_config{}) {
        if (m_initialized) {
            print(MES::_war, "<GGUF_GPU> GPU 后端已初始化");
            return true;
        }

        m_config = config;

        // 初始化兼容层 GPU 后端
        compatible_gpu_config compat_config;
        compat_config.preferred_backend = config.preferred_backend;
        compat_config.auto_fallback = config.auto_fallback;
        compat_config.enable_profiling = config.enable_profiling;

        if (!compatible_gpu_manager::instance().initialize(compat_config)) {
            if (config.auto_fallback) {
                print(MES::_war, "<GGUF_GPU> GPU 不可用，将使用 CPU 回退");
                m_gpu_available = false;
                m_initialized = true;
                return true;
            }
            return false;
        }

        m_gpu_available = compatible_gpu_manager::instance().is_gpu_available();
        m_initialized = true;

        print(MES::_inf, "<GGUF_GPU> GPU 后端初始化成功: " +
              gpu_backend_type_to_string(compatible_gpu_manager::instance().get_backend_type()));

        return true;
    }

    void shutdown() {
        if (!m_initialized) return;

        m_tensor_cache.clear();
        m_parser = nullptr;
        compatible_gpu_manager::instance().shutdown();

        m_initialized = false;
        m_gpu_available = false;

        print(MES::_inf, "<GGUF_GPU> GPU 后端已关闭");
    }

    // ========== 模型加载 ==========

    // 加载 GGUF 模型
    bool load_model(const std::string& model_path) {
        if (!m_initialized) {
            print(MES::_err, "<GGUF_GPU> GPU 后端未初始化");
            return false;
        }

        // 解析 GGUF 文件
        m_parser = std::make_unique<gguf_parser>();
        if (!m_parser->parse(model_path)) {
            print(MES::_err, "<GGUF_GPU> GGUF 解析失败: " + m_parser->error());
            return false;
        }

        print(MES::_inf, "<GGUF_GPU> GGUF 模型加载成功: " + model_path);
        print(MES::_inf, "  版本: v" + std::to_string(m_parser->version()));
        print(MES::_inf, "  张量数: " + std::to_string(m_parser->tensor_count()));

        // 预加载张量（可选）
        if (m_config.preload_all_tensors && m_gpu_available) {
            preload_all_tensors();
        }

        return true;
    }

    // 卸载模型
    void unload_model() {
        m_tensor_cache.clear();
        m_parser = nullptr;
    }

    // ========== 张量数据访问 ==========

    // 获取张量数据（自动选择 GPU/CPU）
    bool get_tensor_data(const std::string& tensor_name,
                        std::vector<float>& output,
                        bool force_gpu = false) {
        if (!m_parser) {
            print(MES::_err, "<GGUF_GPU> 未加载模型");
            return false;
        }

        const gguf_tensor_info* tensor = m_parser->find_tensor(tensor_name);
        if (!tensor) {
            print(MES::_err, "<GGUF_GPU> 张量不存在: " + tensor_name);
            return false;
        }

        m_stats.total_dequant_ops++;

        // 检查缓存
        auto it = m_tensor_cache.find(tensor_name);
        if (it != m_tensor_cache.end()) {
            output = it->second;
            return true;
        }

        auto start = std::chrono::high_resolution_clock::now();

        bool success = false;
        if (m_gpu_available && force_gpu) {
            // GPU 反量化
            success = dequantize_gpu(*tensor, output);
            if (success) {
                m_stats.gpu_dequant_ops++;
                auto end = std::chrono::high_resolution_clock::now();
                m_stats.total_gpu_time_ms +=
                    std::chrono::duration<float, std::milli>(end - start).count();
            }
        }

        if (!success) {
            // CPU 反量化
            success = dequantize_cpu(*tensor, output);
            if (success) {
                m_stats.cpu_dequant_ops++;
                auto end = std::chrono::high_resolution_clock::now();
                m_stats.total_cpu_time_ms +=
                    std::chrono::duration<float, std::milli>(end - start).count();
            }
        }

        // 缓存结果
        if (success && m_tensor_cache.size() < m_config.max_tensor_cache_size) {
            m_tensor_cache[tensor_name] = output;
        }

        return success;
    }

    // ========== 状态查询 ==========

    bool is_initialized() const { return m_initialized; }
    bool is_gpu_available() const { return m_gpu_available; }
    bool is_model_loaded() const { return m_parser && m_parser->is_loaded(); }

    gpu_backend_type get_backend_type() const {
        return m_gpu_available
            ? compatible_gpu_manager::instance().get_backend_type()
            : gpu_backend_type::none;
    }

    const gguf_gpu_stats& get_stats() const { return m_stats; }
    void reset_stats() { m_stats.reset(); }

    // 获取模型信息
    std::string get_model_info() const {
        if (!m_parser) return "未加载模型";
        return m_parser->summary();
    }

    // 获取解析器（只读访问）
    const gguf_parser* get_parser() const {
        return m_parser.get();
    }

    // 获取状态报告
    std::string get_status() const {
        std::ostringstream oss;
        oss << "=== GGUF GPU 状态 ===\n";
        oss << "初始化: " << (m_initialized ? "是" : "否") << "\n";
        oss << "GPU 可用: " << (m_gpu_available ? "是" : "否") << "\n";
        oss << "模型加载: " << (is_model_loaded() ? "是" : "否") << "\n";

        if (m_gpu_available) {
            oss << "后端类型: " << gpu_backend_type_to_string(get_backend_type()) << "\n";
        }

        if (is_model_loaded()) {
            oss << "张量数: " << m_parser->tensor_count() << "\n";
            oss << "缓存张量数: " << m_tensor_cache.size() << "\n";
        }

        oss << "\n操作统计:\n";
        oss << "  总反量化操作: " << m_stats.total_dequant_ops << "\n";
        oss << "  GPU 反量化: " << m_stats.gpu_dequant_ops << "\n";
        oss << "  CPU 反量化: " << m_stats.cpu_dequant_ops << "\n";
        oss << "  GPU 使用率: " << (m_stats.gpu_ratio() * 100.0f) << "%\n";
        oss << "  GPU 耗时: " << m_stats.total_gpu_time_ms << " ms\n";
        oss << "  CPU 耗时: " << m_stats.total_cpu_time_ms << " ms\n";

        return oss.str();
    }

private:
    gguf_gpu_manager() = default;
    ~gguf_gpu_manager() { shutdown(); }
    gguf_gpu_manager(const gguf_gpu_manager&) = delete;
    gguf_gpu_manager& operator=(const gguf_gpu_manager&) = delete;

    // ========== GPU 反量化实现 ==========

    // GPU 反量化（当前为 CPU 回退，待实现 GPU 着色器）
    bool dequantize_gpu(const gguf_tensor_info& tensor,
                       std::vector<float>& output) {
        // TODO: 实现 GPU 着色器反量化
        // 当前回退到 CPU 实现
        return dequantize_cpu(tensor, output);
    }

    // CPU 反量化（使用 gguf_quant.h 中的实现）
    bool dequantize_cpu(const gguf_tensor_info& tensor,
                       std::vector<float>& output) {
        std::vector<uint8_t> raw_data;
        if (!m_parser->load_tensor_raw(tensor, raw_data)) {
            print(MES::_err, "<GGUF_GPU> 读取张量原始数据失败: " + tensor.name);
            return false;
        }

        // 调用 gguf_quant.h 中的反量化函数
        dequantize(raw_data.data(), tensor.type,
                  static_cast<size_t>(tensor.nelements()), output);

        m_stats.cpu_memory_used += output.size() * sizeof(float);

        return true;
    }

    // 预加载所有张量到缓存
    void preload_all_tensors() {
        if (!m_parser) return;

        print(MES::_inf, "<GGUF_GPU> 预加载所有张量...");

        const auto& tensors = m_parser->tensors();
        for (const auto& tensor : tensors) {
            std::vector<float> data;
            if (get_tensor_data(tensor.name, data)) {
                // 已缓存
            }
        }

        print(MES::_inf, "<GGUF_GPU> 预加载完成，缓存 " +
              std::to_string(m_tensor_cache.size()) + " 个张量");
    }

    bool m_initialized = false;
    bool m_gpu_available = false;
    gguf_gpu_config m_config;
    gguf_gpu_stats m_stats;

    std::unique_ptr<gguf_parser> m_parser;
    std::map<std::string, std::vector<float>> m_tensor_cache;  // 张量缓存
};

// ========== 便捷函数 ==========

inline bool initialize_gguf_gpu(const gguf_gpu_config& config = gguf_gpu_config{}) {
    return gguf_gpu_manager::instance().initialize(config);
}

inline void shutdown_gguf_gpu() {
    gguf_gpu_manager::instance().shutdown();
}

inline bool is_gguf_gpu_available() {
    return gguf_gpu_manager::instance().is_gpu_available();
}

inline bool load_gguf_model(const std::string& model_path) {
    return gguf_gpu_manager::instance().load_model(model_path);
}

inline void unload_gguf_model() {
    gguf_gpu_manager::instance().unload_model();
}

} // namespace gguf
} // namespace compatible
} // namespace network
} // namespace AI
