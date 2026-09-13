// pooling_operator.cpp - 池化算子实现
// 实现 MaxPoolOperator / AvgPoolOperator 的前向传播、反向传播和注册
//
// 实现说明：
// - 池化无训练参数，parameters() 返回空列表
// - 输入格式 [C, H, W]（NCHW 单样本），输出 [C, H_out, W_out]
// - H_out = (H + 2*padding - kernel_size) / stride + 1
// - MaxPool: forward 记录最大值的扁平索引，backward 按索引回传梯度
// - AvgPool: forward 逐窗口求均值，backward 梯度均匀分回窗口内每个位置
// - serialize/deserialize 仅序列化结构参数（kernel_size, stride, padding）
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/pooling_shader.h"

#include <algorithm>
#include <limits>
#include <sstream>
#include <nlohmann/json.hpp>

namespace AI::neural_network::operators {

namespace {

// 提取 image 布局输入的单图高/宽，兼容 [C,H,W] 与 [N,C,H,W]
// @return false：形状不合法（无法识别）
bool extract_spatial_shape(const Tensor& t, size_t& h_out, size_t& w_out) {
    if (t.ndim() == 4) {
        h_out = t.dim(2);
        w_out = t.dim(3);
        return true;
    }
    if (t.ndim() == 3) {
        h_out = t.dim(1);
        w_out = t.dim(2);
        return true;
    }
    return false;
}

// 通用 2x2 池化前向 GPU 核（mode：0=Max 1=Avg）
// 仅 kernel=2x2、stride=2、H/W 为偶数时触发；否则返回 failure 交由 forward_device 回退 CPU
mylib::result<gpu::GpuTensor> pool_forward_gpu_impl(
    const gpu::GpuTensor& input, size_t in_h, size_t in_w,
    uint32_t mode, const char* op_name) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    // 保守正确性约束（见任务 4/约束）：
    // 形状未记录或 H/W 非偶数 → 跳过 GPU 核，交给调用方回退 CPU
    if (in_h == 0 || in_w == 0 || (in_h % 2) != 0 || (in_w % 2) != 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            std::string(op_name) + ": 输入尺寸非偶数，GPU 核跳过（回退 CPU）");
    }

    size_t in_spatial = in_h * in_w;
    if (in_spatial == 0 || (input.element_count() % in_spatial) != 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "输入元素数与形状不匹配");
    }

    // 输出尺寸：out_c = B*C（按 image [B,C,H,W] 展平），out_h/out_w = in/2
    size_t out_c = input.element_count() / in_spatial;
    size_t out_h = in_h / 2;
    size_t out_w = in_w / 2;
    size_t out_elements = out_c * out_h * out_w;

    // 分配输出 GPU 缓冲（大图保护：分配失败静默回退）
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, out_elements, input.layout())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_pooling_2x2_hlsl
        : gpu::shaders::k_pooling_2x2_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = (mode == 0u) ? "max_pool_2x2" : "avg_pool_2x2";
    cfg.push_constants = {
        static_cast<uint32_t>(in_h),   // in_h：输入单图高
        static_cast<uint32_t>(in_w),   // in_w：输入单图宽
        static_cast<uint32_t>(out_c),  // out_c：B*C 通道总数
        static_cast<uint32_t>(mode)    // mode：0=Max 1=Avg
    };

    auto* disp = ctx.dispatcher();
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},   // 输入 x
        {1, rhi::descriptor_type::storage_buffer, 1, 0}    // 输出 y
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            std::string(op_name) + ": 设置池化着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            std::string(op_name) + ": 创建池化描述符集失败");
    }
    // 输入为 const 引用，仅绑定不修改；输出可写
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(out_elements), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            std::string(op_name) + ": GPU 调度失败: " + dr.error_message);
    }
    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// 通用 kernel size 池化前向 GPU 核
