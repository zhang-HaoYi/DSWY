// inference.h - 推理器与推理配置
// 仿照PyTorch/Keras风格的推理流程管理
//
// 功能：
// - 推理配置管理
// - 单次/批量推理
// - 输入预处理
// - 输出后处理
// - 推理性能统计

#pragma once

#include "network_base.h"
#include "message/print.hpp"
#include <vector>
#include <chrono>
#include <functional>
#include <mutex>
#include <sstream>

namespace AI {
namespace network {
namespace api {

// 推理模式
enum class inference_mode {
    STANDARD,       // 标准推理
    FAST,           // 快速推理（可能牺牲精度）
    ACCURATE,       // 精确推理
    BATCH           // 批量推理优化
};

// 输出格式
enum class output_format {
    RAW,            // 原始输出
    NORMALIZED,     // 归一化输出
    SOFTMAX,        // Softmax处理
    ARGMAX,         // 最大值索引
    TOP_K           // Top-K结果
};

// 预处理配置
struct preprocess_config {
    bool normalize = false;         // 是否归一化
    float mean = 0.0f;              // 均值
    float std = 1.0f;               // 标准差
    bool resize = false;            // 是否调整大小
    int target_height = 0;          // 目标高度
    int target_width = 0;           // 目标宽度
    std::string resize_mode = "bilinear"; // 插值方式
    bool to_channels_first = false; // 转换为通道优先
    bool to_float32 = true;         // 转换为float32
};

// 后处理配置
struct postprocess_config {
    output_format format = output_format::RAW;
    int top_k = 5;                  // Top-K的K值
    float confidence_threshold = 0.0f; // 置信度阈值
    bool apply_nms = false;         // 是否应用NMS
    float nms_threshold = 0.45f;    // NMS阈值
    std::vector<std::string> class_names; // 类别名称
};

// 推理配置
struct inference_config {
    inference_mode mode = inference_mode::STANDARD;
    device_type device = device_type::CPU;
    int batch_size = 1;
    
    // 预处理
    preprocess_config preprocess;
    
    // 后处理
    postprocess_config postprocess;
    
    // 性能选项
    bool warmup = true;             // 是否预热
    int warmup_iterations = 3;      // 预热迭代次数
    bool enable_profiling = false;  // 是否启用性能分析
    
    // 内存选项
    bool reuse_memory = true;       // 复用内存缓冲区
    int max_batch_size = 32;        // 最大批处理大小
    
    // 数值选项
    bool use_fp16 = false;          // 使用半精度
};

// 推理统计
struct inference_stats {
    int total_inferences = 0;
    float total_time_ms = 0.0f;
    float min_time_ms = 1e10f;
    float max_time_ms = 0.0f;
    float avg_time_ms = 0.0f;
    float throughput = 0.0f;        // 推理/秒
    
    // 更新统计
    void update(float time_ms) {
        ++total_inferences;
        total_time_ms += time_ms;
        min_time_ms = std::min(min_time_ms, time_ms);
        max_time_ms = std::max(max_time_ms, time_ms);
        avg_time_ms = total_time_ms / total_inferences;
        if (total_time_ms > 0) {
            throughput = total_inferences / (total_time_ms / 1000.0f);
        }
    }
    
    // 重置
    void reset() {
        total_inferences = 0;
        total_time_ms = 0.0f;
        min_time_ms = 1e10f;
        max_time_ms = 0.0f;
        avg_time_ms = 0.0f;
        throughput = 0.0f;
    }
};

// Top-K结果
struct top_k_result {
    int index;
    float value;
    std::string class_name;
};

// 推理器类
class inference_engine {
public:
    explicit inference_engine(const inference_config& config)
        : config_(config) {}
    
    // 获取配置
    const inference_config& get_config() const { return config_; }
    
    // 获取统计
    const inference_stats& get_stats() const { return stats_; }
    
    // 预处理
    std::vector<float> preprocess(const std::vector<float>& input) {
        if (!config_.preprocess.normalize && 
            !config_.preprocess.resize) {
            return input;
        }
        
        std::vector<float> processed = input;
        
        // 归一化
        if (config_.preprocess.normalize) {
            for (auto& val : processed) {
                val = (val - config_.preprocess.mean) / config_.preprocess.std;
            }
        }
        
        return processed;
    }
    
    // 后处理
    std::vector<float> postprocess(std::vector<float> output) {
        switch (config_.postprocess.format) {
            case output_format::SOFTMAX:
                output = apply_softmax(output);
                break;
                
            case output_format::NORMALIZED:
                output = normalize_output(output);
                break;
                
            default:
                break;
        }
        
        return output;
    }
    
