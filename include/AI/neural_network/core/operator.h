// operator.h - 神经网络算子接口定义
// 提供可插拔的算子基类和配置结构
//
// 功能：
// - OperatorConfig 算子配置（类型、参数、名称）
// - OperatorBase 算子抽象基类（有状态前向/反向、参数统一访问、序列化）
// - OperatorFactory 算子工厂函数类型（用于插件注册）
//
// 设计说明（有状态可训练模型）：
// - 算子内建可训练参数（Parameter），不再由 config 传入权重
// - 提供 parameters()/param_grads() 统一访问，供优化器与检查点使用
// - 全程 mylib::result，不抛异常

#pragma once

#include <string>
#include <memory>
#include <map>
#include <any>
#include <vector>
#include <random>
#include <functional>
#include "mylib/result.hpp"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/compute_io.h"

namespace AI::neural_network {

// 前向声明
class Tensor;

// 算子配置（结构/超参，不含学习权重）
struct OperatorConfig {
    std::string type;                           // 算子类型
    std::map<std::string, std::any> params;     // 结构/超参（如 in/out、kernel_size）
    std::string name;                           // 算子名称（可选）

    // 可选：bias 初始值覆盖（默认 0.0f；YOLOv8 分类头应设为 -log((1-prior)/prior)，约 -4.595）
    float bias_init_value = 0.0f;
    bool has_bias_init = false;                 // 显式标记是否由调用方设置
};

// 算子基类（有状态可训练）
class OperatorBase {
public:
    virtual ~OperatorBase() = default;

    // 前向传播（用内部参数）
    virtual mylib::result<Tensor> forward(const Tensor& input) = 0;

    // 反向传播（回填内部参数梯度，返回输入侧梯度）
    virtual mylib::result<Tensor> backward(const Tensor& grad_output) = 0;

    // ── 多输入契约（配置驱动，消灭训练代码的 dynamic_cast 类型特化）──
    // 多输入前向：默认退化为单输入前向（取第一个输入）。多输入算子 override。
    virtual mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) {
        if (inputs.empty()) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "OperatorBase::forward_multi: 输入为空");
        }
        return forward(inputs[0]);
    }

    // 多输出反向：默认退化为单输入反向，返回单元素梯度序列。多输入算子 override。
    // 返回序列与 forward_multi 的输入顺序一一对应，供上游梯度分发。
    virtual mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) {
        auto g = backward(grad_output);
        if (!g.ok()) {
            return mylib::result<std::vector<Tensor>>::failure(g.error(), g.message());
        }
        std::vector<Tensor> out;
        out.push_back(g.value());
        return mylib::result<std::vector<Tensor>>::success(std::move(out));
    }

    // ── GPU 钩子（默认回退，守住布局抽象纯净，见 GPU spec 1.1）──
    // 是否提供 GPU 快路径。纯 CPU 算子不 override（默认 false）。
    virtual bool supports_gpu() const { return false; }

    // 设备感知入口：在设备一致性 + 最少传输路径（GPU 下）由执行框架调用。
    // 设备/布局由 ComputeInput 携带；CPU 下仍走原 forward(const Tensor&)。
    // 默认实现：仅接受 CPU 输入，回退到 forward 并标记 CPU 结果。
    virtual mylib::result<gpu::ComputeOutput>
    forward_device(const gpu::ComputeInput& in) {
        if (!in.has_cpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "算子不支持 GPU 输入路径（无 forward_device 实现）");
        }
        auto r = forward(in.cpu);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), in.layout));
    }

    // 多输入设备感知入口：供 Concat/DetectHead 等多输入算子在 GPU 路径下执行。
    // 默认实现：逐输入转 CPU Tensor，调用 forward_multi，标记 CPU 结果。
    // GPU 算子 override 后可保持输入在 GPU 上零传输拼接。
    virtual mylib::result<gpu::ComputeOutput>
    forward_multi_device(const std::vector<gpu::ComputeInput>& inputs);

    // 参数统一访问：可训练参数列表（含权重+偏置）
    virtual const std::vector<Parameter*>& parameters() = 0;

    // 获取算子类型
    virtual std::string type() const = 0;

    // 获取算子声明的布局类型（默认 image；LLM 算子 override 为 sequence）
    virtual LayoutKind layout() const { return LayoutKind::image; }

    // 算子接受的输入布局列表（默认仅自身 layout，即只接受同布局）。
    // CNN 算子保持默认（image）；Attention 返回 { sequence } 锚定序列布局。
    virtual std::vector<LayoutKind> accepted_input_layouts() const {
        return { layout() };
    }

    // ── 运行期布局断言 ──
    // 在算子 forward 入口调用，校验输入张量的 layout() 与算子声明的 accepted_input_layouts()
    // 是否兼容。不兼容则返回 failure，避免静默在错误布局上执行计算。
    mylib::result<void> check_layout(const Tensor& input) const {
        LayoutKind input_layout = input.layout();
        auto accepted = accepted_input_layouts();
        for (auto lk : accepted) {
            if (lk == input_layout) {
                return mylib::result<void>::success();
            }
        }
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            std::string(type()) + "::forward: 输入布局为 "
            + layout_name(input_layout) + "，但算子期望 "
            + layout_name(layout()) + "（接受的布局: ["
            + [&accepted]() {
                std::string s;
                for (size_t i = 0; i < accepted.size(); ++i) {
                    if (i > 0) s += ", ";
                    s += layout_name(accepted[i]);
                }
                return s;
            }() + "]）");
    }

    // 设置训练/推理模式（BatchNormOperator override 切换统计模式；默认空实现）
    virtual void set_training(bool /*training*/) {}

    // 获取参数个数（等价于 parameters().size()）
    virtual size_t param_count() const {
        return const_cast<OperatorBase*>(this)->parameters().size();
    }

    // 参数初始化
    virtual mylib::result<void> init_params(std::mt19937& rng) = 0;

    // 序列化/反序列化（保存配置，不含权重——权重走参数接口）
    virtual mylib::result<std::string> serialize() const = 0;
    virtual mylib::result<void> deserialize(const std::string& data) = 0;
};

// 算子工厂函数类型
using OperatorFactory = std::function<std::unique_ptr<OperatorBase>()>;

} // namespace AI::neural_network