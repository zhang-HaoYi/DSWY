// channel_slice_operator.cpp - 通道区间拷贝算子实现
//
// 语义：dst[b, dst_off + c, h, w] = src[b, src_off + c, h, w]，c ∈ [0, count)
// - forward     ：把输入通道区间 [src_off, src_off+count) 拷入输出 [dst_off, dst_off+count)，
//                 输出通道数 = dst_off + count，其余通道（含 [0, dst_off)）为 0
// - backward    ：把梯度 [dst_off, dst_off+count) 回填到输入侧 [src_off, src_off+count)，
//                 宽度取前向输入通道数（缓存），其余通道置 0；未执行过前向 → 显式失败
// - forward_device：GPU 零拷贝路径；线程数 = 目标缓冲全量（B*C_dst*HW），切片区间外写 0，
//                 保证整缓冲有定义值（GPU 新分配缓冲内容未定义，见 shader 头注释）
// - copy_into_gpu：部分写路径（k_channel_slice_into_*）；只在目标缓冲的指定通道区间内写入，
//                 区间外保留原值，供复合算子组装 cat 输出（目标缓冲比 src 宽）
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - GLSL / HLSL 双份 shader（DX12 用原生 HLSL，不经翻译器）
// - 无 setup()：框架的 create_sub / DAGBuilder 只转发硬编码类型列表，set_slice 是唯一配置入口

#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/shaders/channel_slice_shader.h"
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"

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
// 输出宽度 = 前向输入通道数（缓存值）；未执行过前向 → 显式失败（宽度不可知，不能猜）
mylib::result<Tensor> ChannelSliceOperator::backward(const Tensor& grad_output) {
    if (grad_output.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::backward: 梯度须为 4D");
    }
    if (cached_src_channels_ == 0) {
        // 之前会静默退化为 src_off_ + count_：当切片不达源尾部时该宽度偏小，
        // 会把梯度写进错误宽度的张量并静默丢失尾部通道（下游对不上形状或静默错值）
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ChannelSlice::backward: 前向未执行，无法确定梯度宽度");
    }
    const size_t B = grad_output.dim(0);
    const size_t C_dst = grad_output.dim(1);
    const size_t H = grad_output.dim(2);
    const size_t W = grad_output.dim(3);
    if (dst_off_ + count_ > C_dst) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::backward: dst 通道区间越界");
    }
    const size_t C_src = cached_src_channels_;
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
        // P2：from_cpu 自传是链路入口 ⇒ 存储随精度状态（OFF 恒 fp32 零变化）
        if (!ctx.allocate_gpu_tensor(gpu_in, in.cpu.size(), in.layout,
                                     ctx.active_dtype())) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        gpu_in.set_host(in.cpu.values(), in.layout);
        if (in.cpu.ndim() > 0) {
            std::vector<size_t> shape(in.cpu.shape().begin(), in.cpu.shape().end());
            gpu_in.set_shape(shape);
        }
        {
            diagnostics::upload_site_scope site("chan_slice_from_cpu");
            if (!ctx.upload_to_gpu(gpu_in)) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::internal_error, ctx.last_error());
            }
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
    // P2：输出存储随输入 dtype（混合链自洽）
    if (!ctx.allocate_gpu_tensor(out, total, in.layout, gpu_in.dtype())) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    out.set_shape({B, C_dst, H, W});

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_channel_slice_glsl,
            gpu::shaders::k_channel_slice_fp16_glsl,
            gpu::shaders::k_channel_slice_hlsl,
            gpu::shaders::k_channel_slice_fp16_hlsl,
            "channel_slice",
            ctx.backend() == rhi::backend_type::directx12, gpu_in.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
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