mylib::result<gpu::GpuTensor> pool_forward_general_gpu_impl(
    const gpu::GpuTensor& input, size_t in_h, size_t in_w,
    size_t out_h, size_t out_w, size_t kernel_size, size_t stride, size_t padding,
    uint32_t mode) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    size_t in_spatial = in_h * in_w;
    if (in_spatial == 0 || (input.element_count() % in_spatial) != 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "输入元素数与形状不匹配");
    }

    size_t bc = input.element_count() / in_spatial;
    size_t out_elements = bc * out_h * out_w;

    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, out_elements, input.layout())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_pooling_general_hlsl
        : gpu::shaders::k_pooling_general_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = (mode == 0u) ? "max_pool_general" : "avg_pool_general";
    cfg.push_constants = {
        static_cast<uint32_t>(in_h),
        static_cast<uint32_t>(in_w),
        static_cast<uint32_t>(bc),
        static_cast<uint32_t>(mode),
        static_cast<uint32_t>(kernel_size),
        static_cast<uint32_t>(stride),
        static_cast<uint32_t>(padding),
        static_cast<uint32_t>(out_h),
        static_cast<uint32_t>(out_w)
    };

    auto* disp = ctx.dispatcher();
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "设置通用池化着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "创建通用池化描述符集失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(out_elements), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "通用池化 GPU 调度失败: " + dr.error_message);
    }
    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// MaxPool backward GPU 核
