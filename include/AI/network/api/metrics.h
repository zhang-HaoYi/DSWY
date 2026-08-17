// metrics.h - 性能评估指标
// 仿照sklearn/PyTorch风格的评估指标
//
// 功能：
// - 分类指标（准确率、精确率、召回率、F1）
// - 回归指标（MSE、MAE、R2）
// - 损失函数值计算（委托给core::loss）
// - 指标聚合与报告

#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <map>
#include <sstream>
#include <iomanip>

#include "../core/loss.h"  // 委托给core::loss实现
#include "../core/aligned_allocator.h"

namespace AI {
namespace network {
namespace api {

template<typename T>
using aligned_vector = AI::network::core::aligned_vector<T>;

// 指标计算结果
struct metrics_result {
    float value = 0.0f;
    std::string name;
    std::string unit;
    bool higher_is_better = true;
    
    std::string to_string() const {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(4) << value;
        if (!unit.empty()) oss << " " << unit;
        return oss.str();
    }
};

// 分类指标计算器
class classification_metrics {
public:
    // 准确率
    static float accuracy(
        const std::vector<int>& predictions,
        const std::vector<int>& targets
    ) {
        if (predictions.size() != targets.size() || predictions.empty()) {
            return 0.0f;
        }
        
        int correct = 0;
        for (size_t i = 0; i < predictions.size(); ++i) {
            if (predictions[i] == targets[i]) {
                ++correct;
            }
        }
        
        return static_cast<float>(correct) / predictions.size();
    }
    
    // 准确率（概率输出）
    static float accuracy(
        const std::vector<std::vector<float>>& predictions,
        const std::vector<std::vector<float>>& targets
    ) {
        if (predictions.size() != targets.size() || predictions.empty()) {
            return 0.0f;
        }
        
        int correct = 0;
        for (size_t i = 0; i < predictions.size(); ++i) {
            int pred_class = argmax(predictions[i]);
            int target_class = argmax(targets[i]);
            if (pred_class == target_class) {
                ++correct;
            }
        }
        
        return static_cast<float>(correct) / predictions.size();
    }
    
    // 精确率（Precision）
    static float precision(
        const std::vector<int>& predictions,
        const std::vector<int>& targets,
        int positive_class = 1
    ) {
        int tp = 0, fp = 0;
        
        for (size_t i = 0; i < predictions.size(); ++i) {
            if (predictions[i] == positive_class) {
                if (targets[i] == positive_class) {
                    ++tp;
                } else {
                    ++fp;
                }
            }
        }
        
        if (tp + fp == 0) return 0.0f;
        return static_cast<float>(tp) / (tp + fp);
    }
    
    // 召回率（Recall）
    static float recall(
        const std::vector<int>& predictions,
        const std::vector<int>& targets,
        int positive_class = 1
    ) {
        int tp = 0, fn = 0;
        
        for (size_t i = 0; i < predictions.size(); ++i) {
            if (targets[i] == positive_class) {
                if (predictions[i] == positive_class) {
                    ++tp;
                } else {
                    ++fn;
                }
            }
        }
        
        if (tp + fn == 0) return 0.0f;
        return static_cast<float>(tp) / (tp + fn);
    }
    
    // F1分数
    static float f1_score(
        const std::vector<int>& predictions,
        const std::vector<int>& targets,
        int positive_class = 1
    ) {
        float p = precision(predictions, targets, positive_class);
        float r = recall(predictions, targets, positive_class);
        
        if (p + r == 0.0f) return 0.0f;
        return 2.0f * p * r / (p + r);
    }
    
    // 混淆矩阵
    static std::vector<std::vector<int>> confusion_matrix(
        const std::vector<int>& predictions,
        const std::vector<int>& targets,
        int num_classes
    ) {
        std::vector<std::vector<int>> cm(
            num_classes, std::vector<int>(num_classes, 0)
        );
        
        for (size_t i = 0; i < predictions.size(); ++i) {
            cm[targets[i]][predictions[i]]++;
        }
        
        return cm;
    }
    
    // Top-K准确率
    static float top_k_accuracy(
        const std::vector<std::vector<float>>& predictions,
        const std::vector<int>& targets,
        int k
    ) {
        if (predictions.size() != targets.size() || predictions.empty()) {
            return 0.0f;
        }
        
        int correct = 0;
        for (size_t i = 0; i < predictions.size(); ++i) {
            auto top_k = get_top_k_indices(predictions[i], k);
            if (std::find(top_k.begin(), top_k.end(), targets[i]) != top_k.end()) {
                ++correct;
            }
        }
        
        return static_cast<float>(correct) / predictions.size();
    }
    
private:
    static int argmax(const std::vector<float>& v) {
        return static_cast<int>(std::distance(v.begin(), 
            std::max_element(v.begin(), v.end())));
    }
    
    static std::vector<int> get_top_k_indices(const std::vector<float>& v, int k) {
        std::vector<std::pair<float, int>> indexed;
        for (size_t i = 0; i < v.size(); ++i) {
            indexed.emplace_back(v[i], static_cast<int>(i));
        }
        
        std::partial_sort(indexed.begin(), indexed.begin() + k, indexed.end(),
            std::greater<std::pair<float, int>>());
        
        std::vector<int> result;
        for (int i = 0; i < k && i < static_cast<int>(indexed.size()); ++i) {
            result.push_back(indexed[i].second);
        }
        return result;
    }
};

// 回归指标计算器
class regression_metrics {
public:
    // 均方误差（MSE）
    static float mse(
        const std::vector<std::vector<float>>& predictions,
        const std::vector<std::vector<float>>& targets
    ) {
        if (predictions.size() != targets.size() || predictions.empty()) {
            return 0.0f;
        }
        
        float sum = 0.0f;
        size_t count = 0;
        
        for (size_t i = 0; i < predictions.size(); ++i) {
            for (size_t j = 0; j < predictions[i].size(); ++j) {
                float diff = predictions[i][j] - targets[i][j];
                sum += diff * diff;
                ++count;
            }
        }
        
        return sum / count;
    }
    
