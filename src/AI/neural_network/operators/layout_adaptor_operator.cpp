// layout_adaptor_operator.cpp - 布局转换算子实现
// 实现 LayoutAdaptorOperator 的前向/反向布局转换
//
// 数学（行主序）：
// - image→seq：输入 [B,C,H,W]（NCHW），输出 [B,T,C]，T=H*W
//     输出 out[b][t][c] = 输入 in[b][c][h][w]，t = h*W + w
//     即 in[(b*C + c)*H*W + t]，转置映射（不可简单 reshape）
// - seq→image：输入 [B,T,C]，输出 [B,C,H,W]
//     输出 out[b][c][h][w] = 输入 in[b][(h*W+w)][c]
// - 反向：两者互为转置（置换），梯度按同一索引规则 scatter-add 回填
//
// 设计约束：
// - 全程 mylib::result，不抛异常；支持 GPU（layout shader 前向 + 对向复用反向）
// - P2：fp16 存储走 packed 变体（pick_shader 四变体，dtype 轴=输入/梯度存储）

#include "AI/neural_network/operators/layout_adaptor_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/layout_adaptor_shader.h"
// P2：fp16/fp32 变体多轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"

#include <algorithm>
#include <any>
#include <cmath>

namespace AI::neural_network::operators {

LayoutAdaptorOperator::LayoutAdaptorOperator()
    : kind_(LayoutAdaptorKind::IMAGE_TO_SEQ) {}

LayoutAdaptorOperator::LayoutAdaptorOperator(LayoutAdaptorKind kind)
    : kind_(kind) {}

mylib::result<void> LayoutAdaptorOperator::setup(const OperatorConfig& config) {
    // 可选参数 "spatial"（vector<int>{H,W}），仅 seq→image 需要目标空间尺寸
    auto it = config.params.find("spatial");
    if (it != config.params.end()) {
        try {
            if (auto p = std::any_cast<std::vector<int>>(&it->second)) {
                if (p->size() == 2) {
                    spatial_ = *p;
                }
            }
        } catch (...) {}
    }
    return mylib::result<void>::success();
}

std::string LayoutAdaptorOperator::type() const {
    return kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ
        ? "_layout_adaptor_image_to_seq"
        : "_layout_adaptor_seq_to_image";
}

LayoutKind LayoutAdaptorOperator::layout() const {
    // image→seq 输出 sequence；seq→image 输出 image
    return kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ
        ? LayoutKind::sequence
        : LayoutKind::image;
}

std::vector<LayoutKind> LayoutAdaptorOperator::accepted_input_layouts() const {
    // image→seq 接受 image 输入；seq→image 接受 sequence 输入
    return kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ
        ? std::vector<LayoutKind>{LayoutKind::image}
        : std::vector<LayoutKind>{LayoutKind::sequence};
}

mylib::result<Tensor> LayoutAdaptorOperator::forward(const Tensor& input) {
    if (kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ) {
        // 输入为图像布局：[B,C,H,W]（4D）或 [C,H,W]（3D，B=1）
        if (input.ndim() != 4 && input.ndim() != 3) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "LayoutAdaptorOperator::forward(image_to_seq): 输入须为 [B,C,H,W] 或 [C,H,W]");
        }
        const bool batchless = (input.ndim() == 3);
        const size_t B = batchless ? 1 : input.dim(0);
        const size_t C = batchless ? input.dim(0) : input.dim(1);
        const int H = static_cast<int>(batchless ? input.dim(1) : input.dim(2));
        const int W = static_cast<int>(batchless ? input.dim(2) : input.dim(3));
        if (C == 0 || H <= 0 || W <= 0) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "LayoutAdaptorOperator::forward: 输入空间尺寸非法");
        }
        const size_t T = static_cast<size_t>(H) * static_cast<size_t>(W);

        // 缓存输入与形状（供反向使用）
        cached_input_ = input;
        cached_b_ = B;
        cached_c_ = C;
        cached_h_ = H;
        cached_w_ = W;
        cached_t_ = static_cast<int>(T);

        // image→seq：输出 [B, H*W, C]；out[b][h*W+w][c] = in[b*C*H*W + c*H*W + (h*W+w)]
        Tensor out = batchless
            ? Tensor({T, C})
            : Tensor({B, T, C});
        const float* in = input.data();
        float* o = out.data();
        for (size_t b = 0; b < B; ++b) {
            const size_t base_in = b * C * T;
            const size_t base_out = b * T * C;
            for (size_t t = 0; t < T; ++t) {
                for (size_t c = 0; c < C; ++c) {
                    // 输入 NCHW 索引：b*C*H*W + c*H*W + t
                    o[base_out + t * C + c] = in[base_in + c * T + t];
                }
            }
        }
        out.set_layout(LayoutKind::sequence);
        return mylib::result<Tensor>::success(std::move(out));
    }

    // seq→image：输入为序列布局 [B,T,C]（3D）或 [T,C]（2D，B=1）
    if (input.ndim() != 3 && input.ndim() != 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptorOperator::forward(seq_to_image): 输入须为 [B,T,C] 或 [T,C]");
    }
    const bool batchless = (input.ndim() == 2);
    const size_t B = batchless ? 1 : input.dim(0);
    const size_t T = batchless ? input.dim(0) : input.dim(1);
    const size_t C = batchless ? input.dim(1) : input.dim(2);
    if (C == 0 || T == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptorOperator::forward: 输入序列尺寸非法");
    }
    // 缓存输入与形状
    cached_input_ = input;
    cached_b_ = B;
    cached_c_ = C;
    cached_h_ = 0;
    cached_w_ = 0;
    cached_t_ = static_cast<int>(T);

    // 需知 H、W（目标空间尺寸），且 H*W == T
    if (spatial_.size() != 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptorOperator::forward: 缺少目标空间尺寸 spatial（无法确定 H*W）");
    }
    const int th = spatial_[0];
    const int tw = spatial_[1];
    if (th <= 0 || tw <= 0 || static_cast<size_t>(th * tw) != T) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptorOperator::forward: spatial 与序列长 T=H*W 不匹配");
    }

    // 输出 [B, C, H, W]；out[b*C*H*W + c*H*W + h*W+w] = in[b*T*C + (h*W+w)*C + c]
    Tensor out = batchless
        ? Tensor({C, static_cast<size_t>(th), static_cast<size_t>(tw)})
        : Tensor({B, C, static_cast<size_t>(th), static_cast<size_t>(tw)});
    const float* in = input.data();
    float* o = out.data();
    for (size_t b = 0; b < B; ++b) {
        const size_t base_in = b * T * C;
        const size_t base_out = b * C * T;
        for (size_t t = 0; t < T; ++t) {
            for (size_t c = 0; c < C; ++c) {
                o[base_out + c * T + t] = in[base_in + t * C + c];
            }
        }
    }
    out.set_layout(LayoutKind::image);
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> LayoutAdaptorOperator::backward(const Tensor& grad_output) {
    // 越界防护：缺少前向缓存无法反向
    if (cached_input_.size() == 0 || cached_c_ == 0 || cached_t_ <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable,
            "LayoutAdaptorOperator::backward: 缺少前向缓存");
    }
    const size_t B = cached_b_;
    const size_t C = cached_c_;
    const size_t T = static_cast<size_t>(cached_t_);

    if (kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ) {
        // 输入侧为图像 [B,C,H,W]（batchless 时 [C,H,W]）
        const bool batchless = (cached_input_.ndim() == 3);
        Tensor dx = batchless
            ? Tensor({C, static_cast<size_t>(cached_h_), static_cast<size_t>(cached_w_)})
            : Tensor({B, C, static_cast<size_t>(cached_h_), static_cast<size_t>(cached_w_)});
        const float* g = grad_output.data();
        float* o = dx.data();
        for (size_t b = 0; b < B; ++b) {
            const size_t base_g = b * T * C;
            const size_t base_o = b * C * T;
            for (size_t t = 0; t < T; ++t) {
                for (size_t c = 0; c < C; ++c) {
                    // dIn[b*C*H*W + c*H*W + t] = dGrad[b*T*C + t*C + c]（互为置换）
                    o[base_o + c * T + t] += g[base_g + t * C + c];
                }
            }
        }
        dx.set_layout(LayoutKind::image);
        return mylib::result<Tensor>::success(std::move(dx));
    }

    // seq→image 反向：输入侧为序列 [B,T,C]（batchless 时 [T,C]）
    const bool batchless = (cached_input_.ndim() == 2);
    Tensor dx = batchless
        ? Tensor({T, C})
        : Tensor({B, T, C});
    const float* g = grad_output.data();
    float* o = dx.data();
    for (size_t b = 0; b < B; ++b) {
        const size_t base_g = b * C * T;
        const size_t base_o = b * T * C;
        for (size_t t = 0; t < T; ++t) {
            for (size_t c = 0; c < C; ++c) {
                o[base_o + t * C + c] += g[base_g + c * T + t];
            }
        }
    }
    dx.set_layout(LayoutKind::sequence);
    return mylib::result<Tensor>::success(std::move(dx));
}

