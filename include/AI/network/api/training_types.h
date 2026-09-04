// training_types.h - 训练共享类型定义
// 包含训练配置、历史记录等公共类型
// 分离为独立头文件以解决循环依赖问题

#pragma once

#include <string>
#include <vector>
#include <sstream>
#include <cstdint>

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
    LINEAR_WARMUP,  // 线性预热 + 余弦退火
    WARMUP_CONSTANT // 线性预热 + 固定学习率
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
    std::vector<float> box_loss;
    std::vector<float> box_x_loss;
    std::vector<float> box_y_loss;
    std::vector<float> cls_loss;
    std::vector<float> dfl_loss;
    std::vector<float> train_accuracy;
    std::vector<float> val_loss;
    std::vector<float> val_accuracy;
    std::vector<float> test_loss;       // 测试集损失（训练完成后一次评估；未执行时为空）
    std::vector<float> learning_rates;
    std::vector<float> epoch_times;
    
    // 添加记录
    void add_epoch(float train_l, float train_acc, 
                   float val_l = -1.0f, float val_acc = -1.0f,
                   float lr = 0.0f, float time = 0.0f,
                   float box_l = 0.0f, float cls_l = 0.0f, float dfl_l = 0.0f,
                   float box_x_l = 0.0f, float box_y_l = 0.0f) {
        train_loss.push_back(train_l);
        box_loss.push_back(box_l);
        box_x_loss.push_back(box_x_l);
        box_y_loss.push_back(box_y_l);
        cls_loss.push_back(cls_l);
        dfl_loss.push_back(dfl_l);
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
        oss << "epoch,box_loss,box_x_loss,box_y_loss,cls_loss,dfl_loss,train_loss,train_accuracy,val_loss,val_accuracy,test_loss,learning_rate,time\n";
        for (size_t i = 0; i < train_loss.size(); ++i) {
            oss << i;
            if (i < box_loss.size()) oss << "," << box_loss[i];
            else oss << ",";
            if (i < box_x_loss.size()) oss << "," << box_x_loss[i];
            else oss << ",";
            if (i < box_y_loss.size()) oss << "," << box_y_loss[i];
            else oss << ",";
            if (i < cls_loss.size()) oss << "," << cls_loss[i];
            else oss << ",";
            if (i < dfl_loss.size()) oss << "," << dfl_loss[i];
            else oss << ",";
            oss << "," << train_loss[i] << "," << train_accuracy[i];
            if (i < val_loss.size()) oss << "," << val_loss[i];
            else oss << ",";
            if (i < val_accuracy.size()) oss << "," << val_accuracy[i];
            else oss << ",";
            if (i < test_loss.size()) oss << "," << test_loss[i];
            else oss << ",";
            if (i < learning_rates.size()) oss << "," << learning_rates[i];
            else oss << ",";
            if (i < epoch_times.size()) oss << "," << epoch_times[i];
            oss << "\n";
        }
        return oss.str();
    }
};

// 模型保存格式
enum class save_format {
    AUTO,       // 自动检测（根据网络类型）
    JSON,       // JSON格式
    BINARY,     // 二进制格式
    ONNX,       // ONNX格式
    PYTORCH,    // PyTorch .pt格式
    ALL         // 所有支持的格式
};

// 获取格式对应的文件扩展名
inline std::string get_save_format_extension(save_format fmt) {
    switch (fmt) {
        case save_format::AUTO:     return "";      // AUTO 需先经 resolve_auto_save_format 解析
        case save_format::JSON:     return ".json";
        case save_format::BINARY:   return ".bin";
        case save_format::ONNX:     return ".onnx";
        case save_format::PYTORCH:  return ".pt";
        default:                    return ".json";
    }
}

// 解析 AUTO 保存格式：根据网络类型自动选择默认格式
// is_yolov8=true  → YOLOv8（ONNX 格式，含结构+权重）
// is_yolov8=false → 其他网络（MLP 等，原生 .json）
inline save_format resolve_auto_save_format(bool is_yolov8) {
    return is_yolov8 ? save_format::ONNX : save_format::JSON;
}

// 完整训练配置（黑盒式 API 的输入参数）
// 调用者只需设置此结构体，网络内部自行完成全部训练流程
struct full_training_config {
    // === 数据集 ===
    std::string dataset_path;               // NDJSON 数据集文件路径
    bool download_images = true;            // 是否下载远程图像

    // === 模型 ===
    std::string yaml_path;                  // YOLOv8 YAML 配置文件路径
    std::string model_name = "yolov8";      // 模型名称（用于输出目录命名）
    std::string model_category = "auto";    // 模型类别："auto" / "yolov8" / "mlp"，用于路由到不同网络类型
    int img_size = 640;                     // 输入图像尺寸（letterbox 目标大小）

    // === 训练 ===
    int epochs = 50;                        // 训练轮数
    int batch_size = 16;                    // 批次大小
    float learning_rate = 0.01f;            // 学习率（官方默认 0.01）
    int max_samples = 0;                    // 最大训练样本数（0=不限制）
    int warmup_epochs = 0;                  // 学习率预热轮数（0=不预热）
    bool cosine_annealing = true;           // 是否启用余弦退火（false=固定学习率）
    float grad_clip_norm = 100.0f;          // 梯度裁剪阈值（0=禁用）

    // === 设备 ===
    std::string device = "cpu";             // 设备："cpu" / "rhi-dx12" / "rhi-gl"

    // === 后处理（推理） ===
    float conf_threshold = 0.25f;           // 置信度阈值
    float iou_threshold = 0.45f;            // NMS IoU 阈值
    int max_detections = 300;               // 最大检测数（Top-K，0=不限制）

    // === 验证 ===
    int validation_freq = 5;                // 验证间隔（每 N 轮验证一次，0=不验证）
    int val_images = 0;                     // 验证图片数量（0=自动随机抽取）

    // === 测试 ===
    bool run_test = true;                   // 训练完成后是否运行测试集评估（无 test split 时自动跳过）

    // === 输出 ===
    int num_classes = 0;                    // 类别数（由 YAML 的 nc 动态设置，0=未设置）
    std::string output_dir;                 // 输出目录（空=自动：exe_dir/res/models/<model_name>/）

    // === 模型保存 ===
    save_format model_format = save_format::AUTO;           // 默认保存格式
    std::vector<save_format> save_formats;                  // 额外保存格式列表
};

} // namespace api
} // namespace network
} // namespace AI