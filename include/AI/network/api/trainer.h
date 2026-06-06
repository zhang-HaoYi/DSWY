// trainer.h - 训练器与训练配置
// 仿照PyTorch/Keras风格的训练流程管理
//
// 功能：
// - 训练参数配置
// - 训练循环管理
// - 学习率调度（复用core::lr_scheduler）
// - 早停机制
// - 训练监控与回调

#pragma once

#include "network_base.h"
#include "message/print.hpp"
#include "../core/optimizer.h"
#include "../core/loss.h"
#include <vector>
#include <functional>
#include <chrono>
#include <cmath>
#include <fstream>
#include <sstream>
#include <iomanip>

namespace AI {
namespace network {
namespace api {

// 优化器类型
enum class optimizer_type {
    SGD,            // 随机梯度下降
    SGD_MOMENTUM,   // 带动量的SGD
    ADAM,           // Adam优化器
    ADAMW,          // AdamW优化器
    RMSPROP,        // RMSprop优化器
    ADAGRAD         // Adagrad优化器
};

// 学习率调度器类型（复用core中的调度器实现）
enum class lr_scheduler_type {
    CONSTANT,       // 固定学习率
    STEP,           // 阶梯式衰减
    EXPONENTIAL,    // 指数衰减
    COSINE,         // 余弦退火
    COSINE_RESTART, // 余弦退火重启
    LINEAR_WARMUP   // 线性预热
};

// 早停配置
struct early_stopping_config {
    bool enabled = false;
    int patience = 10;              // 等待轮数
    float min_delta = 0.0001f;      // 最小改善阈值
    std::string monitor = "val_loss"; // 监控指标
    bool restore_best_weights = true; // 是否恢复最佳权重
};

// 学习率调度配置
struct lr_scheduler_config {
    lr_scheduler_type type = lr_scheduler_type::CONSTANT;
    float initial_lr = 0.001f;
    float final_lr = 0.00001f;
    int step_size = 10;             // 阶梯衰减步长
    float gamma = 0.1f;             // 衰减因子
    int warmup_epochs = 0;          // 预热轮数
    int total_epochs = 100;         // 总轮数（用于余弦退火）
};

// 训练配置（仿照Keras的fit参数）
struct training_config {
    // 基础参数
    int epochs = 100;
    int batch_size = 32;
    float learning_rate = 0.001f;
    
    // 优化器配置
    optimizer_type optimizer = optimizer_type::ADAM;
    float momentum = 0.9f;          // SGD动量
    float beta1 = 0.9f;             // Adam beta1
    float beta2 = 0.999f;           // Adam beta2
    float epsilon = 1e-8f;          // 数值稳定性
    float weight_decay = 0.0f;      // 权重衰减（L2正则化）
    
    // 学习率调度
    lr_scheduler_config lr_scheduler;
    
    // 早停
    early_stopping_config early_stopping;
    
    // 验证配置
    float validation_split = 0.0f;  // 验证集比例
    int validation_freq = 1;        // 验证频率
    
    // 日志配置
    bool verbose = true;
    int log_freq = 1;               // 日志输出频率
    std::string log_dir;            // 日志目录（用于TensorBoard风格日志）
    
    // 模型保存
    std::string checkpoint_path;
    int save_freq = 0;              // 保存频率（0表示不自动保存）
    bool save_best_only = true;     // 只保存最佳模型
    
    // 梯度裁剪
    float gradient_clip_norm = 0.0f; // 0表示不裁剪
    float gradient_clip_value = 0.0f;
    
    // 混合精度训练
    bool mixed_precision = false;
    
    // 数据并行（多GPU）
    int num_workers = 1;
    
    // 随机种子
    unsigned int random_seed = 42;
};

// 训练历史记录
struct training_history {
    std::vector<float> train_loss;
    std::vector<float> train_accuracy;
    std::vector<float> val_loss;
    std::vector<float> val_accuracy;
    std::vector<float> learning_rates;
    std::vector<float> epoch_times;
    