// ==============================================================================
// GPU 设备感知入口：使用 layout adaptor shader 保持 GPU 零传输
// ==============================================================================

mylib::result<gpu::ComputeOutput>
LayoutAdaptorOperator::forward_device(const gpu::ComputeInput& in) {
    auto& ctx = compute::compute_context::instance();

    // 无 GPU 输入或 GPU 不可用 → 回退 CPU
    if (!in.has_gpu() || !ctx.available()) {
        if (!in.has_cpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, "layout_adaptor forward_device: 无输入数据");
        }
        auto r = forward(in.cpu);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), in.layout));
    }

    // P2：fp16 存储走 packed 变体（pick_shader 按输入 dtype 选 glsl/hlsl/fp16 四变体），
    // 不再拒绝回退 CPU——混合精度轨下 layout 节点保持 GPU 驻留。

    // 从 GPU 输入获取形状
    const auto& gpu_in = in.gpu;
    if (!gpu_in.has_shape() || gpu_in.shape().empty()) {
        // 无形状信息 → 回退 CPU
        if (!in.has_cpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, "layout_adaptor forward_device: 缺少形状信息");
        }
        auto r = forward(in.cpu);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), in.layout));
    }

    const auto& shape = gpu_in.shape();
    auto* disp = ctx.dispatcher();
    const bool is_dx12 = (ctx.backend() == rhi::backend_type::directx12);

    if (kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ) {
        // image→seq: [B,C,H,W] → [B, H*W, C]
        if (shape.size() != 4) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, "layout_adaptor GPU: image→seq 需要 4D 输入");
        }
        int B = static_cast<int>(shape[0]);
        int C = static_cast<int>(shape[1]);
        int H = static_cast<int>(shape[2]);
        int W = static_cast<int>(shape[3]);
        int T = H * W;
        uint32_t total_elems = static_cast<uint32_t>(B * T * C);

        // 分配输出：存储随输入 dtype（fp16 轨自洽；OFF 轨恒 fp32 零变化）
        gpu::GpuTensor gpu_out;
        if (!ctx.allocate_gpu_tensor(gpu_out, total_elems, LayoutKind::sequence,
                                     gpu_in.dtype())) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::internal_error, "layout_adaptor GPU: 输出分配失败");
        }

        // 设置 shader：基名按方向、dtype 轴=输入 dtype（对齐 silu/channel_slice 模式）
        rhi::compute_shader_config cfg;
        {
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_layout_image_to_seq_glsl,
                gpu::shaders::k_layout_image_to_seq_fp16_glsl,
                gpu::shaders::k_layout_image_to_seq_hlsl,
                gpu::shaders::k_layout_image_to_seq_fp16_hlsl,
                "layout_image_to_seq", is_dx12, gpu_in.dtype());
            cfg.shader_source = pick.source;
            cfg.name = pick.name;
        }
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.push_constants = {
            static_cast<uint32_t>(B), static_cast<uint32_t>(C),
            static_cast<uint32_t>(H), static_cast<uint32_t>(W),
            total_elems
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };

        if (!disp->set_shader(cfg)) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::internal_error, "layout_adaptor GPU: 设置着色器失败");
        }
        if (!disp->create_and_bind_descriptor_set(bindings)) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::internal_error, "layout_adaptor GPU: 创建描述符集失败");
        }

        disp->bind_buffer(0,
            &const_cast<std::shared_ptr<rhi::buffer>&>(gpu_in.buffer()),
            rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &gpu_out.buffer(), rhi::descriptor_type::storage_buffer);

        auto dr = disp->dispatch_global(total_elems, 1, 1);
        if (!dr.success) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::internal_error,
                "layout_adaptor GPU: dispatch 失败: " + dr.error_message);
        }

        // 缓存形状供 backward 使用
        cached_b_ = B;
        cached_c_ = C;
        cached_h_ = H;
        cached_w_ = W;
        cached_t_ = T;
        // 占位 shape 缓存（R-Q P1-1）：GPU 前向成功后若反向失败回退 CPU backward，
        // 其守卫（:172）要求 cached_input_ 非空、batchless 判定只读 ndim —— 不读数据。
        // GPU 前向仅处理批式 4D ⇒ 占位 4D（ndim=4）使 batchless=false；用最小同秩
        // 张量（size=1）避免整型尺寸零填充的内存/耗时开销。
        cached_input_ = Tensor({1, 1, 1, 1});

        gpu_out.set_shape({static_cast<size_t>(B), static_cast<size_t>(T), static_cast<size_t>(C)});
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(std::move(gpu_out), LayoutKind::sequence));
    }

    // seq→image: [B, T, C] → [B, C, H, W]
    if (shape.size() != 3) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "layout_adaptor GPU: seq→image 需要 3D 输入");
    }
    int B = static_cast<int>(shape[0]);
    int T = static_cast<int>(shape[1]);
    int C = static_cast<int>(shape[2]);

    // 需要 H、W
    if (spatial_.size() != 2) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "layout_adaptor GPU: seq→image 缺少 spatial 尺寸");
    }
    int H = spatial_[0];
    int W = spatial_[1];
    if (H <= 0 || W <= 0 || H * W != T) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "layout_adaptor GPU: spatial 与序列长不匹配");
    }

    uint32_t total_elems = static_cast<uint32_t>(B * C * H * W);

    // 分配输出：存储随输入 dtype（P2，同 image→seq）
    gpu::GpuTensor gpu_out;
    if (!ctx.allocate_gpu_tensor(gpu_out, total_elems, LayoutKind::image,
                                 gpu_in.dtype())) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "layout_adaptor GPU: 输出分配失败");
    }

    // 设置 shader：基名按方向、dtype 轴=输入 dtype
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_layout_seq_to_image_glsl,
            gpu::shaders::k_layout_seq_to_image_fp16_glsl,
            gpu::shaders::k_layout_seq_to_image_hlsl,
            gpu::shaders::k_layout_seq_to_image_fp16_hlsl,
            "layout_seq_to_image", is_dx12, gpu_in.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(B), static_cast<uint32_t>(C),
        static_cast<uint32_t>(H), static_cast<uint32_t>(W),
        total_elems
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };

    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "layout_adaptor GPU: 设置着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "layout_adaptor GPU: 创建描述符集失败");
    }

    disp->bind_buffer(0,
        &const_cast<std::shared_ptr<rhi::buffer>&>(gpu_in.buffer()),
        rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(total_elems, 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "layout_adaptor GPU: dispatch 失败: " + dr.error_message);
    }

    // 缓存形状
    cached_b_ = B;
    cached_c_ = C;
    cached_h_ = H;
    cached_w_ = W;
    cached_t_ = T;
    // 占位 shape 缓存（R-Q P1-1）：同上——CPU backward seq→image 分支（:204）
    // batchless 判定只读 ndim；GPU 前向仅处理批式 3D ⇒ 占位 3D（ndim=3）⇒ batchless=false。
    cached_input_ = Tensor({1, 1, 1});

    gpu_out.set_shape({static_cast<size_t>(B), static_cast<size_t>(C),
                       static_cast<size_t>(H), static_cast<size_t>(W)});
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::gpu_result(std::move(gpu_out), LayoutKind::image));
}

