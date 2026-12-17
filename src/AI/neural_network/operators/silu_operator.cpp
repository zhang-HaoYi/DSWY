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
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"
// 静默回退可见化（spec S7 / 计划 Task 7 Step 1）：回退台账
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include <cmath>
#include <string>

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

    // T8-4 评估记录：曾试将 std::exp 换为 core::exp_neg_clamp 向量近似以提速，
    // 但该近似在 fp32 下与 libm 有 1e-7 量级差异，会使 v3 训练产物指纹
    // （test_v3_train_profile 的 fnv1a64 门）与 v1 loss 读数漂移；为守住位级指纹门
    // 与 v1 零数值回退，本轮保持 libm 精确 exp 不改。改进方向另登记于 train.md §13.15.12。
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
    // 静默回退可见化（spec S7）：同 conv2d —— 仅首次按 (算子, 类别) 打印 + 累计计数
    diagnostics::note_gpu_fallback(
        "silu", "forward_device 回退 → CPU 前向",
        std::string("目标设备=") +
            (compute_device() == compute::compute_device::RHI ? "RHI" : "CPU") +
            " GPU 失败原因=" + gout.message());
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
    // P2：输出存储随输入 dtype（混合链自洽；OFF 轨恒 fp32 零变化）
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, input.element_count(), input.layout(),
                                 input.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    // 逐元素算子输出形状与输入一致（供下载时保持 4D [N,C,H,W]，兼容 CPU 下游算子读取）
    if (input.has_shape()) {
        out.set_shape(input.shape());
    }

    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_elementwise_silu_forward_glsl,
            gpu::shaders::k_elementwise_silu_forward_fp16_glsl,
            gpu::shaders::k_elementwise_silu_forward_hlsl,
            gpu::shaders::k_elementwise_silu_forward_fp16_hlsl,
            "silu_forward",
            ctx.backend() == rhi::backend_type::directx12, input.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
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

// GPU 张量反向核（dX 不出 GPU）：复用前向的 GPU 输入缓存做零重传
mylib::result<gpu::GpuTensor> SiluOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    const size_t n = grad_output.element_count();
    // 契约校验与两个兄弟算子（conv2d/bn）对齐：`set_host()` 能构造出「有 host、有 element_count、
    // 但无 buffer」的合法对象，若放行会让下面的 bind_buffer 拿到空 shared_ptr（描述符写入空资源，
    // shader 读到不可预期数据）。
    if (!grad_output.has_gpu_buffer() || n == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "SiLU backward: grad_output 无有效 GPU 缓冲");
    }
    // 反向所需的输入必须来自前向的 GPU 输入缓存（零重传）；缺失则交由调用方回退 CPU
    if (!gpu_input_cache_.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "SiLU backward GPU: 缺少前向 GPU 输入缓存");
    }
    // 尺寸守卫：silu 是逐元素算子，前向输入与梯度的元素数必须相等——这是一条便宜且完备的
    // 不变量。不等说明驻留缓存陈旧/误配，继续算会越界读或把陈旧输入算出的梯度静默当成本次结果。
    if (gpu_input_cache_.element_count() != n) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "SiLU backward GPU: 前向输入缓存元素数与梯度不一致");
    }
    // P2 存储一致性守卫：dy 与前向输入缓存 dtype 不一致（混合链）⇒ 回退 CPU
    if (gpu_input_cache_.dtype() != grad_output.dtype()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "SiLU backward GPU: dy 与前向输入缓存存储精度不一致，回退 CPU");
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
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_elementwise_silu_backward_glsl,
            gpu::shaders::k_elementwise_silu_backward_fp16_glsl,
            gpu::shaders::k_elementwise_silu_backward_hlsl,
            gpu::shaders::k_elementwise_silu_backward_fp16_hlsl,
            "silu_backward",
            ctx.backend() == rhi::backend_type::directx12, grad_output.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = { static_cast<uint32_t>(n) };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "SiLU backward 着色器设置失败");
    }
    disp->bind_buffer(0, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "SiLU backward 调度失败: " + dr.error_message);
    }
    // dX 不下载：直接返回 GPU 缓冲
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

// GPU backward（CPU 梯度通道）：上传 dy → 调 GPU 张量反向核 → 下载 dX
mylib::result<Tensor> SiluOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_log, "<Silu> [DIAG] entering backward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    gpu::GpuTensor gpu_dy;
    // P2：dy 存储随反向锚（驻留前向缓存 dtype / 否则精度状态；OFF 恒 fp32）
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::image,
                                 backward_anchor_dtype())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    {
        diagnostics::upload_site_scope site("silu_bwd_dy");
        if (!ctx.upload_to_gpu(gpu_dy)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "SiLU backward GPU 上传失败");
        }
    }

    // 本通道的输入可能来自 CPU 前向（cached_input_ 有值而 gpu_input_cache_ 为空）：
    // 这里补一次上传，保持旧通道原有的可用性（GPU 张量反向核本身要求缓存已驻留）。
    // 缓存选择与 dense_operator.cpp 的既有先例同构：仅当「无 CPU 输入镜像（GPU 前向路径）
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
        if (!ctx.upload_to_gpu(gpu_x)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "SiLU backward GPU 输入上传失败");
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
            mylib::error_code::internal_error, "SiLU backward GPU 下载 grad_input 失败");
    }
    Tensor result(grad_output.ndim() > 0 ? grad_output.shape()
                                        : std::vector<size_t>{dl.host_data().size()});
    std::copy(dl.host_data().begin(), dl.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}

} // namespace AI::neural_network::operators
