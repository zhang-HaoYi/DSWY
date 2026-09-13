// silu_operator.cpp - SiLU 激活函数算子实现
// 实现 SiluOperator 的前向传播、反向传播和注册
//
// SiLU(x) = x * sigmoid(x)，逐元素
// 反向：dx = dy * (sig + y * (1 - sig))，其中 sig = sigmoid(x), y = x * sig
//
// 实现说明：
// - 前向缓存 sigmoid(x) 和输出 y，供反向使用
// - 激活无参数，parameters() 返回空

#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/elementwise_shader.h"
#include <cmath>

namespace AI::neural_network::operators {

const std::vector<Parameter*>& SiluOperator::parameters() {
    return parameters_;
}

mylib::result<Tensor> SiluOperator::forward(const Tensor& input) {
    // 缓存输入（供反向 / GPU backward 使用）
    cached_input_ = input;
    // 缓存 sigmoid(x)
    cached_sigmoid_ = Tensor(input.shape());
    Tensor out(input.shape());

    for (size_t i = 0; i < input.size(); ++i) {
        float x = input.data()[i];
        float sig = 1.0f / (1.0f + std::exp(-x));
        cached_sigmoid_.data()[i] = sig;
        out.data()[i] = x * sig;
    }

    // 缓存输出
    cached_output_ = out;

    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> SiluOperator::backward(const Tensor& grad_output) {
    // 越界防护：CPU backward 依赖 cached_sigmoid_/cached_output_，任一无则无法反向
    if (cached_sigmoid_.size() == 0 || cached_output_.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable,
            "SiluOperator::backward: 缺少前向缓存（cached_sigmoid_/cached_output_），无法反向");
    }
    Tensor dx(grad_output.shape());

    for (size_t i = 0; i < grad_output.size(); ++i) {
        float g = grad_output.data()[i];
        float sig = cached_sigmoid_.data()[i];
        float y = cached_output_.data()[i];
        // dx = dy * (sig + y * (1 - sig))
        dx.data()[i] = g * (sig + y * (1.0f - sig));
    }

    return mylib::result<Tensor>::success(std::move(dx));
}

std::string SiluOperator::type() const { return "silu"; }

mylib::result<std::string> SiluOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> SiluOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// ── GPU 快路径（仿激活算子样板，forward + backward）──
bool SiluOperator::gpu_kernel_supported() const {
    return true;
}

// 设备感知入口：优先 GPU 最少传输；GPU 不可用/调度失败回退 CPU
mylib::result<gpu::ComputeOutput> SiluOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "SiLU GPU 回退缺少 CPU 输入");
    }
    auto r = forward(in.cpu);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

// GPU 核：逐元素 SiLU，输入已持 GPU 缓冲，输出保持在 GPU（不下载）
mylib::result<gpu::GpuTensor> SiluOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    // 分配输出 GPU 缓冲（大图保护：分配失败静默回退）
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, input.element_count(), input.layout())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    // 逐元素算子输出形状与输入一致（供下载时保持 4D [N,C,H,W]，兼容 CPU 下游算子读取）
    if (input.has_shape()) {
        out.set_shape(input.shape());
    }

    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_elementwise_silu_forward_hlsl
        : gpu::shaders::k_elementwise_silu_forward_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "silu_forward";
    cfg.push_constants = { static_cast<uint32_t>(input.element_count()) };

    auto* disp = ctx.dispatcher();
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},   // x
        {1, rhi::descriptor_type::storage_buffer, 1, 0}    // y
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "设置 SiLU 前向着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "创建 SiLU 前向描述符集失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(input.element_count()), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "SiLU GPU 调度失败: " + dr.error_message);
    }

    // ── 最少传输：GPU forward 零下载 ──
    // CPU 反向缓存仅在「不下载即可获得」时填充：
    //   - from_cpu：run_gpu_forward 已把 CPU 数据存入 gpu_input_cache_ 的 host_data
    //     （天然 CPU 镜像），本处直接拷贝，免费。
    //   - from_gpu：前层 GPU 共享，无 host 镜像 → 本轮不填 cached_input_（保持空），
    //     GPU backward 复用 gpu_input_cache_；仅真正回退 CPU backward 时 sync 一次下载。
    if (input.has_host()) {
        cached_input_ = Tensor(input.has_shape() ? input.shape()
                                                 : std::vector<size_t>{input.element_count()});
        const size_t n_in = std::min(cached_input_.size(), input.host_data().size());
        std::copy(input.host_data().begin(),
                  input.host_data().begin() + static_cast<std::ptrdiff_t>(n_in),
                  cached_input_.data());
        build_cpu_backward_cache_();   // 补齐 CPU backward 的 sigmoid/output 缓存
    } else {
        cached_input_ = Tensor();
        cached_sigmoid_ = Tensor();
        cached_output_ = Tensor();
    }
    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// 基于 cached_input_（非空）重建 CPU 反向缓存 cached_sigmoid_/cached_output_
