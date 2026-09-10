// operator_base.cpp - OperatorBase 默认虚方法实现
//
// forward_multi_device 默认实现：逐输入下载 GPU → CPU，调用 forward_multi

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/compute/compute_context.h"

namespace AI::neural_network {

mylib::result<gpu::ComputeOutput>
OperatorBase::forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) {
    std::vector<Tensor> cpu_inputs;
    cpu_inputs.reserve(inputs.size());
    for (auto& in : inputs) {
        if (in.has_cpu()) {
            cpu_inputs.push_back(in.cpu);
        } else if (in.has_gpu()) {
            auto& ctx = compute::compute_context::instance();
            gpu::GpuTensor copy = in.gpu.share_buffer();
            if (!ctx.download_from_gpu(copy)) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::internal_error, "forward_multi_device: GPU 输入下载失败");
            }
            Tensor t;
            if (copy.has_shape() && !copy.shape().empty()) {
                t = Tensor(copy.shape());
                std::copy(copy.host_data().begin(), copy.host_data().end(), t.data());
            } else {
                t = Tensor({copy.host_data().size()});
                std::copy(copy.host_data().begin(), copy.host_data().end(), t.data());
            }
            cpu_inputs.push_back(std::move(t));
        } else {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, "forward_multi_device: 输入无数据");
        }
    }
    auto r = forward_multi(cpu_inputs);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    LayoutKind layout = inputs.empty() ? LayoutKind::image : inputs[0].layout;
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), layout));
}

} // namespace AI::neural_network
