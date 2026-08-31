// post_processor.h - 推理后处理器抽象接口
//
// 功能：
// - PostProcessor 后处理器抽象基类（decode 方法）
// - PostProcessorRegistry 后处理器注册表（基于 TypeRegistry）
// - 内建解码器：none / classify_softmax_topk / detect_dfl_nms
//
// 设计约束：
// - 基于 runtime::registry::TypeRegistry 实现类型擦除存储
// - 线程安全（由 TypeRegistry 保证）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "mylib/result.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <functional>

namespace AI::neural_network::inference {

// 张量获取器：按名称从运行时路由表获取张量，成功返回 true 并写入 out
using TensorGetter = std::function<bool(const std::string& name, Tensor& out)>;

// 从网络配置 + 运行时状态，填充检测解码器所需的元数据到 PostProcessConfig
// 调用者只需设置 decoder/conf_threshold/iou_threshold/max_detections，此函数填充其余检测专用字段
// 实现位于 post_processor.cpp
void fill_detect_config(
    inference::PostProcessConfig& cfg,
    const NetworkConfig& net_config,
    const std::vector<std::shared_ptr<OperatorBase>>& operators,
    const std::vector<std::string>& operator_names,
    TensorGetter get_tensor,
    const std::vector<Tensor>& inputs);

// 后处理器抽象基类
class PostProcessor {
public:
    virtual ~PostProcessor() = default;

    // 解码原始网络输出 → InferenceResult
    virtual mylib::result<InferenceResult> decode(
        const std::vector<Tensor>& raw,
        const PostProcessConfig& config) const = 0;
};

// 后处理器工厂函数类型
using PostProcessorFactory = std::function<std::unique_ptr<PostProcessor>(const PostProcessConfig&)>;

// 后处理器注册表（单例）
class PostProcessorRegistry {
public:
    // 获取全局后处理器注册表
    static PostProcessorRegistry& instance();

    // 注册解码器工厂
    mylib::result<void> register_decoder(const std::string& type,
                                         PostProcessorFactory factory);

    // 创建解码器（按类型名查找工厂并创建实例）
    mylib::result<std::unique_ptr<PostProcessor>> create(
        const std::string& type,
        const PostProcessConfig& config) const;

    // 获取所有已注册的解码器类型
    std::vector<std::string> registered_types() const;

    // 检查解码器是否已注册
    bool is_registered(const std::string& type) const;

private:
    PostProcessorRegistry() = default;
    // 存储工厂表（TypeRegistry 存 shared_ptr<void>，这里直接用 map 更灵活）
    mutable std::mutex mutex_;
    std::map<std::string, PostProcessorFactory> factories_;
};

} // namespace AI::neural_network::inference