// GPU 常驻反向：dy 入 GPU、dX 不出 GPU。复用前向同一 shader（k_channel_slice_*）——
// 反向在拓扑上就是「另一个方向的通道搬运」：新输出宽 = cached_src_channels_（写侧），
// 把梯度的 [dst_off_, dst_off_+count) 搬到新输出的 [src_off_, src_off_+count)，其余写 0。
// push 常量按读写侧互换注入（见下方映射注释），与 CPU backward :100-108 逐位等价。
// 注意：forward_device 不走 run_gpu_forward ⇒ gpu_input_cache_ 恒空，本反向**不得**
// 以「输入缓存缺失」为回退守卫；唯一依赖是 cached_src_channels_（与 CPU backward 同一依赖）。
mylib::result<gpu::GpuTensor> ChannelSliceOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "ChannelSlice backward: GPU 上下文不可用");
    }
    const size_t n = grad_output.element_count();
    if (!grad_output.has_gpu_buffer() || n == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ChannelSlice backward: grad_output 无有效 GPU 缓冲");
    }
    // 反向几何（B/C_dst/H/W）全部取自梯度形状，缺 4D 形状无法定位
    if (!grad_output.has_shape() || grad_output.shape().size() != 4) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ChannelSlice backward: grad_output 缺 4D 形状");
    }
    if (count_ == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice backward: count 未设置");
    }
    if (cached_src_channels_ == 0) {
        // 与 CPU backward（:78-83）同语义：宽度不能由 src_off_+count_ 猜
        //（切片不达源尾部时偏小 → 静默丢尾部通道梯度）
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ChannelSlice backward: 前向未执行，无法确定梯度宽度");
    }
    const auto& gs = grad_output.shape();
    const size_t B = gs[0];
    const size_t C_dst = gs[1];
    const size_t H = gs[2];
    const size_t W = gs[3];
    if (dst_off_ + count_ > C_dst) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ChannelSlice backward: dst 通道区间越界");
    }
    if (src_off_ + count_ > cached_src_channels_) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ChannelSlice backward: src 通道区间越界");
    }
    const size_t HW = H * W;
    // 写侧全量 = B * cached_src_channels_ * HW（新输出的每个元素都被写）
    const size_t total = B * cached_src_channels_ * HW;
    if (total == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice backward: 元素总数为 0");
    }
    if (n != B * C_dst * HW) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ChannelSlice backward: 梯度元素数与 4D 形状不自洽");
    }

    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, total, grad_output.layout(),
                                 grad_output.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_dx.set_shape({B, cached_src_channels_, H, W});

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        // 与 forward 同名同源合法：shader 缓存键 = name + 变体轴（fp16/backend），
        // 本调用只是同一批 shader 的另一次参数化使用
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_channel_slice_glsl,
            gpu::shaders::k_channel_slice_fp16_glsl,
            gpu::shaders::k_channel_slice_hlsl,
            gpu::shaders::k_channel_slice_fp16_hlsl,
            "channel_slice",
            ctx.backend() == rhi::backend_type::directx12, grad_output.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    // push 常量读写侧互换（shader 语义不变，映射即反向）：
    //   shader dst（写侧）= 新输出，宽 cached_src_channels_、写偏移 src_off_
    //   shader src（读侧）= grad_output，宽 C_dst、读偏移 dst_off_
    cfg.push_constants = {
        static_cast<uint32_t>(B),          // [0] B
        static_cast<uint32_t>(C_dst),      // [1] shader C_src（读侧宽 = 梯度通道数）
        static_cast<uint32_t>(cached_src_channels_),  // [2] shader C_dst（写侧宽）
        static_cast<uint32_t>(HW),         // [3] HW
        static_cast<uint32_t>(dst_off_),   // [4] shader src_off（读偏移 = dst_off_）
        static_cast<uint32_t>(src_off_),   // [5] shader dst_off（写偏移 = src_off_）
        static_cast<uint32_t>(count_),     // [6] count
        static_cast<uint32_t>(total)       // [7] total（写侧全量）
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "ChannelSlice backward 着色器设置失败");
    }
    // grad_output 为 const&：bind_buffer 只借用 shared_ptr 地址做描述符写入与保活快照，
    // 不修改指针本身，故 const_cast 安全（与文件内 copy_into_gpu 既有写法一致）
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "ChannelSlice backward 调度失败: " + dr.error_message);
    }
    // dX 不下载：直接返回 GPU 缓冲
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

// 部分写：只把 src 的 [src_off, src_off+count) 写进 dst 的 [dst_off, dst_off+count)，
// 区间外保留 dst 原值（用 k_channel_slice_into_*，线程数 = batch*count*hw）。
// 与 forward_device 的关键区别：dst 由调用方持有且**比 src 宽**，因此 C_dst 由元素总数反推。
mylib::result<void> ChannelSliceOperator::copy_into_gpu(
    const gpu::GpuTensor& src, gpu::GpuTensor& dst,
    size_t src_off, size_t dst_off, size_t count,
    size_t batch, size_t hw) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable, "ChannelSlice::copy_into_gpu: GPU 上下文不可用");
    }
    if (!src.has_gpu_buffer() || !dst.has_gpu_buffer()) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable, "ChannelSlice::copy_into_gpu: GPU 缓冲不可用");
    }
    if (count == 0 || batch == 0 || hw == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::copy_into_gpu: 尺寸非法");
    }
    if (!src.has_shape() || src.shape().size() != 4) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::copy_into_gpu: src 缺 4D shape");
    }
    const size_t C_src = src.shape()[1];
    if (src_off + count > C_src) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::copy_into_gpu: src 通道区间越界");
    }
    // dst 通道数由元素总数反推（B 与 HW 已知）——不能假设 C_dst == dst_off + count
    const size_t C_dst = dst.element_count() / (batch * hw);
    if (dst_off + count > C_dst) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::copy_into_gpu: dst 通道区间越界");
    }
    const size_t total = batch * count * hw;  // 只扫要写的区域

    // P2 存储一致性守卫：src/dst dtype 必须一致（同一次拷贝同一布局）
    if (src.dtype() != dst.dtype()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "ChannelSlice::copy_into_gpu: src/dst 存储精度不一致");
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_channel_slice_into_glsl,
            gpu::shaders::k_channel_slice_into_fp16_glsl,
            gpu::shaders::k_channel_slice_into_hlsl,
            gpu::shaders::k_channel_slice_into_fp16_hlsl,
            "channel_slice_into",
            ctx.backend() == rhi::backend_type::directx12, src.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(batch), static_cast<uint32_t>(C_src),
        static_cast<uint32_t>(C_dst), static_cast<uint32_t>(hw),
        static_cast<uint32_t>(src_off), static_cast<uint32_t>(dst_off),
        static_cast<uint32_t>(count), static_cast<uint32_t>(total)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, "ChannelSlice::copy_into_gpu 着色器设置失败");
    }
    // src 为 const&：bind_buffer 只借用 shared_ptr 的地址做描述符写入与保活快照，
    // 不修改指针本身，故 const_cast 安全（与文件内既有 shared_ptr 绑定写法一致）
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(src.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &dst.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total), 1, 1);
    if (!dr.success) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            "ChannelSlice::copy_into_gpu 调度失败: " + dr.error_message);
    }
    return mylib::result<void>::success();
}

} // namespace AI::neural_network::operators