mylib::result<Tensor> maxpool_backward_gpu_impl(
    const Tensor& grad_output, const gpu::GpuTensor& input_cache,
    const gpu::GpuTensor& forward_output_cache,
    size_t in_h, size_t in_w, size_t out_h, size_t out_w,
    size_t kernel_size, size_t stride, size_t padding) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    size_t bc = input_cache.element_count() / (in_h * in_w);
    size_t in_elements = input_cache.element_count();

    gpu::GpuTensor grad_input;
    if (!ctx.allocate_gpu_tensor(grad_input, in_elements, grad_output.layout())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    std::vector<float> zeros(in_elements, 0.0f);
    grad_input.set_host(zeros, grad_output.layout());
    if (!ctx.upload_to_gpu(grad_input)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    gpu::GpuTensor gpu_grad_out;
    if (!ctx.allocate_gpu_tensor(gpu_grad_out, grad_output.size(), grad_output.layout())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_grad_out.set_host(grad_output.values(), grad_output.layout());
    if (!ctx.upload_to_gpu(gpu_grad_out)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_maxpool_backward_hlsl
        : gpu::shaders::k_maxpool_backward_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "maxpool_backward";
    cfg.push_constants = {
        static_cast<uint32_t>(in_h),
        static_cast<uint32_t>(in_w),
        static_cast<uint32_t>(bc),
        static_cast<uint32_t>(kernel_size),
        static_cast<uint32_t>(stride),
        static_cast<uint32_t>(padding),
        static_cast<uint32_t>(out_h),
        static_cast<uint32_t>(out_w)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
        {3, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    disp->set_shader(cfg);
    disp->create_and_bind_descriptor_set(bindings);
    disp->bind_buffer(0, &gpu_grad_out.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(input_cache.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &const_cast<std::shared_ptr<rhi::buffer>&>(forward_output_cache.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(3, &grad_input.buffer(), rhi::descriptor_type::storage_buffer);

    size_t spatial_out = out_h * out_w;
    auto dr = disp->dispatch_global(static_cast<uint32_t>(bc * spatial_out), 1, 1);
    if (!dr.success) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "MaxPool backward GPU 调度失败");
    }

    ctx.download_from_gpu(grad_input);
    return mylib::result<Tensor>::success(
        Tensor({grad_output.dim(0), grad_output.dim(1), in_h, in_w}, grad_input.host_data()));
}

// AvgPool backward GPU 核
mylib::result<Tensor> avgpool_backward_gpu_impl(
    const Tensor& grad_output,
    size_t in_h, size_t in_w, size_t out_h, size_t out_w,
    size_t kernel_size, size_t stride, size_t padding) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    size_t bc = grad_output.size() / (out_h * out_w);
    size_t in_elements = bc * in_h * in_w;

    gpu::GpuTensor grad_input;
    if (!ctx.allocate_gpu_tensor(grad_input, in_elements, grad_output.layout())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    std::vector<float> zeros(in_elements, 0.0f);
    grad_input.set_host(zeros, grad_output.layout());
    if (!ctx.upload_to_gpu(grad_input)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    gpu::GpuTensor gpu_grad_out;
    if (!ctx.allocate_gpu_tensor(gpu_grad_out, grad_output.size(), grad_output.layout())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_grad_out.set_host(grad_output.values(), grad_output.layout());
    if (!ctx.upload_to_gpu(gpu_grad_out)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_avgpool_backward_hlsl
        : gpu::shaders::k_avgpool_backward_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "avgpool_backward";
    cfg.push_constants = {
        static_cast<uint32_t>(in_h),
        static_cast<uint32_t>(in_w),
        static_cast<uint32_t>(bc),
        static_cast<uint32_t>(kernel_size),
        static_cast<uint32_t>(stride),
        static_cast<uint32_t>(padding),
        static_cast<uint32_t>(out_h),
        static_cast<uint32_t>(out_w)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    disp->set_shader(cfg);
    disp->create_and_bind_descriptor_set(bindings);
    disp->bind_buffer(0, &gpu_grad_out.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &grad_input.buffer(), rhi::descriptor_type::storage_buffer);

    size_t spatial_out = out_h * out_w;
    auto dr = disp->dispatch_global(static_cast<uint32_t>(bc * spatial_out), 1, 1);
    if (!dr.success) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "AvgPool backward GPU 调度失败");
    }

    ctx.download_from_gpu(grad_input);
    return mylib::result<Tensor>::success(
        Tensor({grad_output.dim(0), grad_output.dim(1), in_h, in_w}, grad_input.host_data()));
}

} // namespace

// ==============================================================================
// MaxPoolOperator
// ==============================================================================

MaxPoolOperator::MaxPoolOperator()
    : kernel_size_(2), stride_(2), padding_(0) {}

MaxPoolOperator::MaxPoolOperator(size_t kernel_size, size_t stride, size_t padding)
    : kernel_size_(kernel_size),
      stride_(stride == 0 ? kernel_size : stride),
      padding_(padding) {}

const std::vector<Parameter*>& MaxPoolOperator::parameters() {
    return parameters_;
}

std::string MaxPoolOperator::type() const {
    return "max_pool2d";
}

mylib::result<Tensor> MaxPoolOperator::forward(const Tensor& input) {
    // 支持 [C, H, W] 和 [N, C, H, W]
    if (input.ndim() != 3 && input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "MaxPoolOperator::forward: 输入维度必须为 3 [C, H, W] 或 4 [N, C, H, W]");
    }

    const bool was_3d = (input.ndim() == 3);
    Tensor x_4d = was_3d ? input.unsqueeze(0) : input;

    cached_input_ = input;  // 缓存原始输入（保持原始维度）

    size_t N = x_4d.dim(0);
    size_t C = x_4d.dim(1);
    size_t H = x_4d.dim(2);
    size_t W = x_4d.dim(3);
    size_t k = kernel_size_;
    size_t s = stride_;
    size_t p = padding_;

    // 计算输出尺寸
    int out_h = static_cast<int>((H + 2 * p - k) / s + 1);
    int out_w = static_cast<int>((W + 2 * p - k) / s + 1);
    out_h_ = out_h;
    out_w_ = out_w;

    if (out_h <= 0 || out_w <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "MaxPoolOperator::forward: 输出尺寸无效（输入太小或参数不匹配）");
    }

    Tensor output({N, C, static_cast<size_t>(out_h), static_cast<size_t>(out_w)});

    // 预分配最大值索引缓存：N * C * out_h * out_w
    cached_max_indices_.resize(N * C * static_cast<size_t>(out_h) * static_cast<size_t>(out_w));

    const float* in_data = x_4d.data();
    float* out_data = output.data();

    for (size_t n = 0; n < N; ++n) {
        for (size_t c = 0; c < C; ++c) {
            for (int oh = 0; oh < out_h; ++oh) {
                for (int ow = 0; ow < out_w; ++ow) {
                    int h_start = static_cast<int>(oh * s) - static_cast<int>(p);
                    int w_start = static_cast<int>(ow * s) - static_cast<int>(p);

                    float max_val = -std::numeric_limits<float>::max();
                    size_t max_idx = SIZE_MAX;

                    for (size_t kh = 0; kh < k; ++kh) {
                        for (size_t kw = 0; kw < k; ++kw) {
                            int ih = h_start + static_cast<int>(kh);
                            int iw = w_start + static_cast<int>(kw);

                            if (ih < 0 || ih >= static_cast<int>(H) ||
                                iw < 0 || iw >= static_cast<int>(W)) {
                                continue;
                            }

                            size_t flat_idx = (n * C + c) * H * W
                                            + static_cast<size_t>(ih) * W
                                            + static_cast<size_t>(iw);
                            float val = in_data[flat_idx];
                            if (val > max_val) {
                                max_val = val;
                                max_idx = flat_idx;
                            }
                        }
                    }

                    if (max_idx == SIZE_MAX) {
                        max_val = 0.0f;
                    }

                    size_t out_idx = (n * C + c) * static_cast<size_t>(out_h) * static_cast<size_t>(out_w)
                                   + static_cast<size_t>(oh) * static_cast<size_t>(out_w)
                                   + static_cast<size_t>(ow);
                    out_data[out_idx] = max_val;
                    cached_max_indices_[out_idx] = max_idx;
                }
            }
        }
    }

    if (was_3d) {
        return mylib::result<Tensor>::success(output.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(output));
}

mylib::result<Tensor> MaxPoolOperator::backward(const Tensor& grad_output) {
    if (cached_input_.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "MaxPoolOperator::backward: 未执行前向传播或缓存已失效");
    }

    // 统一为 4D 处理
    const bool was_3d = (cached_input_.ndim() == 3);
    Tensor g_4d = was_3d ? grad_output.unsqueeze(0) : grad_output;

    size_t N = g_4d.dim(0);
    size_t C = g_4d.dim(1);
    size_t out_h = static_cast<size_t>(out_h_);
    size_t out_w = static_cast<size_t>(out_w_);

    // 使用 cached_input_ 的 4D 形状信息
    size_t H = was_3d ? cached_input_.dim(1) : cached_input_.dim(2);
    size_t W = was_3d ? cached_input_.dim(2) : cached_input_.dim(3);

    Tensor grad_input({N, C, H, W});

    const float* grad_out_data = g_4d.data();
    float* grad_in_data = grad_input.data();

    for (size_t n = 0; n < N; ++n) {
        for (size_t c = 0; c < C; ++c) {
            for (size_t oh = 0; oh < out_h; ++oh) {
                for (size_t ow = 0; ow < out_w; ++ow) {
                    size_t out_idx = (n * C + c) * out_h * out_w + oh * out_w + ow;
                    size_t in_idx = cached_max_indices_[out_idx];

                    if (in_idx == SIZE_MAX) continue;

                    grad_in_data[in_idx] += grad_out_data[out_idx];
                }
            }
        }
    }

    if (was_3d) {
        return mylib::result<Tensor>::success(grad_input.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(grad_input));
}

mylib::result<std::string> MaxPoolOperator::serialize() const {
    nlohmann::json j;
    j["kernel_size"] = kernel_size_;
    j["stride"] = stride_;
    j["padding"] = padding_;
    return mylib::result<std::string>::success(j.dump());
}

mylib::result<void> MaxPoolOperator::deserialize(const std::string& data) {
    try {
        auto j = nlohmann::json::parse(data);
        if (j.contains("kernel_size")) kernel_size_ = j["kernel_size"].get<size_t>();
        if (j.contains("stride")) stride_ = j["stride"].get<size_t>();
        if (j.contains("padding")) padding_ = j["padding"].get<size_t>();
    } catch (const nlohmann::json::exception&) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error,
            "MaxPoolOperator::deserialize: JSON 解析失败");
    }
    return mylib::result<void>::success();
}

// ── MaxPool GPU 前向快路径（仿激活算子样板）──
// 结构上仅当 kernel=2x2、stride=2、无 padding 时才声明支持 GPU 核
bool MaxPoolOperator::gpu_kernel_supported() const {
    return kernel_size_ == 2 && stride_ == 2 && padding_ == 0;
}

// GPU 核：2x2 Max 池化，输入已上传至 GPU 缓冲，输出保持在 GPU
mylib::result<gpu::GpuTensor> MaxPoolOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    return pool_forward_gpu_impl(input, gpu_in_h_, gpu_in_w_, 0u, "MaxPool");
}

// 设备感知入口：优先 GPU 最少传输；GPU 不可用/形状不符/调度失败回退 CPU
mylib::result<gpu::ComputeOutput> MaxPoolOperator::forward_device(
    const gpu::ComputeInput& in) {
    // 记录输入单图 H/W（GpuTensor 仅持元素数，需据此推算 out_h/out_w）
    if (in.has_cpu()) {
        size_t h = 0, w = 0;
        if (extract_spatial_shape(in.cpu, h, w)) {
            gpu_in_h_ = h;
            gpu_in_w_ = w;
        }
    } else if (gpu_input_cache_.has_gpu_buffer() && gpu_input_cache_.shape().size() >= 4) {
        // GPU-only 链：从缓存形状恢复 H/W
        gpu_in_h_ = gpu_input_cache_.shape()[2];
        gpu_in_w_ = gpu_input_cache_.shape()[3];
    }
    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }
    // CPU 回退：需 CPU 输入
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "MaxPool GPU 回退缺少 CPU 输入");
    }
    auto r = forward(in.cpu);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

// MaxPool backward GPU 核
mylib::result<Tensor> MaxPoolOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_inf, "<MaxPool> [DIAG] entering backward_gpu_impl");
    return maxpool_backward_gpu_impl(
        grad_output, gpu_input_cache_, gpu_output_cache_,
        gpu_in_h_, gpu_in_w_,
        static_cast<size_t>(out_h_), static_cast<size_t>(out_w_),
        kernel_size_, stride_, padding_);
}

