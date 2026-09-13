// channel_slice_operator.cpp - 通道区间拷贝算子实现
//
// 语义：dst[b, dst_off + c, h, w] = src[b, src_off + c, h, w]，c ∈ [0, count)
// - forward     ：把输入通道区间 [src_off, src_off+count) 拷入输出 [dst_off, dst_off+count)，
//                 输出通道数 = dst_off + count，其余通道（含 [0, dst_off)）为 0
// - backward    ：把梯度 [dst_off, dst_off+count) 回填到输入侧 [src_off, src_off+count)，
//                 宽度取前向输入通道数（缓存），其余通道置 0
// - forward_device：GPU 零拷贝路径；线程数 = 目标缓冲全量（B*C_dst*HW），切片区间外写 0，
//                 保证整缓冲有定义值（GPU 新分配缓冲内容未定义，见 shader 头注释）
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - GLSL / HLSL 双份 shader（DX12 用原生 HLSL，不经翻译器）
// - 无 setup()：框架的 create_sub / DAGBuilder 只转发硬编码类型列表，set_slice 是唯一配置入口

#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/channel_slice_shader.h"

#include <algorithm>

namespace AI::neural_network::operators {

void ChannelSliceOperator::set_slice(size_t src_channel_offset,
                                     size_t dst_channel_offset,
                                     size_t channel_count) {
    src_off_ = src_channel_offset;
    dst_off_ = dst_channel_offset;
    count_ = channel_count;
}

// CPU 路径：dst[b, dst_off+c, :, :] = src[b, src_off+c, :, :]，其余通道为 0
mylib::result<Tensor> ChannelSliceOperator::forward(const Tensor& input) {
    if (input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: 输入须为 4D [N,C,H,W]");
    }
    if (count_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: count 未设置");
    }
    const size_t B = input.dim(0);
    const size_t C_src = input.dim(1);
    const size_t H = input.dim(2);
    const size_t W = input.dim(3);
    if (src_off_ + count_ > C_src) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: src 通道区间越界");
    }
    cached_src_channels_ = C_src;  // 供 backward 确定梯度宽度
    const size_t C_dst = dst_off_ + count_;
    const size_t HW = H * W;

    Tensor out({B, C_dst, H, W});
    std::fill(out.data(), out.data() + out.size(), 0.0f);
    for (size_t b = 0; b < B; ++b) {
        for (size_t c = 0; c < count_; ++c) {
            const float* s = input.data() + (b * C_src + src_off_ + c) * HW;
            float* d = out.data() + (b * C_dst + dst_off_ + c) * HW;
            std::copy(s, s + HW, d);
        }
    }
    return mylib::result<Tensor>::success(std::move(out));
}

// 反向：把 grad 的 [dst_off, dst_off+count) 回填到 [src_off, src_off+count)，其余通道为 0
// 输出宽度 = 前向输入通道数（缓存值）；未执行过前向时退化为 src_off_ + count_
mylib::result<Tensor> ChannelSliceOperator::backward(const Tensor& grad_output) {
    if (grad_output.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::backward: 梯度须为 4D");
    }
    const size_t B = grad_output.dim(0);
    const size_t C_dst = grad_output.dim(1);
    const size_t H = grad_output.dim(2);
    const size_t W = grad_output.dim(3);
    if (dst_off_ + count_ > C_dst) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::backward: dst 通道区间越界");
    }
    const size_t C_src = (cached_src_channels_ != 0) ? cached_src_channels_
                                                     : (src_off_ + count_);
    if (src_off_ + count_ > C_src) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::backward: src 通道区间越界");
    }
    const size_t HW = H * W;

    Tensor out({B, C_src, H, W});
    std::fill(out.data(), out.data() + out.size(), 0.0f);
    for (size_t b = 0; b < B; ++b) {
        for (size_t c = 0; c < count_; ++c) {
            const float* s = grad_output.data() + (b * C_dst + dst_off_ + c) * HW;
            float* d = out.data() + (b * C_src + src_off_ + c) * HW;
            std::copy(s, s + HW, d);
        }
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<gpu::ComputeOutput> ChannelSliceOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available();
    const bool has_input = in.has_gpu() || in.has_cpu();
    if (!want_gpu || !has_input || count_ == 0) {
        if (!in.has_cpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::unavailable, "ChannelSlice GPU 回退缺少 CPU 输入");
        }
        auto r = forward(in.cpu);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), in.layout));
    }

    // 输入准备：GPU 输入 → 共享缓冲（零传输）；CPU 输入 → 本层上传一次
    // （与 GpuOperator::run_gpu_forward 的"前层 CPU → 本层自传"约定一致）
    gpu::GpuTensor gpu_in;
    if (in.has_gpu()) {
        gpu_in = in.gpu.share_buffer();
    } else {
        if (!ctx.allocate_gpu_tensor(gpu_in, in.cpu.size(), in.layout)) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        gpu_in.set_host(in.cpu.values(), in.layout);
        if (in.cpu.ndim() > 0) {
            std::vector<size_t> shape(in.cpu.shape().begin(), in.cpu.shape().end());
            gpu_in.set_shape(shape);
        }
        if (!ctx.upload_to_gpu(gpu_in)) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    // 形状：取输入 GpuTensor 携带的 shape
    if (!gpu_in.has_shape() || gpu_in.shape().size() != 4) {
        // 姊妹算子约定（layout_adaptor）：同时持有 CPU 数据时降级而非让整个前向失败
        if (in.has_cpu()) {
            auto r = forward(in.cpu);
            if (!r.ok()) {
                return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
            }
            return mylib::result<gpu::ComputeOutput>::success(
                gpu::ComputeOutput::cpu_result(r.value(), in.layout));
        }
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: GPU 输入缺少 4D shape 且无 CPU 数据");
    }
    const auto& shp = gpu_in.shape();
    const size_t B = shp[0];
    const size_t C_src = shp[1];
    const size_t H = shp[2];
    const size_t W = shp[3];
    if (src_off_ + count_ > C_src) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: src 通道区间越界");
    }
    cached_src_channels_ = C_src;  // 供 backward 确定梯度宽度
    const size_t C_dst = dst_off_ + count_;
    const size_t HW = H * W;
    // 线程数 = 目标缓冲全量（非 B*count*HW）：[0, dst_off) 等切片外通道由 shader 写 0，
    // 保证整缓冲有定义值（GPU 新分配缓冲内容未定义）
    const size_t total = B * C_dst * HW;
    if (total == 0) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: 元素总数为 0");
    }

    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, total, in.layout)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    out.set_shape({B, C_dst, H, W});

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_channel_slice_hlsl
        : gpu::shaders::k_channel_slice_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "channel_slice";
    cfg.push_constants = {
        static_cast<uint32_t>(B), static_cast<uint32_t>(C_src),
        static_cast<uint32_t>(C_dst), static_cast<uint32_t>(HW),
        static_cast<uint32_t>(src_off_), static_cast<uint32_t>(dst_off_),
        static_cast<uint32_t>(count_), static_cast<uint32_t>(total)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "ChannelSlice 着色器设置失败");
    }
    disp->bind_buffer(0, &gpu_in.buffer(),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "ChannelSlice 调度失败: " + dr.error_message);
    }

    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::gpu_result(std::move(out), in.layout));
}

} // namespace AI::neural_network::operators