    // 获取Top-K结果
    std::vector<top_k_result> get_top_k(
        const std::vector<float>& output, int k = 0
    ) {
        if (k <= 0) k = config_.postprocess.top_k;
        k = std::min(k, static_cast<int>(output.size()));
        
        std::vector<std::pair<float, int>> indexed;
        for (size_t i = 0; i < output.size(); ++i) {
            indexed.emplace_back(output[i], static_cast<int>(i));
        }
        
        std::partial_sort(indexed.begin(), indexed.begin() + k, indexed.end(),
            std::greater<std::pair<float, int>>());
        
        std::vector<top_k_result> results;
        for (int i = 0; i < k; ++i) {
            top_k_result r;
            r.index = indexed[i].second;
            r.value = indexed[i].first;
            if (indexed[i].second < static_cast<int>(config_.postprocess.class_names.size())) {
                r.class_name = config_.postprocess.class_names[indexed[i].second];
            }
            results.push_back(r);
        }
        
        return results;
    }
    
    // 应用置信度阈值
    std::vector<float> apply_threshold(
        const std::vector<float>& output,
        float threshold = 0.0f
    ) {
        if (threshold <= 0.0f) threshold = config_.postprocess.confidence_threshold;
        
        std::vector<float> filtered = output;
        for (auto& val : filtered) {
            if (val < threshold) val = 0.0f;
        }
        return filtered;
    }
    
    // 记录推理时间
    void record_inference(float time_ms) {
        stats_.update(time_ms);
    }
    
    // 重置统计
    void reset_stats() {
        stats_.reset();
    }
    
    // 预热（用于GPU预热等）
    template<typename Network>
    void warmup(Network& network, const std::vector<float>& sample_input, int iterations = 0) {
        if (!config_.warmup) return;
        if (iterations <= 0) iterations = config_.warmup_iterations;
        
        for (int i = 0; i < iterations; ++i) {
            network.forward(sample_input, 1);
        }
    }
    
    // 打印统计信息
    void print_stats() const {
        std::ostringstream oss;
        oss << "推理统计:\n";
        oss << "  总推理次数: " << stats_.total_inferences << "\n";
        oss << "  平均时间: " << stats_.avg_time_ms << " ms\n";
        oss << "  最小时间: " << stats_.min_time_ms << " ms\n";
        oss << "  最大时间: " << stats_.max_time_ms << " ms\n";
        oss << "  吞吐量: " << stats_.throughput << " 推理/秒\n";
        print(MES::_inf, oss.str());
    }
    
private:
    inference_config config_;
    inference_stats stats_;
    
    // Softmax
    std::vector<float> apply_softmax(const std::vector<float>& input) {
        std::vector<float> output(input.size());
        
        float max_val = *std::max_element(input.begin(), input.end());
        float sum = 0.0f;
        
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::exp(input[i] - max_val);
            sum += output[i];
        }
        
        for (auto& val : output) {
            val /= sum;
        }
        
        return output;
    }
    
    // 归一化
    std::vector<float> normalize_output(const std::vector<float>& input) {
        float sum = 0.0f;
        for (float val : input) {
            sum += val * val;
        }
        float norm = std::sqrt(sum);
        
        std::vector<float> output = input;
        if (norm > 0) {
            for (auto& val : output) {
                val /= norm;
            }
        }
        
        return output;
    }
};

// 批量推理管理器
class batch_inference_manager {
public:
    explicit batch_inference_manager(int max_batch_size = 32)
        : max_batch_size_(max_batch_size) {}
    
    // 添加输入到批次
    int add_input(const std::vector<float>& input) {
        std::lock_guard<std::mutex> lock(mutex_);
        batch_inputs_.push_back(input);
        return static_cast<int>(batch_inputs_.size()) - 1;
    }
    
    // 获取当前批次大小
    int current_batch_size() const {
        return static_cast<int>(batch_inputs_.size());
    }
    
    // 批次是否已满
    bool is_full() const {
        return static_cast<int>(batch_inputs_.size()) >= max_batch_size_;
    }
    
    // 获取批次数据
    std::vector<std::vector<float>> get_batch() {
        std::lock_guard<std::mutex> lock(mutex_);
        return batch_inputs_;
    }
    
    // 清空批次
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        batch_inputs_.clear();
    }
    
    // 设置结果
    void set_result(int index, const std::vector<float>& result) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (index >= static_cast<int>(results_.size())) {
            results_.resize(index + 1);
        }
        results_[index] = result;
    }
    
    // 获取所有结果
    std::vector<std::vector<float>> get_results() const {
        return results_;
    }
    
private:
    int max_batch_size_;
    std::vector<std::vector<float>> batch_inputs_;
    std::vector<std::vector<float>> results_;
    mutable std::mutex mutex_;
};

} // namespace api
} // namespace network
} // namespace AI