// MaxPool lazy 下载 GPU 输入缓存到 CPU 反向缓存
bool MaxPoolOperator::sync_cpu_backward_cache_from_gpu() {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || !gpu_input_cache_.has_gpu_buffer()) return true;
    if (cached_input_.size() > 0) return true;  // 已有 CPU 缓存
    ctx.download_from_gpu(const_cast<gpu::GpuTensor&>(gpu_input_cache_));
    cached_input_ = Tensor(
        {gpu_input_cache_.shape()[0], gpu_input_cache_.shape()[1],
         gpu_input_cache_.shape()[2], gpu_input_cache_.shape()[3]},
        gpu_input_cache_.host_data());
    return true;
}

// ==============================================================================
// AvgPoolOperator
// ==============================================================================

AvgPoolOperator::AvgPoolOperator()
    : kernel_size_(2), stride_(2), padding_(0) {}

AvgPoolOperator::AvgPoolOperator(size_t kernel_size, size_t stride, size_t padding)
    : kernel_size_(kernel_size),
      stride_(stride == 0 ? kernel_size : stride),
      padding_(padding) {}

const std::vector<Parameter*>& AvgPoolOperator::parameters() {
    return parameters_;
}

std::string AvgPoolOperator::type() const {
    return "avg_pool2d";
}

