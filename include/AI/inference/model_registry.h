// model_registry.h - 推理框架模型注册表
//
// 功能：
// - 维护"模型文件 → 适配器"的路由
// - 静态初始化期自动注册各适配器（REGISTER_MODEL_ADAPTER 宏）
// - 支持按扩展名手动覆盖路由（高级场景）
//
// 路由逻辑（find）：
//   1. 扩展名命中最优路径（若存在高效探测的适配器）
//   2. 依次调用各注册适配器的 can_load()，首个返回 true 者命中
//   3. 全部失败 → 返回空指针

#pragma once

#include <string>
#include <vector>
#include <map>
#include <functional>
#include <memory>

#include "model_adapter.h"

namespace AI {
namespace inference {

class model_registry {
public:
    using creator_func = std::function<std::unique_ptr<model_adapter_base>()>;

    // 单例
    static model_registry& instance();

    // 注册适配器（静态初始化期调用）
    bool register_adapter(const std::string& name, creator_func creator);

    // 按文件路径查找适配器（黑盒路由：扩展名 → can_load 探测）
    // 返回 nullptr 表示无适配器能识别该文件
    std::unique_ptr<model_adapter_base> find(const std::string& path) const;

    // 手动覆盖：将某扩展名路由到指定适配器（适配器需已注册）
    void override_adapter(const std::string& ext, const std::string& adapter_name)
        { overrides_[ext] = adapter_name; }

    // 已注册的适配器名列表
    std::vector<std::string> registered_names() const;

private:
    model_registry() = default;

    // 按名称创建适配器实例（未注册/未找到返回空）
    std::unique_ptr<model_adapter_base> create_by_name(const std::string& name) const;

    std::map<std::string, creator_func> creators_;
    std::map<std::string, std::string> overrides_;  // 扩展名 → 适配器名
};

// ======================= 注册宏 =======================
// 在适配器对应 .cpp 中使用：
//   REGISTER_MODEL_ADAPTER(yolov8, yolo_adapter);
#define REGISTER_MODEL_ADAPTER(name, class_name)                       \
    namespace {                                                         \
        struct name##_adapter_registrar {                                \
            name##_adapter_registrar() {                                 \
                AI::inference::model_registry::instance()                \
                    .register_adapter(#name, []() {                       \
                        return std::make_unique<class_name>();           \
                    });                                                  \
            }                                                            \
        };                                                               \
        static name##_adapter_registrar name##_adapter_registrar_instance; \
    }

} // namespace inference
} // namespace AI