// ==============================================================================
// GPU 常驻反向：复用对向 layout shader（零新 shader），dX 不出 GPU
// ==============================================================================
//
// 关键洞察：两个方向互为精确逆置换 ⇒ 反向直接复用对向前向 shader：
//   IMAGE_TO_SEQ 反向（grad[B,T,C]→dx[B,C,H,W]）= k_layout_seq_to_image 语义
//   SEQ_TO_IMAGE 反向（grad[B,C,H,W]→dx[B,T,C]）= k_layout_image_to_seq 语义
//
// 等价性论证（对齐 CPU backward :181-220）：
//   CPU IMAGE_TO_SEQ backward：o[b*C*T + c*T + t] += g[b*T*C + t*C + c]
//   —— 因置换无重复映射（每 (b,c,t) 恰一个原像），+= 等价 =；
//   k_layout_seq_to_image 的 out[b,c,h,w]=in[b,t,c]（t=h*W+w）与之逐 token 对应
//   （T=H*W）。SEQ_TO_IMAGE 同理对偶。
//
// 反向不依赖 gpu_input_cache_（forward_device 不走 run_gpu_forward ⇒ 该缓存恒空），
// 只依赖前向标量缓存 cached_b_/c_/h_/w_/t_ 与占位 cached_input_（forward_device
// 两成功分支写入；R-Q P1-1 已修——占位 shape 使 GPU 前向后回退 CPU backward 不再
// 因「cached_input_ 为空」hard-fail）。无参数无 pending；不覆写 sync。
mylib::result<gpu::GpuTensor> LayoutAdaptorOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();

    // 守卫 1：GPU 上下文不可用
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "LayoutAdaptor backward GPU: GPU 上下文不可用");
    }

    // 守卫 2：无有效 GPU 缓冲或空元素（对齐 silu/channel_slice 同款契约校验）
    const size_t n = grad_output.element_count();
    if (!grad_output.has_gpu_buffer() || n == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptor backward GPU: grad_output 无有效 GPU 缓冲");
    }

    // 守卫 3：缺少前向标量缓存（对齐 CPU backward :172-175）
    if (cached_c_ == 0 || cached_t_ <= 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "LayoutAdaptor backward GPU: 缺少前向缓存");
    }

    // P2：fp16 存储梯度不再拒绝——pick_shader 按 grad dtype 选 packed 变体
    //（复用对向 shader，name 同前向基名；对齐 forward_device 已删守卫）。

    const size_t B = cached_b_;
    const size_t C = cached_c_;
    const size_t H = static_cast<size_t>(cached_h_);
    const size_t W = static_cast<size_t>(cached_w_);
    const size_t T = static_cast<size_t>(cached_t_);

    // 守卫 4b：空间尺寸（CPU 前向 seq→image 不写 cached_h_/w_（:133-134 恒 0）；
    // 该情形 cached_input_ 必在（CPU 前向产物）⇒ 拒绝后回退 CPU 必然正确）
    if (cached_h_ <= 0 || cached_w_ <= 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "LayoutAdaptor backward GPU: 缺少空间尺寸缓存，回退 CPU");
    }

    // 守卫 5：元素数校验（B*T*C = B*C*H*W，两方向同一校验式）
    if (n != B * T * C) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptor backward GPU: 梯度元素数与前向缓存不一致");
    }

    // 守卫 6：形状秩校验——按 kind_ 定反向梯度应有的布局秩
    //   IMAGE_TO_SEQ 反向 grad 应为 3D [B,T,C]；SEQ_TO_IMAGE 反向 grad 应为 4D [B,C,H,W]
    if (!grad_output.has_shape()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptor backward GPU: grad_output 缺形状信息");
    }
    const size_t expect_rank = (kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ) ? 3u : 4u;
    if (grad_output.shape().size() != expect_rank) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptor backward GPU: grad_output 形状秩与方向不匹配");
    }

    auto* disp = ctx.dispatcher();
    const bool is_dx12 = (ctx.backend() == rhi::backend_type::directx12);

    if (kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ) {
        // ── IMAGE_TO_SEQ 反向：grad[B,T,C] → dx[B,C,H,W]，复用 k_layout_seq_to_image ──
        const uint32_t total = static_cast<uint32_t>(B * C * H * W);

        // 分配输出：存储随梯度 dtype（P2，与前向对称）
        gpu::GpuTensor gpu_dx;
        if (!ctx.allocate_gpu_tensor(gpu_dx, total, LayoutKind::image,
                                     grad_output.dtype())) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "LayoutAdaptor backward GPU: 输出分配失败");
        }

        rhi::compute_shader_config cfg;
        {
            // 对向复用：name 同前向 SEQ_TO_IMAGE 基名，与 fp32 反向同款共管线缓存；
            // dtype 轴=梯度存储（fp16 轨选 packed 变体）
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_layout_seq_to_image_glsl,
                gpu::shaders::k_layout_seq_to_image_fp16_glsl,
                gpu::shaders::k_layout_seq_to_image_hlsl,
                gpu::shaders::k_layout_seq_to_image_fp16_hlsl,
                "layout_seq_to_image", is_dx12, grad_output.dtype());
            cfg.shader_source = pick.source;
            cfg.name = pick.name;
        }
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.push_constants = {
            static_cast<uint32_t>(B), static_cast<uint32_t>(C),
            static_cast<uint32_t>(H), static_cast<uint32_t>(W),
            total
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "LayoutAdaptor backward GPU: 设置着色器失败");
        }
        // binding[0]=grad（作 shader src）、[1]=新分配 dx
        disp->bind_buffer(0,
            &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
            rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

        auto dr = disp->dispatch_global(total, 1, 1);
        if (!dr.success) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error,
                "LayoutAdaptor backward GPU: dispatch 失败: " + dr.error_message);
        }

        gpu_dx.set_layout(LayoutKind::image);
        gpu_dx.set_shape({B, C, H, W});
        return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
    }

    // ── SEQ_TO_IMAGE 反向：grad[B,C,H,W] → dx[B,T,C]，复用 k_layout_image_to_seq ──
    const uint32_t total = static_cast<uint32_t>(B * T * C);

    // 分配输出：存储随梯度 dtype（P2，与前向对称）
    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, total, LayoutKind::sequence,
                                 grad_output.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "LayoutAdaptor backward GPU: 输出分配失败");
    }

    rhi::compute_shader_config cfg;
    {
        // 对向复用：name 同前向 IMAGE_TO_SEQ 基名；dtype 轴=梯度存储
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_layout_image_to_seq_glsl,
            gpu::shaders::k_layout_image_to_seq_fp16_glsl,
            gpu::shaders::k_layout_image_to_seq_hlsl,
            gpu::shaders::k_layout_image_to_seq_fp16_hlsl,
            "layout_image_to_seq", is_dx12, grad_output.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(B), static_cast<uint32_t>(C),
        static_cast<uint32_t>(H), static_cast<uint32_t>(W),
        total
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "LayoutAdaptor backward GPU: 设置着色器失败");
    }
    // binding[0]=grad（作 shader src）、[1]=新分配 dx
    disp->bind_buffer(0,
        &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
        rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(total, 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "LayoutAdaptor backward GPU: dispatch 失败: " + dr.error_message);
    }

    gpu_dx.set_layout(LayoutKind::sequence);
    gpu_dx.set_shape({B, T, C});
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

} // namespace AI::neural_network::operators