mylib::result<Tensor> AvgPoolOperator::forward(const Tensor& input) {
    // 支持 [C, H, W] 和 [N, C, H, W]
    if (input.ndim() != 3 && input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "AvgPoolOperator::forward: 输入维度必须为 3 [C, H, W] 或 4 [N, C, H, W]");
    }

    const bool was_3d = (input.ndim() == 3);
    Tensor x_4d = was_3d ? input.unsqueeze(0) : input;

    cached_input_ = input;  // 缓存原始输入（保持原始维度）

    size_t N = x_4d.dim(0);
    size_t C = x_4d.dim(1);
    size_t H = x_4d.dim(2);
    size_t W = x_4d.dim(3);
    size_t k = kernel_size_;
    size_t s = stride_;
    size_t p = padding_;

    // 计算输出尺寸
    int out_h = static_cast<int>((H + 2 * p - k) / s + 1);
    int out_w = static_cast<int>((W + 2 * p - k) / s + 1);
    out_h_ = out_h;
    out_w_ = out_w;

    if (out_h <= 0 || out_w <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "AvgPoolOperator::forward: 输出尺寸无效（输入太小或参数不匹配）");
    }

    Tensor output({N, C, static_cast<size_t>(out_h), static_cast<size_t>(out_w)});

    const float* in_data = x_4d.data();
    float* out_data = output.data();

    for (size_t n = 0; n < N; ++n) {
        for (size_t c = 0; c < C; ++c) {
            for (int oh = 0; oh < out_h; ++oh) {
                for (int ow = 0; ow < out_w; ++ow) {
                    int h_start = static_cast<int>(oh * s) - static_cast<int>(p);
                    int w_start = static_cast<int>(ow * s) - static_cast<int>(p);

                    float sum = 0.0f;
                    int count = 0;

                    for (size_t kh = 0; kh < k; ++kh) {
                        for (size_t kw = 0; kw < k; ++kw) {
                            int ih = h_start + static_cast<int>(kh);
                            int iw = w_start + static_cast<int>(kw);

                            if (ih < 0 || ih >= static_cast<int>(H) ||
                                iw < 0 || iw >= static_cast<int>(W)) {
                                continue;
                            }

                            size_t flat_idx = (n * C + c) * H * W
                                            + static_cast<size_t>(ih) * W
                                            + static_cast<size_t>(iw);
                            sum += in_data[flat_idx];
                            count++;
                        }
                    }

                    size_t out_idx = (n * C + c) * static_cast<size_t>(out_h) * static_cast<size_t>(out_w)
                                   + static_cast<size_t>(oh) * static_cast<size_t>(out_w)
                                   + static_cast<size_t>(ow);
                    out_data[out_idx] = (count > 0) ? (sum / static_cast<float>(count)) : 0.0f;
                }
            }
        }
    }

    if (was_3d) {
        return mylib::result<Tensor>::success(output.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(output));
}