void SiluOperator::build_cpu_backward_cache_() {
    // 越界防护：空输入不填充（仿照源实现对空容量的安全检查）
    if (cached_input_.size() == 0) return;
    cached_sigmoid_ = Tensor(cached_input_.shape());
    cached_output_ = Tensor(cached_input_.shape());
    for (size_t i = 0; i < cached_input_.size(); ++i) {
        float x = cached_input_.data()[i];
        float sig = 1.0f / (1.0f + std::exp(-x));
        cached_sigmoid_.data()[i] = sig;
        cached_output_.data()[i] = x * sig;
    }
}

// 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，仅回退时这一次下载）
bool SiluOperator::sync_cpu_backward_cache_from_gpu() {
    // 已有 CPU 反向缓存（from_cpu 免费填充 / 本层 CPU 前向填充）→ 无需取回
    if (cached_input_.size() > 0) return true;
    if (!gpu_input_cache_.has_gpu_buffer()) return false;   // 无 GPU 输入源

    auto& ctx = compute::compute_context::instance();
    gpu::GpuTensor copy = gpu_input_cache_.share_buffer();
    if (!ctx.download_from_gpu(copy)) return false;          // 仅回退路径这一次下载

    cached_input_ = Tensor(gpu_input_cache_.has_shape()
                               ? gpu_input_cache_.shape()
                               : std::vector<size_t>{gpu_input_cache_.element_count()});
    const size_t n_in = std::min(cached_input_.size(), copy.host_data().size());
    std::copy(copy.host_data().begin(),
              copy.host_data().begin() + static_cast<std::ptrdiff_t>(n_in),
              cached_input_.data());
    build_cpu_backward_cache_();   // 重建 sigmoid/output
    return true;
}

// GPU 反向：dX = dY * (sig + x*sig*(1-sig))
mylib::result<Tensor> SiluOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_log, "<Silu> [DIAG] entering backward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    size_t n = grad_output.size();
    gpu::GpuTensor gpu_x, gpu_dy, gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_x, n, LayoutKind::image) ||
        !ctx.allocate_gpu_tensor(gpu_dy, n, LayoutKind::image) ||
        !ctx.allocate_gpu_tensor(gpu_dx, n, LayoutKind::image)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 缓冲分配失败");
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (!ctx.upload_to_gpu(gpu_dy)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 上传失败");
    }

    // 输入优先复用本算子前向的 GPU 输入缓存（零重传）；仅无 GPU 输入缓存时
    // 才从 cached_input_ 上传一次（CPU 单设备回退场景）。
    if (gpu_input_cache_.has_gpu_buffer()) {
        gpu_x = gpu_input_cache_;   // 共享前向 GPU 输入 buffer，零上传
    } else {
        gpu_x.set_host(cached_input_.values(), LayoutKind::image);
        if (!ctx.upload_to_gpu(gpu_x)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "backward GPU 输入上传失败");
        }
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_elementwise_silu_backward_hlsl
        : gpu::shaders::k_elementwise_silu_backward_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "silu_backward";
    cfg.push_constants = { static_cast<uint32_t>(n) };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "设置 SiLU 反向着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "创建 SiLU 反向描述符集失败");
    }
    disp->bind_buffer(0, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
    if (!dr.success) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "SiLU GPU 调度失败: " + dr.error_message);
    }
    if (!ctx.download_from_gpu(gpu_dx)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 下载失败");
    }

    Tensor result(grad_output.shape());
    std::copy(gpu_dx.host_data().begin(), gpu_dx.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}

} // namespace AI::neural_network::operators
