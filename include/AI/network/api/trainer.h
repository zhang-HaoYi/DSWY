// trainer.h - 训练器与训练配置
// 仿照PyTorch/Keras风格的训练流程管理
//
// 功能：
// - 训练参数配置
// - 训练循环管理
// - 学习率调度（复用core::lr_scheduler）
// - 早停机制
// - 训练监控与回调
// - 实时进度条显示（集成message模块）
// - 训练可视化（集成OpenCV）

#pragma once

#include "training_types.h"
#include "network_base.h"
#include "message/print.hpp"
#include "message/progress_bar.hpp"
#include "training_visualizer.h"
#include "../core/optimizer.h"
#include "../core/loss.h"
#include <vector>
#include <functional>
#include <chrono>
#include <cmath>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <memory>

namespace AI {
namespace network {
namespace api {

// 创建core LR调度器的工厂函数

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
        case lr_scheduler_type::WARMUP_CONSTANT:
            return std::make_shared<core::warmup_constant_lr>(config.initial_lr, config.warmup_epochs);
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
          early_stopping_(config.early_stopping),
          visualizer_(std::make_unique<training_visualizer>()),
          progress_bar_(nullptr) {}

    // 获取配置
    const training_config& get_config() const { return config_; }

    // 获取历史记录
    const training_history& get_history() const { return history_; }

    // 获取当前学习率
    float get_current_lr() const { return current_lr_; }

    // 获取core学习率调度器（供外部传递给yolov8_network）
    std::shared_ptr<core::lr_scheduler> get_core_scheduler() const { return core_scheduler_; }

    // 训练前准备
    void on_train_begin() {
        history_ = training_history();
        if (core_scheduler_) {
            current_lr_ = config_.lr_scheduler.initial_lr;
        }
        step_count_ = 0;
        early_stopping_.reset();
        start_time_ = std::chrono::high_resolution_clock::now();

        // 创建进度条
        if (config_.verbose) {
            progress_bar_ = std::make_unique<MES::ProgressBar>(
                "训练进度", config_.epochs, "Epoch");
        }
    }

    // 轮次开始
    void on_epoch_begin(int epoch) {
        epoch_start_time_ = std::chrono::high_resolution_clock::now();
        // 使用core调度器计算当前学习率
        // 传 epoch+1 使 warmup 从 initial_lr/warmup_epochs 开始（而非 0）
        if (core_scheduler_) {
            current_lr_ = core_scheduler_->get_lr(epoch, epoch + 1);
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

        // 更新进度条
        if (progress_bar_) {
            std::ostringstream oss;
            oss << " Loss: " << std::fixed << std::setprecision(4) << train_loss
                << " | Acc: " << std::setprecision(4) << train_acc
                << " | LR: " << std::scientific << std::setprecision(2) << current_lr_;
            progress_bar_->update(epoch + 1, oss.str());
        }
    }

    // 训练结束
    void on_train_end() {
        auto end_time = std::chrono::high_resolution_clock::now();
        total_time_ = std::chrono::duration<float>(end_time - start_time_).count();

        // 完成进度条
        if (progress_bar_) {
            progress_bar_->finish();
            progress_bar_.reset();
        }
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

    // 生成训练可视化图表
    bool generate_visualization(const std::string& model_name = "Model",
                               const std::string& output_path = "") {
        if (visualizer_) {
            return visualizer_->generate_training_summary(
                history_, config_, model_name, output_path);
        }
        return false;
    }

    // 设置可视化器配置
    void set_visualizer_config(const visualizer_config& config) {
        visualizer_ = std::make_unique<training_visualizer>(config);
    }

private:
    training_config config_;
    training_history history_;
    std::shared_ptr<core::lr_scheduler> core_scheduler_; // 复用core的调度器
    early_stopping early_stopping_;
    std::unique_ptr<training_visualizer> visualizer_;    // 训练可视化器
    std::unique_ptr<MES::ProgressBar> progress_bar_;     // 进度条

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