    // 添加记录
    void add_epoch(float train_l, float train_acc, 
                   float val_l = -1.0f, float val_acc = -1.0f,
                   float lr = 0.0f, float time = 0.0f) {
        train_loss.push_back(train_l);
        train_accuracy.push_back(train_acc);
        if (val_l >= 0.0f) val_loss.push_back(val_l);
        if (val_acc >= 0.0f) val_accuracy.push_back(val_acc);
        learning_rates.push_back(lr);
        epoch_times.push_back(time);
    }
    
    // 获取最佳轮次
    int get_best_epoch(const std::string& metric = "val_loss") const {
        if (metric == "val_loss" && !val_loss.empty()) {
            int best = 0;
            for (size_t i = 1; i < val_loss.size(); ++i) {
                if (val_loss[i] < val_loss[best]) best = static_cast<int>(i);
            }
            return best;
        } else if (metric == "val_accuracy" && !val_accuracy.empty()) {
            int best = 0;
            for (size_t i = 1; i < val_accuracy.size(); ++i) {
                if (val_accuracy[i] > val_accuracy[best]) best = static_cast<int>(i);
            }
            return best;
        }
        return -1;
    }
    
    // 导出为CSV
    std::string to_csv() const {
        std::ostringstream oss;
        oss << "epoch,train_loss,train_accuracy,val_loss,val_accuracy,learning_rate,time\n";
        for (size_t i = 0; i < train_loss.size(); ++i) {
            oss << i << "," << train_loss[i] << "," << train_accuracy[i];
            if (i < val_loss.size()) oss << "," << val_loss[i];
            else oss << ",";
            if (i < val_accuracy.size()) oss << "," << val_accuracy[i];
            else oss << ",";
            if (i < learning_rates.size()) oss << "," << learning_rates[i];
            else oss << ",";
            if (i < epoch_times.size()) oss << "," << epoch_times[i];
            oss << "\n";
        }
        return oss.str();
    }
};

// ========== 创建core LR调度器的工厂函数 ==========

// 从配置创建core学习率调度器
inline std::shared_ptr<core::lr_scheduler> create_core_scheduler(
    const lr_scheduler_config& config) {
    switch (config.type) {
        case lr_scheduler_type::CONSTANT:
            return std::make_shared<core::constant_lr>(config.initial_lr);
        case lr_scheduler_type::STEP:
            return std::make_shared<core::step_lr>(config.initial_lr, config.step_size, config.gamma);
        case lr_scheduler_type::EXPONENTIAL:
            return std::make_shared<core::exponential_lr>(config.initial_lr, config.gamma);
        case lr_scheduler_type::COSINE:
        case lr_scheduler_type::COSINE_RESTART:
            return std::make_shared<core::cosine_annealing_lr>(config.initial_lr, config.total_epochs, config.final_lr);
        case lr_scheduler_type::LINEAR_WARMUP:
            return std::make_shared<core::warmup_cosine_lr>(config.initial_lr, config.warmup_epochs, config.total_epochs, config.final_lr);
        default:
            return std::make_shared<core::constant_lr>(config.initial_lr);
    }
}

// 早停器
class early_stopping {
public:
    explicit early_stopping(const early_stopping_config& config)
        : config_(config), wait_(0), best_metric_(1e10f), best_epoch_(0), stopped_(false) {}
    
    // 检查是否应该停止
    bool check(int epoch, float metric) {
        if (!config_.enabled) return false;
        
        bool is_loss = config_.monitor.find("loss") != std::string::npos;
        bool improved = is_loss ? 
            (metric < best_metric_ - config_.min_delta) :
            (metric > best_metric_ + config_.min_delta);
        
        if (improved) {
            best_metric_ = metric;
            best_epoch_ = epoch;
            wait_ = 0;
        } else {
            ++wait_;
            if (wait_ >= config_.patience) {
                stopped_ = true;
                return true;
            }
        }
        
        return false;
    }
    
    // 是否已停止
    bool is_stopped() const { return stopped_; }
    
