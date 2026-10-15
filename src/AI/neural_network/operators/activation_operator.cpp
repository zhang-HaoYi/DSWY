// activation_operator.cpp - 激活函数算子实现
// 实现 ActivationOperator 的前向传播、反向传播和注册
//
// 支持 ReLU、Sigmoid 等激活函数类型
//
// 实现说明：
// - ReLU 使用官方普通 ReLU（无上界），前反向导数一致
// - 前向缓存输入（输入侧梯度需要），回收于下一次前向
// - 激活无参数，parameters() 返回空

#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/shaders/elementwise_shader.h"
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"
#include <cmath>

namespace AI::neural_network::operators {

ActivationOperator::ActivationOperator(ActivationType type)
    : activation_type_(type) {}

const std::vector<Parameter*>& ActivationOperator::parameters() {
    return parameters_;
}

mylib::result<Tensor> ActivationOperator::forward(const Tensor& input) {
    cached_input_ = input;
    Tensor out(input.shape());
    for (size_t i = 0; i < input.size(); ++i) {
        float x = input.data()[i];
        switch (activation_type_) {
            case ActivationType::RELU:
                out.data()[i] = x > 0.0f ? x : 0.0f;
                break;
            case ActivationType::SIGMOID:
                out.data()[i] = 1.0f / (1.0f + std::exp(-x));
                break;
            case ActivationType::TANH:
                out.data()[i] = std::tanh(x);
                break;
            case ActivationType::LEAKY_RELU:
                out.data()[i] = x > 0.0f ? x : 0.01f * x;
                break;
        }
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> ActivationOperator::backward(const Tensor& grad_output) {
    Tensor dx(grad_output.shape());
    const float* x = cached_input_.data();
    for (size_t i = 0; i < grad_output.size(); ++i) {
        float g = grad_output.data()[i];
        float xi = x ? x[i] : 0.0f;
        switch (activation_type_) {
            case ActivationType::RELU:
                dx.data()[i] = (xi > 0.0f) ? g : 0.0f;
                break;
            case ActivationType::SIGMOID: {
                float s = 1.0f / (1.0f + std::exp(-xi));
                dx.data()[i] = g * s * (1.0f - s);
                break;
            }
            case ActivationType::TANH: {
                float t = std::tanh(xi);
                dx.data()[i] = g * (1.0f - t * t);
                break;
            }
            case ActivationType::LEAKY_RELU:
                dx.data()[i] = (xi > 0.0f) ? g : 0.01f * g;
                break;
        }
    }
    return mylib::result<Tensor>::success(std::move(dx));
}

std::string ActivationOperator::type() const { return "activation"; }

// P2-6：从 config 读取参数（如 negative_slope）
mylib::result<void> ActivationOperator::setup(const OperatorConfig& config) {
    auto it = config.params.find("negative_slope");
    if (it != config.params.end()) {
        try {
            if (auto* p = std::any_cast<float>(&it->second))  negative_slope_ = *p;
            else if (auto* p = std::any_cast<double>(&it->second)) negative_slope_ = static_cast<float>(*p);
            else if (auto* p = std::any_cast<int>(&it->second))   negative_slope_ = static_cast<float>(*p);
        } catch (...) {}
    }
    return mylib::result<void>::success();
}

// ── GPU 快路径（样板：首批热点算子）──
bool ActivationOperator::gpu_kernel_supported() const {
    return true;
}

// GPU 核：逐元素激活，输入已上传至 GPU 缓冲，输出保持在 GPU（不下载）
mylib::result<gpu::GpuTensor> ActivationOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    // 分配输出 GPU 缓冲（大图保护：分配失败静默回退）
    // P2：输出存储随输入 dtype（混合链自洽；OFF 轨恒 fp32 零变化）
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, input.element_count(), input.layout(),
                                 input.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_elementwise_activation_glsl,
            gpu::shaders::k_elementwise_activation_fp16_glsl,
            gpu::shaders::k_elementwise_activation_hlsl,
            gpu::shaders::k_elementwise_activation_fp16_hlsl,
            "elementwise_activation",
            ctx.backend() == rhi::backend_type::directx12, input.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(input.element_count()),        // n
        static_cast<uint32_t>(activation_type_)              // act
    };

    auto* disp = ctx.dispatcher();
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},   // 输入 x
        {1, rhi::descriptor_type::storage_buffer, 1, 0}    // 输出 y
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "设置激活着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "创建激活描述符集失败");
    }
    // 输入为 const 引用，仅绑定不修改；输出可写
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(input.element_count()), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "激活 GPU 调度失败: " + dr.error_message);
    }
    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// 设备感知入口：优先 GPU 最少传输；GPU 不可用/调度失败回退 CPU
mylib::result<gpu::ComputeOutput> ActivationOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }

    // CPU 回退：需 CPU 输入（前层仅 GPU 且调度失败场景暂要求调用方提供 CPU 源）
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "激活 GPU 回退缺少 CPU 输入");
    }
    auto r = forward(in.cpu);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

mylib::result<std::string> ActivationOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> ActivationOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// GPU backward：dX = dY * activation_derivative(X)
// 输入 cached_input_（前向缓存）和 grad_output，输出 grad_input
mylib::result<Tensor> ActivationOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_inf, "<Activation> [DIAG] entering backward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    size_t n = grad_output.size();

    // 上传 cached_input_ 和 grad_output 到 GPU
    // P2：反向三缓冲（x/dy/dx）同一存储 = 反向锚（OFF 恒 fp32 零变化）
    const gpu::GpuDType bdt = backward_anchor_dtype();
    gpu::GpuTensor gpu_x, gpu_dy;
    if (!ctx.allocate_gpu_tensor(gpu_x, n, LayoutKind::image, bdt) ||
        !ctx.allocate_gpu_tensor(gpu_dy, n, LayoutKind::image, bdt)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 缓冲分配失败");
    }
    gpu_x.set_host(cached_input_.values(), LayoutKind::image);
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    {
        diagnostics::upload_site_scope site("act_bwd_cache");
        if (!ctx.upload_to_gpu(gpu_x) || !ctx.upload_to_gpu(gpu_dy)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "backward GPU 上传失败");
        }
    }

    // 分配输出 grad_input
    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, n, LayoutKind::image, bdt)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 输出分配失败");
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_elementwise_activation_backward_glsl,
            gpu::shaders::k_elementwise_activation_backward_fp16_glsl,
            gpu::shaders::k_elementwise_activation_backward_hlsl,
            gpu::shaders::k_elementwise_activation_backward_fp16_hlsl,
            "activation_backward",
            ctx.backend() == rhi::backend_type::directx12, bdt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(n),
        static_cast<uint32_t>(activation_type_)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "设置 backward 着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "创建 backward 描述符集失败");
    }
    disp->bind_buffer(0, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
    if (!dr.success) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 调度失败: " + dr.error_message);
    }

    // 下载 grad_input
    if (!ctx.download_from_gpu(gpu_dx)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 下载失败");
    }

    Tensor result(grad_output.shape());
    std::copy(gpu_dx.host_data().begin(), gpu_dx.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}

} // namespace AI::neural_network::operators