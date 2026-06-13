// compatible_base.h - 兼容层基类接口
// 定义所有兼容层模块的统一接口规范
//
// 功能：
// - 算子评估与支持检测
// - 普适性组件识别
// - 核心模块整合
// - 整合结果验证

#pragma once

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <functional>
#include <mutex>

namespace AI {
namespace network {
namespace compatible {

// 兼容层状态枚举
enum class compatible_status {
    NOT_EVALUATED,   // 未评估
    EVALUATING,      // 评估中
    EVALUATED,       // 已评估
    INTEGRATING,     // 整合中
    INTEGRATED,      // 已整合
    FAILED           // 失败
};

// 状态转字符串
inline std::string status_to_string(compatible_status status) {
    switch (status) {
        case compatible_status::NOT_EVALUATED: return "未评估";
        case compatible_status::EVALUATING:    return "评估中";
        case compatible_status::EVALUATED:     return "已评估";
        case compatible_status::INTEGRATING:   return "整合中";
        case compatible_status::INTEGRATED:    return "已整合";
        case compatible_status::FAILED:        return "失败";
        default: return "未知";
    }
}

// 算子评估结果
struct operator_eval_result {
    std::string name;                        // 算子名称
    bool is_supported = false;               // 是否支持
    bool is_universally_useful = false;      // 是否具有普适性
    std::string reason;                      // 原因说明
    std::vector<std::string> dependencies;   // 依赖项
    float performance_score = 0.0f;          // 性能评分 (0-1)
    int implementation_priority = 0;        // 实现优先级
    
    // 生成评估摘要
    std::string summary() const {
        return name + ": " + 
               (is_supported ? "支持" : "不支持") + 
               (is_universally_useful ? " [普适]" : "") +
               " - " + reason;
    }
};

// 整合候选组件
struct integration_candidate {
    std::string component_name;    // 组件名称
    std::string source_module;     // 来源模块
    std::string target_location;   // 目标位置
    int priority = 0;              // 优先级
    std::string integration_note;  // 整合说明
    bool requires_adapter = false; // 是否需要适配器
    std::string adapter_code;      // 适配器代码（如需要）
};

// 整合结果
struct integration_result {
    bool success = false;
    std::string component_name;
    std::string target_path;
    std::vector<std::string> affected_files;
    std::string error_message;
    std::vector<std::string> warnings;
};

// 兼容层配置
struct compatible_config {
    bool auto_integrate = false;           // 自动整合普适性组件
    bool strict_validation = true;         // 严格验证模式
    bool enable_performance_test = true;   // 启用性能测试
    float performance_threshold = 0.8f;    // 性能阈值
    std::string log_path;                  // 日志路径
};

// 兼容层基类（抽象接口）
class compatible_base {
public:
    virtual ~compatible_base() = default;
    
    // 获取兼容层名称
    virtual std::string name() const = 0;
    
    // 获取兼容层版本
    virtual std::string version() const { return "1.0.0"; }
    
    // 获取当前状态
    virtual compatible_status status() const = 0;
    
    // 评估算子支持情况
    virtual std::vector<operator_eval_result> evaluate_operators() = 0;
    
    // 识别普适性组件
    virtual std::vector<integration_candidate> identify_universal_components() = 0;
    
    // 执行整合
    virtual integration_result integrate_to_core() = 0;
    
    // 验证整合结果
    virtual bool verify_integration() = 0;
    
    // 生成评估报告
    virtual std::string generate_report() const = 0;
    
    // 设置配置
    virtual void set_config(const compatible_config& config) {
        config_ = config;
    }
    
    // 获取配置
    const compatible_config& get_config() const { return config_; }
    
    // 获取支持的算子列表
    virtual std::vector<std::string> get_supported_operators() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return supported_operators_;
    }
    
    // 获取不支持的算子列表
    virtual std::vector<std::string> get_unsupported_operators() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return unsupported_operators_;
    }
    
protected:
    mutable std::mutex mtx_;
    compatible_config config_;
    std::vector<std::string> supported_operators_;
    std::vector<std::string> unsupported_operators_;
    
    // 添加支持算子
    void add_supported_operator(const std::string& name) {
        std::lock_guard<std::mutex> lock(mtx_);
        supported_operators_.push_back(name);
    }
    
    // 添加不支持算子
    void add_unsupported_operator(const std::string& name) {
        std::lock_guard<std::mutex> lock(mtx_);
        unsupported_operators_.push_back(name);
    }
};

// 兼容层工厂
class compatible_factory {
public:
    using creator_func = std::function<std::unique_ptr<compatible_base>()>;
    
    static compatible_factory& instance() {
        static compatible_factory factory;
        return factory;
    }
    
    // 注册兼容层
    void register_compatible(const std::string& name, creator_func creator) {
        creators_[name] = creator;
    }
    
    // 创建兼容层
    std::unique_ptr<compatible_base> create(const std::string& name) {
        auto it = creators_.find(name);
        if (it != creators_.end()) {
            return it->second();
        }
        return nullptr;
    }
    
    // 获取所有已注册的兼容层名称
    std::vector<std::string> get_registered_names() const {
        std::vector<std::string> names;
        for (const auto& pair : creators_) {
            names.push_back(pair.first);
        }
        return names;
    }
    
private:
    compatible_factory() = default;
    std::map<std::string, creator_func> creators_;
};

// 兼容层注册辅助宏
#define REGISTER_COMPATIBLE_LAYER(name, class_type) \
    namespace { \
        struct name##_registrar { \
            name##_registrar() { \
                AI::network::compatible::compatible_factory::instance() \
                    .register_compatible(#name, []() { \
                        return std::make_unique<class_type>(); \
                    }); \
            } \
        }; \
        static name##_registrar name##_registrar_instance; \
    }

} // namespace compatible
} // namespace network
} // namespace AI
