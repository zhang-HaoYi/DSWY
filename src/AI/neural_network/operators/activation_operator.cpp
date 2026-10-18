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

// 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，仅回退时这一次下载）
// 镜像 SiluOperator::sync_cpu_backward_cache_from_gpu（silu_operator.cpp:207-225），
// 但无需 build_cpu_backward_cache_ 步——Activation 的四种激活导数在 backward 内
// 按需现场求导，只需输入镜像 cached_input_ 就位。
bool ActivationOperator::sync_cpu_backward_cache_from_gpu() {
    // 已有 CPU 输入镜像（from_cpu 免费填充 / 本层 CPU 前向填充）→ 无需取回
    if (cached_input_.size() > 0) return true;
    if (!gpu_input_cache_.has_gpu_buffer()) return false;   // 无 GPU 输入源

    auto& ctx = compute::compute_context::instance();
    gpu::GpuTensor copy = gpu_input_cache_.share_buffer();
    if (!ctx.download_from_gpu(copy)) return false;          // 仅回退路径这一次下载

    // 按驻留 shape（或退化为元素数）重建输入镜像并拷贝
    cached_input_ = Tensor(gpu_input_cache_.has_shape()
                               ? gpu_input_cache_.shape()
                               : std::vector<size_t>{gpu_input_cache_.element_count()});
    const size_t n_in = std::min(cached_input_.size(), copy.host_data().size());
    std::copy(copy.host_data().begin(),
              copy.host_data().begin() + static_cast<std::ptrdiff_t>(n_in),
              cached_input_.data());
    return true;
}

// GPU 张量反向核（dX 不出 GPU）：复用前向的 GPU 输入缓存做零重传
// 结构对齐 SiluOperator::backward_gpu_tensor（守卫链 → 分配 → dispatch → 不下载返回），
// 与 Silu 的唯一结构差异是 push_constants 必须额外携带 activation_type_（act）。
mylib::result<gpu::GpuTensor> ActivationOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "Activation backward: GPU 上下文不可用");
    }
    const size_t n = grad_output.element_count();
    // 契约校验与两个兄弟算子（conv2d/bn）对齐：`set_host()` 能构造出「有 host、有 element_count、
    // 但无 buffer」的合法对象，若放行会让下面的 bind_buffer 拿到空 shared_ptr（描述符写入空资源，
    // shader 读到不可预期数据）。
    if (!grad_output.has_gpu_buffer() || n == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Activation backward: grad_output 无有效 GPU 缓冲");
    }
    // 反向所需的输入必须来自前向的 GPU 输入缓存（零重传）；缺失则交由调用方回退 CPU
    if (!gpu_input_cache_.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "Activation backward GPU: 缺少前向 GPU 输入缓存");
    }
    // 尺寸守卫：激活是逐元素算子，前向输入与梯度的元素数必须相等——这是一条便宜且完备的
    // 不变量。不等说明驻留缓存陈旧/误配，继续算会越界读或把陈旧输入算出的梯度静默当成本次结果。
    if (gpu_input_cache_.element_count() != n) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Activation backward GPU: 前向输入缓存元素数与梯度不一致");
    }
    // P2 存储一致性守卫：dy 与前向输入缓存 dtype 不一致（混合链）⇒ 回退 CPU
    if (gpu_input_cache_.dtype() != grad_output.dtype()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Activation backward GPU: dy 与前向输入缓存存储精度不一致，回退 CPU");
    }

    gpu::GpuTensor gpu_x = gpu_input_cache_.share_buffer();
    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, n, LayoutKind::image, grad_output.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    if (grad_output.has_shape()) gpu_dx.set_shape(grad_output.shape());

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        // 复用旧通道同一套反向着色器四变体（glsl/hlsl × fp32/fp16）
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_elementwise_activation_backward_glsl,
            gpu::shaders::k_elementwise_activation_backward_fp16_glsl,
            gpu::shaders::k_elementwise_activation_backward_hlsl,
            gpu::shaders::k_elementwise_activation_backward_fp16_hlsl,
            "activation_backward",
            ctx.backend() == rhi::backend_type::directx12, grad_output.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(n),
        static_cast<uint32_t>(activation_type_)   // act：与 Silu 的唯一结构差异
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "Activation backward 着色器设置失败");
    }
    disp->bind_buffer(0, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "Activation backward 调度失败: " + dr.error_message);
    }
    // dX 不下载：直接返回 GPU 缓冲
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

// GPU backward（CPU 梯度通道）：上传 dy → 调 GPU 张量反向核 → 下载 dX
// 薄包装对齐 SiluOperator::backward_gpu_impl 模式；核代码唯一实现于 backward_gpu_tensor。
mylib::result<Tensor> ActivationOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_inf, "<Activation> [DIAG] entering backward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    gpu::GpuTensor gpu_dy;
    // P2：dy 存储随反向锚（驻留前向缓存 dtype / 否则精度状态；OFF 恒 fp32 零变化）
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::image,
                                 backward_anchor_dtype())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    {
        diagnostics::upload_site_scope site("act_bwd_dy");
        if (!ctx.upload_to_gpu(gpu_dy)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "Activation backward GPU 上传失败");
        }
    }

    // 本通道的输入可能来自 CPU 前向（cached_input_ 有值而 gpu_input_cache_ 为空）：
    // 这里补一次上传，保持旧通道原有的可用性（GPU 张量反向核本身要求缓存已驻留）。
    // 缓存选择与 silu_operator.cpp 的既有先例同构：仅当「无 CPU 输入镜像（GPU 前向路径）
    // 或驻留缓存与镜像元素数一致」时才复用驻留缓冲，否则重新上传 cached_input_——
    // 把陈旧的驻留缓存当成本次输入，会让逐元素算子静默产出错梯度（无处可察）。
    const bool can_reuse_resident =
        gpu_input_cache_.has_gpu_buffer() &&
        (cached_input_.size() == 0 ||
         gpu_input_cache_.element_count() == cached_input_.size());
    if (!can_reuse_resident && cached_input_.size() > 0) {
        gpu::GpuTensor gpu_x;
        // P2：fresh 上传的 x 存储随 dy（与反向着色器变体同轴）
        if (!ctx.allocate_gpu_tensor(gpu_x, cached_input_.size(), LayoutKind::image,
                                     gpu_dy.dtype())) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        gpu_x.set_host(cached_input_.values(), LayoutKind::image);
        if (cached_input_.ndim() > 0) gpu_x.set_shape(cached_input_.shape());
        // x 补传无 scope，对齐 Silu 惯例（silu_operator.cpp 的输入补传不设 upload_site_scope）
        if (!ctx.upload_to_gpu(gpu_x)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error,
                "Activation backward GPU 输入上传失败");
        }
        gpu_input_cache_ = gpu_x;
    }

    auto dx = backward_gpu_tensor(gpu_dy);
    if (!dx.ok()) {
        return mylib::result<Tensor>::failure(dx.error(), dx.message());
    }
    gpu::GpuTensor dl = dx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error,
            "Activation backward GPU 下载 grad_input 失败");
    }
    Tensor result(grad_output.ndim() > 0 ? grad_output.shape()
                                        : std::vector<size_t>{dl.host_data().size()});
    std::copy(dl.host_data().begin(), dl.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}

} // namespace AI::neural_network::operators