// channel_slice_operator.h - 通道区间拷贝算子（内部算子，供复合算子编排使用）
//
// 语义：输出 dst[b, dst_off + c, h, w] = 输入 src[b, src_off + c, h, w]，c ∈ [0, count)
//       输出通道数 = dst_off + count，其中 [0, dst_off) 的通道显式写 0（与 GPU 路径一致）
// 用途：C2f 的 chunk 拆分 / 梯度拆分 / 梯度回填，三者共用同一原语（只换偏移）
//
// 设计说明：
// - 内部算子，经 registry 注册为 "_channel_slice"，由 CompositeOperator::create_sub 构造
// - **set_slice() 是唯一配置入口**：框架的 create_sub / DAGBuilder 只对硬编码类型列表
//   （conv2d / batch_norm / dense）做 dynamic_cast 转发 config，本类型不在其中，因此
//   setup(config) 不可达、会被静默丢弃（与 silu / concat 等同样无 setup 的内置算子一致）。
//   调用方（C2f 编排）必须显式调 set_slice(so, do, count) 后再 forward/backward。
// - 偏移由 set_slice 在每次调用前设定（复合算子顺序执行，可安全复用同一实例）
// - backward() 输出宽度取"前向输入通道数"（forward/forward_device 缓存）；**未执行过前向时
//   显式失败**（此前会静默退化为 src_off + count，宽度可能小于真实输入通道数 → 静默错误）
// - 写入**调用方提供的**目标缓冲（前向 cat 写入）由 copy_into_gpu 承担（使用
//   k_channel_slice_into_* 部分写 shader，区间外保留原值）；本算子的 GPU 路径
//   forward_device 始终分配并返回自己的输出缓冲（整缓冲覆盖，区间外写 0）
// - CPU 路径 forward 仅用于数值对拍与 GPU 不可用时回退
// - 无超参（serialize/deserialize 恒为空对象 "{}"）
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
    // 唯一配置入口（本类型无 setup 通路，见文件头说明）
    void set_slice(size_t src_channel_offset, size_t dst_channel_offset, size_t channel_count);

    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    const std::vector<Parameter*>& parameters() override { return parameters_; }
    std::string type() const override { return "_channel_slice"; }
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }
    // 无超参：切片参数每次调用前由 set_slice 设定，不参与序列化
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }

    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // GPU 常驻反向：dy 入 GPU、dX 不出 GPU。复用前向同一 shader（k_channel_slice_*），
    // 经 push 常量读写侧互换实现梯度回填：新输出宽 = cached_src_channels_（与 CPU
    // backward 同一依赖），输出 [src_off_+c] = 梯度 [dst_off_+c]，区间外写 0。
    // 无参数 ⇒ 不涉 pending；前向未执行（cached_src_channels_==0）显式失败不猜宽度。
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;

    // 部分写：把 src 的 [src_off, src_off+count) 通道拷贝进**已分配**的目标缓冲 dst 的
    // [dst_off, dst_off+count) 区间；**区间外不碰**（保留 dst 原值）。
    // dst 的通道维必须 ≥ dst_off + count；通道维由 dst.element_count() / (batch*hw) 反推，
    // 因此 dst 可以比 src 宽（这正是与 forward_device 的区别：后者整缓冲覆盖、区间外写 0）。
    // 供复合算子组装 cat 输出使用（逐段填充同一缓冲，而不是每段新建缓冲）。
    // 使用 k_channel_slice_into_glsl / k_channel_slice_into_hlsl，线程数 = batch*count*hw。
    mylib::result<void> copy_into_gpu(const gpu::GpuTensor& src, gpu::GpuTensor& dst,
                                      size_t src_off, size_t dst_off, size_t count,
                                      size_t batch, size_t hw);

private:
    size_t src_off_ = 0;
    size_t dst_off_ = 0;
    size_t count_ = 0;
    // 前向输入通道数缓存（backward 输出宽度的唯一正确来源）
    size_t cached_src_channels_ = 0;
    std::vector<Parameter*> parameters_;
};

} // namespace AI::neural_network::operators
