// operator_evaluator.h - 算子评估器
// 对兼容模型的算子进行系统性评估
//
// 功能：
// - 算子支持性检测
// - 普适性判断
// - 性能评估
// - 依赖分析

#pragma once

#include "compatible_base.h"
#include <functional>
#include <chrono>
#include <cmath>
#include <mutex>

namespace AI {
namespace network {
namespace compatible {

// 评估级别枚举
enum class eval_level {
    BASIC,          // 基础评估：检查是否可映射
    FUNCTIONAL,     // 功能评估：验证计算正确性
    PERFORMANCE,    // 性能评估：对比性能指标
    COMPREHENSIVE   // 综合评估：完整评估
};

// 评估级别转字符串
inline std::string eval_level_to_string(eval_level level) {
    switch (level) {
        case eval_level::BASIC:        return "基础";
        case eval_level::FUNCTIONAL:   return "功能";
        case eval_level::PERFORMANCE:  return "性能";
        case eval_level::COMPREHENSIVE: return "综合";
        default: return "未知";
    }
}

// 性能基准数据
struct performance_baseline {
    std::string operation_name;
    float cpu_time_ms = 0.0f;
    float gpu_time_ms = 0.0f;
    float memory_usage_mb = 0.0f;
    int test_iterations = 100;
};

// 算子评估器类
class operator_evaluator {
public:
    explicit operator_evaluator(eval_level level = eval_level::FUNCTIONAL)
        : level_(level) {}
    
    // 评估单个算子
    operator_eval_result evaluate(const std::string& op_name) {
        std::lock_guard<std::mutex> lock(mtx_);
        // 检查缓存
        auto it = cache_.find(op_name);
        if (it != cache_.end()) {
            return it->second;
        }
        
        operator_eval_result result;
        result.name = op_name;
        
        // 根据评估级别执行评估
        switch (level_) {
            case eval_level::BASIC:
                eval_basic(result);
                break;
            case eval_level::FUNCTIONAL:
                eval_functional(result);
                break;
            case eval_level::PERFORMANCE:
                eval_performance(result);
                break;
            case eval_level::COMPREHENSIVE:
                eval_comprehensive(result);
                break;
        }
        
        // 缓存结果
        cache_[op_name] = result;
        
        // 调用回调
        if (callback_) {
            callback_(op_name, result);
        }
        
        return result;
    }
    
    // 批量评估
    std::vector<operator_eval_result> evaluate_batch(
        const std::vector<std::string>& op_names
    ) {
        std::vector<operator_eval_result> results;
        results.reserve(op_names.size());
        
        for (const auto& name : op_names) {
            results.push_back(evaluate(name));
        }
        
        return results;
    }
    
    // 判断是否为普适性算子
    bool is_universal(const operator_eval_result& result) const {
        // 普适性判断标准：
        // 1. 被支持
        // 2. 性能评分高于阈值
        // 3. 依赖项少（<=3）
        // 4. 不特定于某个模型
        
        if (!result.is_supported) {
            return false;
        }
        
        // 检查是否为模型特定算子
        static const std::vector<std::string> model_specific = {
            "C2f", "SPPF", "Detect", "Focus", "DFL"
        };
        
        for (const auto& specific : model_specific) {
            if (result.name == specific) {
                return false;  // 模型特定算子不具有普适性
            }
        }
        
        // 检查依赖数量
        if (result.dependencies.size() > 3) {
            return false;
        }
        
        return true;
    }
    
    // 设置评估回调
    void set_eval_callback(
        std::function<void(const std::string&, const operator_eval_result&)> callback
    ) {
        callback_ = callback;
    }
    
    // 设置性能基准
    void set_performance_baseline(const std::string& op_name, 
                                  const performance_baseline& baseline) {
        baselines_[op_name] = baseline;
    }
    
    // 清除缓存
    void clear_cache() {
        cache_.clear();
    }
    
    // 获取评估级别
    eval_level get_level() const { return level_; }
    
    // 设置评估级别
    void set_level(eval_level level) { level_ = level; }
    
    // 生成评估报告
    std::string generate_report() const {
        std::string report = "算子评估报告\n";
        report += "================\n";
        report += "评估级别: " + eval_level_to_string(level_) + "\n\n";
        
        report += "已评估算子:\n";
        for (const auto& pair : cache_) {
            report += "  " + pair.second.summary() + "\n";
        }
        
        // 统计
        int supported = 0;
        int universal = 0;
        for (const auto& pair : cache_) {
            if (pair.second.is_supported) supported++;
            if (is_universal(pair.second)) universal++;
        }
        
        report += "\n统计:\n";
        report += "  总计: " + std::to_string(cache_.size()) + "\n";
        report += "  支持: " + std::to_string(supported) + "\n";
        report += "  普适: " + std::to_string(universal) + "\n";
        
        return report;
    }
    
private:
    eval_level level_;
    std::mutex mtx_;
    std::map<std::string, operator_eval_result> cache_;
    std::map<std::string, performance_baseline> baselines_;
    std::function<void(const std::string&, const operator_eval_result&)> callback_;
    