    // 获取最佳轮次
    int get_best_epoch() const { return best_epoch_; }
    
    // 获取最佳指标值
    float get_best_metric() const { return best_metric_; }
    
    // 重置
    void reset() {
        wait_ = 0;
        best_metric_ = 1e10f;
        best_epoch_ = 0;
        stopped_ = false;
    }
    
private:
    early_stopping_config config_;
    int wait_;
    float best_metric_;
    int best_epoch_;
    bool stopped_;
};

// 训练器类
class trainer {
public:
    explicit trainer(const training_config& config)
        : config_(config),
          core_scheduler_(create_core_scheduler(config.lr_scheduler)),
          early_stopping_(config.early_stopping) {}
    
    // 获取配置
    const training_config& get_config() const { return config_; }
    
    // 获取历史记录
    const training_history& get_history() const { return history_; }
    
    // 获取当前学习率
    float get_current_lr() const { return current_lr_; }
    
    // 训练前准备
    void on_train_begin() {
        history_ = training_history();
        if (core_scheduler_) {
            current_lr_ = config_.lr_scheduler.initial_lr;
        }
        step_count_ = 0;
        early_stopping_.reset();
        start_time_ = std::chrono::high_resolution_clock::now();
    }
    
    // 轮次开始
    void on_epoch_begin(int epoch) {
        epoch_start_time_ = std::chrono::high_resolution_clock::now();
        // 使用core调度器计算当前学习率
        if (core_scheduler_) {
            current_lr_ = core_scheduler_->get_lr(epoch, step_count_);
        }
        ++step_count_;
    }
    
    // 轮次结束
    void on_epoch_end(int epoch, float train_loss, float train_acc,
                      float val_loss = -1.0f, float val_acc = -1.0f) {
        auto end_time = std::chrono::high_resolution_clock::now();
        float epoch_time = std::chrono::duration<float>(end_time - epoch_start_time_).count();
        
        history_.add_epoch(train_loss, train_acc, val_loss, val_acc, current_lr_, epoch_time);
        
        // 检查早停
        float metric = val_loss >= 0.0f ? val_loss : train_loss;
        should_stop_ = early_stopping_.check(epoch, metric);
    }
    
    // 训练结束
    void on_train_end() {
        auto end_time = std::chrono::high_resolution_clock::now();
        total_time_ = std::chrono::duration<float>(end_time - start_time_).count();
    }
    
    // 是否应该停止
    bool should_stop() const { return should_stop_; }
    
    // 获取总训练时间
    float get_total_time() const { return total_time_; }
    
    // 打印训练进度
    void print_progress(int epoch, int total_epochs, 
                       float train_loss, float train_acc,
                       float val_loss = -1.0f, float val_acc = -1.0f) {
        if (!config_.verbose) return;
        
        std::ostringstream oss;
        oss << "Epoch " << (epoch + 1) << "/" << total_epochs;
        oss << " - loss: " << std::fixed << std::setprecision(4) << train_loss;
        oss << " - accuracy: " << std::setprecision(4) << train_acc;
        
        if (val_loss >= 0.0f) {
            oss << " - val_loss: " << std::setprecision(4) << val_loss;
        }
        if (val_acc >= 0.0f) {
            oss << " - val_accuracy: " << std::setprecision(4) << val_acc;
        }
        
        oss << " - lr: " << std::scientific << std::setprecision(2) << current_lr_;
        
        print(MES::_inf, oss.str());
    }
    
private:
    training_config config_;
    training_history history_;
    std::shared_ptr<core::lr_scheduler> core_scheduler_; // 复用core的调度器
    early_stopping early_stopping_;
    
    float current_lr_ = 0.001f;
    int step_count_ = 0;
    bool should_stop_ = false;
    
    std::chrono::high_resolution_clock::time_point start_time_;
    std::chrono::high_resolution_clock::time_point epoch_start_time_;
    float total_time_ = 0.0f;
};

} // namespace api
} // namespace network
} // namespace AI
