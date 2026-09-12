// composite_operator.h - 复合算子基类声明
// 提供 CompositeOperator 类声明，继承 OperatorBase 接口
//
// 设计说明：
// - CompositeOperator 管理子算子链，提供默认的按序 forward 和逆序 backward
// - 子类在 setup() 中通过 add_sub_operator / create_sub 构建子算子链
// - parameters() 递归收集所有子算子的参数（首次调用时缓存）
// - 复合算子不直接序列化（serialize/deserialize 返回 failure）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"

#include <vector>
#include <memory>
#include <string>
#include <random>

namespace AI::neural_network::operators {

// 复合算子基类：管理子算子链，提供默认前向/反向传播
class CompositeOperator : public OperatorBase {
public:
    virtual ~CompositeOperator() = default;

    // 获取子算子链（只读）
    const std::vector<std::shared_ptr<OperatorBase>>& sub_operators() const;

    // 默认 forward：按序执行子算子链
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 默认 backward：逆序执行子算子链
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 递归收集所有子算子参数
    const std::vector<Parameter*>& parameters() override;

    // 获取算子类型
    std::string type() const override;

    // 级联设置训练/推理模式到所有子算子
    void set_training(bool training) override;

    // 参数初始化：递归调用所有子算子的 init_params
    mylib::result<void> init_params(std::mt19937& rng) override;

    // 序列化/反序列化：复合算子不直接序列化，返回 failure
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

protected:
    // 添加子算子（子类在 setup() 中调用）
    void add_sub_operator(std::shared_ptr<OperatorBase> op);

    // 通过注册表创建子算子并调用 setup(config)
    // 支持类型: conv2d, batch_norm, relu, sigmoid, silu,
    //           max_pool2d, avg_pool2d, dense, upsample, concat
    mylib::result<std::shared_ptr<OperatorBase>> create_sub(
        const std::string& type, const OperatorConfig& config);

    // 子算子链；复合子类（如 SPPF 的 GPU 整链遍历）需要直接访问
    std::vector<std::shared_ptr<OperatorBase>> subs_;

private:
    std::vector<Parameter*> all_params_;
    bool params_collected_ = false;
};

} // namespace AI::neural_network::operators
