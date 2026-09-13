// channel_slice_operator.h - 通道区间拷贝算子（内部算子，供复合算子编排使用）
//
// 语义：输出 dst[b, dst_off + c, h, w] = 输入 src[b, src_off + c, h, w]，c ∈ [0, count)
// 用途：C2f 的 chunk 拆分 / cat 写入 / 梯度拆分 / 梯度回填，四者共用同一原语（只换偏移）
//
// 设计说明：
// - 内部算子，经 registry 注册为 "_channel_slice"，由 CompositeOperator::create_sub 构造
// - 偏移由 set_slice 在每次调用前设定（复合算子顺序执行，可安全复用同一实例）
// - CPU 路径 forward 仅用于数值对拍与 GPU 不可用时回退
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

class ChannelSliceOperator : public OperatorBase, public gpu::GpuOperator {
public:
    ChannelSliceOperator() = default;
    ~ChannelSliceOperator() override = default;

    // 设定本次切片参数（src 通道偏移 / dst 通道偏移 / 通道数）
    void set_slice(size_t src_channel_offset, size_t dst_channel_offset, size_t channel_count);

    mylib::result<void> setup(const OperatorConfig& config);

    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    const std::vector<Parameter*>& parameters() override { return parameters_; }
    std::string type() const override { return "_channel_slice"; }
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }

    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

private:
    size_t src_off_ = 0;
    size_t dst_off_ = 0;
    size_t count_ = 0;
    std::vector<Parameter*> parameters_;
};

} // namespace AI::neural_network::operators