    // 基础评估
    void eval_basic(operator_eval_result& result) {
        // 检查是否为已知算子类型
        result.is_supported = is_known_operator(result.name);
        result.reason = result.is_supported ? 
            "算子类型已知，可映射" : "算子类型未知，需实现";
        
        // 设置依赖
        result.dependencies = get_operator_dependencies(result.name);
    }
    
    // 功能评估
    void eval_functional(operator_eval_result& result) {
        eval_basic(result);
        
        if (result.is_supported) {
            // 验证功能正确性
            bool functional_ok = verify_functionality(result.name);
            if (!functional_ok) {
                result.is_supported = false;
                result.reason = "功能验证失败";
            }
        }
    }
    
    // 性能评估
    void eval_performance(operator_eval_result& result) {
        eval_functional(result);
        
        if (result.is_supported) {
            // 测量性能
            result.performance_score = measure_performance(result.name);
            result.implementation_priority = 
                static_cast<int>(result.performance_score * 10);
        }
    }
    
    // 综合评估
    void eval_comprehensive(operator_eval_result& result) {
        eval_performance(result);
        
        // 判断普适性
        result.is_universally_useful = is_universal(result);
        
        // 生成详细说明
        if (result.is_universally_useful) {
            result.reason += " [建议整合到核心模块]";
        }
    }
    
    // 检查是否为已知算子
    bool is_known_operator(const std::string& name) {
        static const std::vector<std::string> known_ops = {
            // 卷积家族
            "Conv", "Conv2d", "DepthwiseConv2d", "ConvTranspose2d",
            // 池化家族
            "MaxPool", "MaxPool2d", "AvgPool", "AvgPool2d", "GlobalAvgPool",
            // 归一化家族
            "BatchNorm", "BatchNorm2d", "LayerNorm", "GroupNorm", "InstanceNorm",
            // 激活函数家族
            "ReLU", "LeakyReLU", "PReLU", "Sigmoid", "Tanh", "SiLU", "GELU",
            "HardSwish", "Mish",
            // 线性层
            "Linear", "Dense", "FullyConnected",
            // 其他常用层
            "Dropout", "Flatten", "Reshape", "Concat", "Add", "Multiply",
            "Upsample", "Interpolate", "Pad", "Crop",
            // YOLOv8特有
            "C2f", "SPPF", "Detect", "Focus", "DFL", "NMS"
        };
        
        for (const auto& op : known_ops) {
            if (name == op) return true;
        }
        return false;
    }
    
    // 获取算子依赖
    std::vector<std::string> get_operator_dependencies(const std::string& name) {
        static const std::map<std::string, std::vector<std::string>> deps = {
            {"Conv", {"matmul", "im2col"}},
            {"BatchNorm", {"mean", "var", "sqrt"}},
            {"SiLU", {"sigmoid", "multiply"}},
            {"C2f", {"Conv", "BatchNorm", "SiLU", "Concat"}},
            {"SPPF", {"Conv", "MaxPool", "Concat"}},
            {"Detect", {"Conv", "NMS", "DFL"}},
            {"Upsample", {"interpolate"}},
            {"Concat", {}},
            {"NMS", {"iou", "sort"}}
        };
        
        auto it = deps.find(name);
        if (it != deps.end()) {
            return it->second;
        }
        return {};
    }
    
    // 验证功能正确性
    bool verify_functionality(const std::string& name) {
        // 简化实现：已知算子都认为功能正确
        // 实际实现应进行数值验证
        return is_known_operator(name);
    }
    
    // 测量性能
    float measure_performance(const std::string& name) {
        // 检查是否有基准数据
        auto it = baselines_.find(name);
        if (it != baselines_.end()) {
            // 基于基准数据计算评分
            float score = 1.0f;
            if (it->second.cpu_time_ms > 0) {
                score *= std::exp(-it->second.cpu_time_ms / 100.0f);
            }
            return std::max(0.0f, std::min(1.0f, score));
        }
        
        // 默认评分
        static const std::map<std::string, float> default_scores = {
            {"Conv", 0.9f}, {"BatchNorm", 0.95f}, {"SiLU", 0.95f},
            {"MaxPool", 0.9f}, {"Concat", 0.98f}, {"Upsample", 0.9f},
            {"C2f", 0.7f}, {"SPPF", 0.75f}, {"Detect", 0.7f}, {"NMS", 0.85f}
        };
        
        auto score_it = default_scores.find(name);
        if (score_it != default_scores.end()) {
            return score_it->second;
        }
        
        return 0.5f;  // 默认中等评分
    }
};

} // namespace compatible
} // namespace network
} // namespace AI