mylib::result<Tensor> AvgPoolOperator::backward(const Tensor& grad_output) {
    if (cached_input_.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "AvgPoolOperator::backward: 未执行前向传播或缓存已失效");
    }

    // 统一为 4D 处理
    const bool was_3d = (cached_input_.ndim() == 3);
    Tensor g_4d = was_3d ? grad_output.unsqueeze(0) : grad_output;

    size_t N = g_4d.dim(0);
    size_t C = g_4d.dim(1);

    size_t H = was_3d ? cached_input_.dim(1) : cached_input_.dim(2);
    size_t W = was_3d ? cached_input_.dim(2) : cached_input_.dim(3);
    size_t k = kernel_size_;
    size_t s = stride_;
    size_t p = padding_;
    size_t out_h = static_cast<size_t>(out_h_);
    size_t out_w = static_cast<size_t>(out_w_);

    Tensor grad_input({N, C, H, W});

    const float* grad_out_data = g_4d.data();
    float* grad_in_data = grad_input.data();

    for (size_t n = 0; n < N; ++n) {
        for (size_t c = 0; c < C; ++c) {
            for (size_t oh = 0; oh < out_h; ++oh) {
                for (size_t ow = 0; ow < out_w; ++ow) {
                    int h_start = static_cast<int>(oh * s) - static_cast<int>(p);
                    int w_start = static_cast<int>(ow * s) - static_cast<int>(p);

                    // 统计该窗口内有效元素个数
                    int count = 0;
                    for (size_t kh = 0; kh < k; ++kh) {
                        for (size_t kw = 0; kw < k; ++kw) {
                            int ih = h_start + static_cast<int>(kh);
                            int iw = w_start + static_cast<int>(kw);
                            if (ih >= 0 && ih < static_cast<int>(H) &&
                                iw >= 0 && iw < static_cast<int>(W)) {
                                count++;
                            }
                        }
                    }

                    if (count == 0) continue;

                    float grad_val = grad_out_data[(n * C + c) * out_h * out_w + oh * out_w + ow];
                    float share = grad_val / static_cast<float>(count);

                    // 将梯度均匀分回窗口内的每个有效位置
                    for (size_t kh = 0; kh < k; ++kh) {
                        for (size_t kw = 0; kw < k; ++kw) {
                            int ih = h_start + static_cast<int>(kh);
                            int iw = w_start + static_cast<int>(kw);
                            if (ih >= 0 && ih < static_cast<int>(H) &&
                                iw >= 0 && iw < static_cast<int>(W)) {
                                size_t flat_idx = (n * C + c) * H * W
                                                + static_cast<size_t>(ih) * W
                                                + static_cast<size_t>(iw);
                                grad_in_data[flat_idx] += share;
                            }
                        }
                    }
                }
            }
        }
    }

    if (was_3d) {
        return mylib::result<Tensor>::success(grad_input.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(grad_input));
}

