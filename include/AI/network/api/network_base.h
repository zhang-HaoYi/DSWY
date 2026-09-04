// network_base.h - 统一网络基类接口
// 仿照PyTorch/Keras风格设计的统一网络抽象层
//
// 功能：
// - 定义统一的训练/推理接口
// - 支持原生网络和黑盒兼容网络
// - 提供模型生命周期管理

#pragma once

#include "../core/error.h"
#include <vector>
#include <string>
#include <memory>
#include <functional>
#include <map>
#include <any>
#include <chrono>

// Windows.h中定义了ERROR宏，需要取消
#ifdef ERROR
#undef ERROR
#endif

namespace AI {
namespace network {

// 网络类型枚举
enum class network_type {
    NATIVE,         // 原生网络（直接使用my-lib层构建）
    BLACKBOX,       // 黑盒兼容网络（第三方/预训练模型适配）
    HYBRID          // 混合网络（原生+黑盒组合）
};

// 网络状态枚举
enum class network_state {
    CREATED,        // 已创建
    INITIALIZED,    // 已初始化
    TRAINING,       // 训练中
    TRAINED,        // 已训练
    INFERRING,      // 推理中
    ERROR           // 错误状态
};

// 设备类型枚举
enum class device_type {
    CPU,
    GPU,
    AUTO            // 自动选择
};

// 网络信息结构
struct network_info {
    std::string name;
    std::string version;
    network_type type;
    network_state state;
    device_type device;
    size_t total_params;
    size_t trainable_params;
    std::vector<std::string> layer_names;
    std::map<std::string, std::any> metadata;
};

// 输入输出规格
struct tensor_spec {
    std::vector<int> shape;      // 形状
    std::string dtype;           // 数据类型 ("float32", "int32", etc.)
    std::string name;            // 名称
    
    size_t size() const {
        if (shape.empty()) return 0;
        size_t s = 1;
        for (int dim : shape) s *= dim;
        return s;
    }
};

// 训练结果结构
struct train_result {
    bool success = false;
    float final_loss = 0.0f;
    float box_loss = 0.0f;         // CIoU 边界框损失
    float box_x_loss = 0.0f;       // CIoU x方向贡献
    float box_y_loss = 0.0f;       // CIoU y方向贡献
    float cls_loss = 0.0f;         // 分类损失（Focal/BCE）
    float dfl_loss = 0.0f;         // DFL 分布损失
    float final_accuracy = 0.0f;
    int epochs_completed = 0;
    int batches_completed = 0;
    float total_time_seconds = 0.0f;
    float actual_lr = 0.0f;         // 实际使用的 LR（由内部调度器计算）
    std::vector<float> loss_history;
    std::vector<float> accuracy_history;
    std::string model_path;
    std::string error_message;
};

// 推理结果结构
struct inference_result {
    std::vector<float> output;
    float inference_time_ms = 0.0f;
    bool success = false;
    std::string error_message;
};

// 批量推理结果
struct batch_inference_result {
    std::vector<std::vector<float>> outputs;
    float total_time_ms = 0.0f;
    float avg_time_ms = 0.0f;
    int batch_size = 0;
    bool success = false;
    std::string error_message;
};

// 回调函数类型
using epoch_callback = std::function<void(int epoch, float loss, float accuracy)>;
using batch_callback = std::function<void(int batch, int total_batches, float loss)>;
using progress_callback = std::function<void(float progress, const std::string& status)>;

// 网络基类（抽象接口）
class network_base {
public:
    virtual ~network_base() = default;
    
    // ========== 生命周期管理 ==========
    
    // 初始化网络
    virtual result<void> initialize() = 0;
    
    // 重置网络状态
    virtual void reset() = 0;
    
    // 获取网络信息
    virtual network_info get_info() const = 0;
    
    // 获取网络类型
    virtual network_type get_type() const = 0;
    
    // 获取当前状态
    virtual network_state get_state() const = 0;
    
    // 设置设备
    virtual void set_device(device_type device) = 0;
    
    // ========== 输入输出规格 ==========
    
    // 获取输入规格
    virtual tensor_spec get_input_spec() const = 0;
    
    // 获取输出规格
    virtual tensor_spec get_output_spec() const = 0;
    
    // ========== 训练接口 ==========
    
    // 训练（简化版）
    virtual train_result train(
        const std::vector<std::vector<float>>& inputs,
        const std::vector<std::vector<float>>& targets,
        int epochs,
        float learning_rate
    ) = 0;
    
    // 训练（完整版，带验证集和回调）
    virtual train_result train(
        const std::vector<std::vector<float>>& train_inputs,
        const std::vector<std::vector<float>>& train_targets,
        const std::vector<std::vector<float>>& val_inputs,
        const std::vector<std::vector<float>>& val_targets,
        int epochs,
        float learning_rate,
        int batch_size,
        epoch_callback on_epoch_end = nullptr,
        batch_callback on_batch_end = nullptr
    ) = 0;
    
    // ========== 推理接口 ==========
    
    // 单次推理
    virtual inference_result predict(const std::vector<float>& input) = 0;
    
    // 批量推理
    virtual batch_inference_result predict_batch(
        const std::vector<std::vector<float>>& inputs
    ) = 0;
    
    // ========== 模型持久化 ==========
    
    // 保存模型
    virtual result<void> save(const std::string& path) = 0;
    
    // 加载模型
    virtual result<void> load(const std::string& path) = 0;
    
    // ========== 参数访问 ==========
    
    // 获取所有参数
    virtual std::vector<float> get_parameters() const = 0;
    
    // 设置所有参数
    virtual void set_parameters(const std::vector<float>& params) = 0;
    
    // 获取参数数量
    virtual size_t get_parameter_count() const = 0;
    
    // ========== 辅助功能 ==========
    
    // 打印网络结构
    virtual void summary() const = 0;
    
    // 验证输入数据
    virtual result<void> validate_input(const std::vector<float>& input) const = 0;
    
    // 获取层名称列表
    virtual std::vector<std::string> get_layer_names() const = 0;
};

// 网络工厂
class network_factory {
public:
    using creator_func = std::function<std::unique_ptr<network_base>()>;
    
    static network_factory& instance() {
        static network_factory factory;
        return factory;
    }
    
    // 注册网络类型
    void register_network(const std::string& name, creator_func creator) {
        creators_[name] = creator;
    }
    
    // 创建网络
    std::unique_ptr<network_base> create(const std::string& name) {
        auto it = creators_.find(name);
        if (it != creators_.end()) {
            return it->second();
        }
        return nullptr;
    }
    
    // 获取所有已注册的网络类型
    std::vector<std::string> get_registered_types() const {
        std::vector<std::string> names;
        for (const auto& pair : creators_) {
            names.push_back(pair.first);
        }
        return names;
    }
    
private:
    network_factory() = default;
    std::map<std::string, creator_func> creators_;
};

// 网络注册宏
#define REGISTER_NETWORK(name, class_type) \
    namespace { \
        struct name##_network_registrar { \
            name##_network_registrar() { \
                AI::network::network_factory::instance() \
                    .register_network(#name, []() { \
                        return std::make_unique<class_type>(); \
                    }); \
            } \
        }; \
        static name##_network_registrar name##_network_registrar_instance; \
    }

} // namespace network
} // namespace AI