    // 均方根误差（RMSE）
    static float rmse(
        const std::vector<std::vector<float>>& predictions,
        const std::vector<std::vector<float>>& targets
    ) {
        return std::sqrt(mse(predictions, targets));
    }
    
    // 平均绝对误差（MAE）
    static float mae(
        const std::vector<std::vector<float>>& predictions,
        const std::vector<std::vector<float>>& targets
    ) {
        if (predictions.size() != targets.size() || predictions.empty()) {
            return 0.0f;
        }
        
        float sum = 0.0f;
        size_t count = 0;
        
        for (size_t i = 0; i < predictions.size(); ++i) {
            for (size_t j = 0; j < predictions[i].size(); ++j) {
                sum += std::abs(predictions[i][j] - targets[i][j]);
                ++count;
            }
        }
        
        return sum / count;
    }
    
    // R²分数（决定系数）
    static float r2_score(
        const std::vector<std::vector<float>>& predictions,
        const std::vector<std::vector<float>>& targets
    ) {
        if (predictions.size() != targets.size() || predictions.empty()) {
            return 0.0f;
        }
        
        // 计算目标均值
        float mean = 0.0f;
        size_t count = 0;
        for (const auto& t : targets) {
            for (float v : t) {
                mean += v;
                ++count;
            }
        }
        mean /= count;
        
        // 计算SS_res和SS_tot
        float ss_res = 0.0f;
        float ss_tot = 0.0f;
        
        for (size_t i = 0; i < predictions.size(); ++i) {
            for (size_t j = 0; j < predictions[i].size(); ++j) {
                float res = targets[i][j] - predictions[i][j];
                ss_res += res * res;
                
                float tot = targets[i][j] - mean;
                ss_tot += tot * tot;
            }
        }
        
        if (ss_tot == 0.0f) return 0.0f;
        return 1.0f - ss_res / ss_tot;
    }
};

// 损失函数计算器（委托给core::loss实现）
class loss_metrics {
public:
    // 均方误差损失（委托给core::loss::mse）
    static float mse_loss(
        const std::vector<float>& predictions,
        const std::vector<float>& targets
    ) {
        core::aligned_vector<float> pred(predictions.begin(), predictions.end());
        core::aligned_vector<float> tgt(targets.begin(), targets.end());
        return core::loss::mse(pred, tgt);
    }
    
    // 交叉熵损失（委托给core::loss::cross_entropy）
    static float cross_entropy_loss(
        const std::vector<float>& predictions,
        const std::vector<float>& targets
    ) {
        core::aligned_vector<float> pred(predictions.begin(), predictions.end());
        core::aligned_vector<float> tgt(targets.begin(), targets.end());
        return core::loss::cross_entropy(pred, tgt);
    }
    
    // 二元交叉熵损失（委托给core::loss::binary_cross_entropy）
    static float binary_cross_entropy_loss(
        const std::vector<float>& predictions,
        const std::vector<float>& targets
    ) {
        core::aligned_vector<float> pred(predictions.begin(), predictions.end());
        core::aligned_vector<float> tgt(targets.begin(), targets.end());
        return core::loss::binary_cross_entropy(pred, tgt);
    }
    
    // MAE损失（委托给core::loss::mae）
    static float mae_loss(
        const std::vector<float>& predictions,
        const std::vector<float>& targets
    ) {
        core::aligned_vector<float> pred(predictions.begin(), predictions.end());
        core::aligned_vector<float> tgt(targets.begin(), targets.end());
        return core::loss::mae(pred, tgt);
    }
    
    // Huber损失（委托给core::loss::huber_loss）
    static float huber_loss(
        const std::vector<float>& predictions,
        const std::vector<float>& targets,
        float delta = 1.0f
    ) {
        core::aligned_vector<float> pred(predictions.begin(), predictions.end());
        core::aligned_vector<float> tgt(targets.begin(), targets.end());
        return core::loss::huber_loss(pred, tgt, delta);
    }
};

// 指标聚合器
class metrics_aggregator {
public:
    // 添加指标
    void add(const std::string& name, float value, 
             bool higher_is_better = true) {
        metrics_[name] = {value, name, "", higher_is_better};
    }
    
    // 获取指标
    float get(const std::string& name) const {
        auto it = metrics_.find(name);
        if (it != metrics_.end()) {
            return it->second.value;
        }
        return 0.0f;
    }
    
    // 获取所有指标
    std::map<std::string, metrics_result> get_all() const {
        return metrics_;
    }
    
    // 生成报告
    std::string report() const {
        std::ostringstream oss;
        oss << "=== 评估指标报告 ===\n";
        
        for (const auto& [name, result] : metrics_) {
            oss << std::setw(20) << std::left << name << ": "
                << std::fixed << std::setprecision(4) << result.value;
            if (result.higher_is_better) {
                oss << " (越高越好)";
            } else {
                oss << " (越低越好)";
            }
            oss << "\n";
        }
        
        return oss.str();
    }
    
    // 清空
    void clear() {
        metrics_.clear();
    }
    
private:
    std::map<std::string, metrics_result> metrics_;
};

} // namespace api
} // namespace network
} // namespace AI