mylib::result<std::string> AvgPoolOperator::serialize() const {
    nlohmann::json j;
    j["kernel_size"] = kernel_size_;
    j["stride"] = stride_;
    j["padding"] = padding_;
    return mylib::result<std::string>::success(j.dump());
}

mylib::result<void> AvgPoolOperator::deserialize(const std::string& data) {
    try {
        auto j = nlohmann::json::parse(data);
        if (j.contains("kernel_size")) kernel_size_ = j["kernel_size"].get<size_t>();
        if (j.contains("stride")) stride_ = j["stride"].get<size_t>();
        if (j.contains("padding")) padding_ = j["padding"].get<size_t>();
    } catch (const nlohmann::json::exception&) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error,
            "AvgPoolOperator::deserialize: JSON 解析失败");
    }
    return mylib::result<void>::success();
}

// ── AvgPool GPU 快路径 ──
bool AvgPoolOperator::gpu_kernel_supported() const {
    return true;  // 通用 kernel 支持任意 kernel_size
}

// GPU 核：优先 2x2 快路径，其他尺寸走通用 kernel
mylib::result<gpu::GpuTensor> AvgPoolOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    if (kernel_size_ == 2 && stride_ == 2 && padding_ == 0) {
        return pool_forward_gpu_impl(input, gpu_in_h_, gpu_in_w_, 1u, "AvgPool");
    }
    return pool_forward_general_gpu_impl(input, gpu_in_h_, gpu_in_w_,
        static_cast<size_t>(out_h_), static_cast<size_t>(out_w_),
        kernel_size_, stride_, padding_, 1u);
}

// 设备感知入口：优先 GPU 最少传输；GPU 不可用/形状不符/调度失败回退 CPU
mylib::result<gpu::ComputeOutput> AvgPoolOperator::forward_device(
    const gpu::ComputeInput& in) {
    // 记录输入单图 H/W（GpuTensor 仅持元素数，需据此推算 out_h/out_w）
    if (in.has_cpu()) {
        size_t h = 0, w = 0;
        if (extract_spatial_shape(in.cpu, h, w)) {
            gpu_in_h_ = h;
            gpu_in_w_ = w;
        }
    } else if (gpu_input_cache_.has_gpu_buffer() && gpu_input_cache_.shape().size() >= 4) {
        gpu_in_h_ = gpu_input_cache_.shape()[2];
        gpu_in_w_ = gpu_input_cache_.shape()[3];
    }
    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }
    // CPU 回退：需 CPU 输入
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "AvgPool GPU 回退缺少 CPU 输入");
    }
    auto r = forward(in.cpu);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

// AvgPool backward GPU 核
mylib::result<Tensor> AvgPoolOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_inf, "<AvgPool> [DIAG] entering backward_gpu_impl");
    return avgpool_backward_gpu_impl(
        grad_output, gpu_in_h_, gpu_in_w_,
        static_cast<size_t>(out_h_), static_cast<size_t>(out_w_),
        kernel_size_, stride_, padding_);
}

// AvgPool lazy 下载 GPU 输入缓存到 CPU 反向缓存
bool AvgPoolOperator::sync_cpu_backward_cache_from_gpu() {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || !gpu_input_cache_.has_gpu_buffer()) return true;
    if (cached_input_.size() > 0) return true;
    ctx.download_from_gpu(const_cast<gpu::GpuTensor&>(gpu_input_cache_));
    cached_input_ = Tensor(
        {gpu_input_cache_.shape()[0], gpu_input_cache_.shape()[1],
         gpu_input_cache_.shape()[2], gpu_input_cache_.shape()[3]},
        gpu_input_cache_.host_data());
    return true;
}

} // namespace AI::neural_network::operators
