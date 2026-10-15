// upsample_operator.cpp - 上采样算子实现
// 实现 UpsampleOperator 的前向传播、反向传播、GPU 快路径和注册
//
// 实现说明：
// - 上采样无训练参数，parameters() 返回空列表
// - 输入格式 [C,H,W] 或 [N,C,H,W]，输出对应放大 shape
// - nearest 模式：每个输入像素复制 scale_factor x scale_factor 块
// - backward nearest：将 scale_factor x scale_factor 块的梯度求和还原
// - serialize/deserialize 仅序列化结构参数（scale_factor, mode）
// - GPU（N1）：nearest 前向/反向核；非 nearest 或几何未知响亮回退 CPU
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/upsample_shader.h"
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"
// 静默回退可见化（spec S7）：回退台账
#include "AI/neural_network/compute/gpu_path_telemetry.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <string>

namespace AI::neural_network::operators {

namespace {

// 提取 image 布局输入的单图高/宽，兼容 [C,H,W] 与 [N,C,H,W]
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

// 提取 GPU 张量携带形状的单图高/宽（GPU→GPU 链唯一可靠供源）
bool extract_spatial_shape(const gpu::GpuTensor& g, size_t& h_out, size_t& w_out) {
    if (!g.has_shape()) return false;
    const std::vector<size_t>& s = g.shape();
    if (s.size() == 4) {
        h_out = s[2];
        w_out = s[3];
        return true;
    }
    if (s.size() == 3) {
        h_out = s[1];
        w_out = s[2];
        return true;
    }
    return false;
}

// nearest 上采样 GPU 核公共准备：校验几何并算 out_c / out_elements
// @return false：几何未知、非法或与元素数不自洽（调用方回退 CPU）
bool prepare_upsample_geometry(const gpu::GpuTensor& input, int scale_factor,
                               size_t in_h, size_t in_w,
                               size_t& out_c, size_t& out_elements) {
    if (scale_factor <= 0 || in_h == 0 || in_w == 0) return false;
    const size_t spatial = in_h * in_w;
    if (spatial == 0 || (input.element_count() % spatial) != 0) return false;
    out_c = input.element_count() / spatial;
    const size_t sf = static_cast<size_t>(scale_factor);
    out_elements = out_c * (in_h * sf) * (in_w * sf);
    return out_elements > 0;
}

// 由输入 shape 推导上采样输出 shape（rank-3 / rank-4 各自放大 H/W 维）
std::vector<size_t> derive_out_shape(const std::vector<size_t>& in_shape, int sf) {
    if (in_shape.size() == 4) {
        return {in_shape[0], in_shape[1],
                in_shape[2] * static_cast<size_t>(sf),
                in_shape[3] * static_cast<size_t>(sf)};
    }
    if (in_shape.size() == 3) {
        return {in_shape[0],
                in_shape[1] * static_cast<size_t>(sf),
                in_shape[2] * static_cast<size_t>(sf)};
    }
    return {};
}

} // namespace

// ==============================================================================
// UpsampleOperator
// ==============================================================================

UpsampleOperator::UpsampleOperator()
    : scale_factor_(2), mode_("nearest") {}

UpsampleOperator::UpsampleOperator(int scale_factor, const std::string& mode)
    : scale_factor_(scale_factor), mode_(mode) {}

const std::vector<Parameter*>& UpsampleOperator::parameters() {
    return parameters_;
}

std::string UpsampleOperator::type() const {
    return "upsample";
}

mylib::result<Tensor> UpsampleOperator::forward(const Tensor& input) {
    // 支持 [C,H,W] 和 [N,C,H,W] 两种输入格式
    if (input.ndim() != 3 && input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "UpsampleOperator::forward: 输入维度必须为 3 [C,H,W] 或 4 [N,C,H,W]");
    }

    if (mode_ != "nearest") {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unsupported,
            "UpsampleOperator::forward: 仅支持 nearest 模式");
    }

    if (scale_factor_ <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "UpsampleOperator::forward: scale_factor 必须大于 0");
    }

    // 缓存输入形状供 backward 使用
    cached_input_shape_ = input.shape();

    int sf = scale_factor_;
    size_t ndim = input.ndim();

    if (ndim == 3) {
        // [C, H, W] -> [C, H*sf, W*sf]
        size_t C = input.dim(0);
        size_t H = input.dim(1);
        size_t W = input.dim(2);
        size_t H_out = H * static_cast<size_t>(sf);
        size_t W_out = W * static_cast<size_t>(sf);

        Tensor output({C, H_out, W_out});
        const float* in = input.data();
        float* out = output.data();

        for (size_t c = 0; c < C; ++c) {
            for (size_t h = 0; h < H; ++h) {
                for (size_t w = 0; w < W; ++w) {
                    float val = in[c * H * W + h * W + w];
                    for (int sh = 0; sh < sf; ++sh) {
                        for (int sw = 0; sw < sf; ++sw) {
                            size_t out_idx = c * H_out * W_out
                                           + (h * static_cast<size_t>(sf) + static_cast<size_t>(sh)) * W_out
                                           + (w * static_cast<size_t>(sf) + static_cast<size_t>(sw));
                            out[out_idx] = val;
                        }
                    }
                }
            }
        }

        return mylib::result<Tensor>::success(std::move(output));
    }
    else {
        // [N, C, H, W] -> [N, C, H*sf, W*sf]
        size_t N = input.dim(0);
        size_t C = input.dim(1);
        size_t H = input.dim(2);
        size_t W = input.dim(3);
        size_t H_out = H * static_cast<size_t>(sf);
        size_t W_out = W * static_cast<size_t>(sf);

        Tensor output({N, C, H_out, W_out});
        const float* in = input.data();
        float* out = output.data();

        for (size_t n = 0; n < N; ++n) {
            for (size_t c = 0; c < C; ++c) {
                for (size_t h = 0; h < H; ++h) {
                    for (size_t w = 0; w < W; ++w) {
                        float val = in[(n * C + c) * H * W + h * W + w];
                        for (int sh = 0; sh < sf; ++sh) {
                            for (int sw = 0; sw < sf; ++sw) {
                                size_t out_idx = (n * C + c) * H_out * W_out
                                               + (h * static_cast<size_t>(sf) + static_cast<size_t>(sh)) * W_out
                                               + (w * static_cast<size_t>(sf) + static_cast<size_t>(sw));
                                out[out_idx] = val;
                            }
                        }
                    }
                }
            }
        }

        return mylib::result<Tensor>::success(std::move(output));
    }
}

mylib::result<Tensor> UpsampleOperator::backward(const Tensor& grad_output) {
    if (cached_input_shape_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "UpsampleOperator::backward: 未执行前向传播或缓存已失效");
    }

    if (mode_ != "nearest") {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unsupported,
            "UpsampleOperator::backward: 仅支持 nearest 模式");
    }

    int sf = scale_factor_;
    size_t ndim = cached_input_shape_.size();

    if (ndim == 3) {
        // grad_output [C, H*sf, W*sf] -> grad_input [C, H, W]
        size_t C = cached_input_shape_[0];
        size_t H = cached_input_shape_[1];
        size_t W = cached_input_shape_[2];
        size_t H_out = H * static_cast<size_t>(sf);
        size_t W_out = W * static_cast<size_t>(sf);

        // 验证梯度形状
        if (grad_output.dim(0) != C ||
            grad_output.dim(1) != H_out ||
            grad_output.dim(2) != W_out) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "UpsampleOperator::backward: 梯度形状不匹配缓存输入形状");
        }

        Tensor grad_input({C, H, W});
        const float* gout = grad_output.data();
        float* gin = grad_input.data();

        for (size_t c = 0; c < C; ++c) {
            for (size_t h = 0; h < H; ++h) {
                for (size_t w = 0; w < W; ++w) {
                    float sum = 0.0f;
                    for (int sh = 0; sh < sf; ++sh) {
                        for (int sw = 0; sw < sf; ++sw) {
                            size_t idx = c * H_out * W_out
                                       + (h * static_cast<size_t>(sf) + static_cast<size_t>(sh)) * W_out
                                       + (w * static_cast<size_t>(sf) + static_cast<size_t>(sw));
                            sum += gout[idx];
                        }
                    }
                    gin[c * H * W + h * W + w] = sum;
                }
            }
        }

        return mylib::result<Tensor>::success(std::move(grad_input));
    }
    else {
        // grad_output [N, C, H*sf, W*sf] -> grad_input [N, C, H, W]
        size_t N = cached_input_shape_[0];
        size_t C = cached_input_shape_[1];
        size_t H = cached_input_shape_[2];
        size_t W = cached_input_shape_[3];
        size_t H_out = H * static_cast<size_t>(sf);
        size_t W_out = W * static_cast<size_t>(sf);

        // 验证梯度形状
        if (grad_output.dim(0) != N ||
            grad_output.dim(1) != C ||
            grad_output.dim(2) != H_out ||
            grad_output.dim(3) != W_out) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "UpsampleOperator::backward: 梯度形状不匹配缓存输入形状");
        }

        Tensor grad_input({N, C, H, W});
        const float* gout = grad_output.data();
        float* gin = grad_input.data();

        for (size_t n = 0; n < N; ++n) {
            for (size_t c = 0; c < C; ++c) {
                for (size_t h = 0; h < H; ++h) {
                    for (size_t w = 0; w < W; ++w) {
                        float sum = 0.0f;
                        for (int sh = 0; sh < sf; ++sh) {
                            for (int sw = 0; sw < sf; ++sw) {
                                size_t idx = (n * C + c) * H_out * W_out
                                           + (h * static_cast<size_t>(sf) + static_cast<size_t>(sh)) * W_out
                                           + (w * static_cast<size_t>(sf) + static_cast<size_t>(sw));
                                sum += gout[idx];
                            }
                        }
                        gin[(n * C + c) * H * W + h * W + w] = sum;
                    }
                }
            }
        }

        return mylib::result<Tensor>::success(std::move(grad_input));
    }
}

mylib::result<std::string> UpsampleOperator::serialize() const {
    nlohmann::json j;
    j["scale_factor"] = scale_factor_;
    j["mode"] = mode_;
    return mylib::result<std::string>::success(j.dump());
}

mylib::result<void> UpsampleOperator::deserialize(const std::string& data) {
    try {
        auto j = nlohmann::json::parse(data);
        if (j.contains("scale_factor")) scale_factor_ = j["scale_factor"].get<int>();
        if (j.contains("mode")) mode_ = j["mode"].get<std::string>();
    } catch (const nlohmann::json::exception&) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error,
            "UpsampleOperator::deserialize: JSON 解析失败");
    }
    return mylib::result<void>::success();
}

// ── GPU 快路径（N1）──

// 门禁：仅 nearest + scale>0 有真核；其余（bilinear 等）恒 false ⇒ run_gpu_forward
// 入口即失败 ⇒ forward_device 响亮回退 CPU（CPU 同样响亮拒绝 bilinear，语义一致）
bool UpsampleOperator::gpu_kernel_supported() const {
    return mode_ == "nearest" && scale_factor_ > 0;
}

// 设备感知入口：优先 GPU 最少传输；GPU 不可用/几何不符/调度失败回退 CPU（C1）
mylib::result<gpu::ComputeOutput> UpsampleOperator::forward_device(
    const gpu::ComputeInput& in) {
    // 记录输入单图 H/W（from_cpu 从 CPU shape；GPU-only 链留给 forward_gpu_impl）
    if (in.has_cpu()) {
        size_t h = 0, w = 0;
        if (extract_spatial_shape(in.cpu, h, w)) {
            gpu_in_h_ = h;
            gpu_in_w_ = w;
        }
    }

    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        // CPU 反向缓存（nearest 仅需 shape）：from_cpu 免费；GPU-only 从本轮输入 shape 补
        if (in.has_cpu() && in.cpu.ndim() > 0) {
            cached_input_shape_ = in.cpu.shape();
        } else if (gout.value().has_shape()) {
            // 输出 shape 已放大，反向需要**输入** shape —— 由输出除以 sf 还原
            // （更稳妥：gpu_input_cache_ 在 run_gpu_forward 内已写入）
            if (gpu_input_cache_.has_shape()) {
                cached_input_shape_ = gpu_input_cache_.shape();
            } else {
                const auto& os = gout.value().shape();
                std::vector<size_t> in_shape = os;
                if (scale_factor_ > 0) {
                    if (os.size() == 4) {
                        in_shape[2] /= static_cast<size_t>(scale_factor_);
                        in_shape[3] /= static_cast<size_t>(scale_factor_);
                    } else if (os.size() == 3) {
                        in_shape[1] /= static_cast<size_t>(scale_factor_);
                        in_shape[2] /= static_cast<size_t>(scale_factor_);
                    }
                }
                cached_input_shape_ = std::move(in_shape);
            }
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }

    // CPU 回退：需 CPU 输入（C1：算子按纯 CPU 跑）
    if (!in.has_cpu()) {
        gpu_output_cache_ = gpu::GpuTensor();
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "Upsample GPU 回退缺少 CPU 输入");
    }
    // 静默回退可见化（spec S7）：按 (算子, 类别) 首次打印 + 累计计数
    diagnostics::note_gpu_fallback(
        "upsample", "forward_device 回退 → CPU 前向",
        std::string("目标设备=") +
            (compute_device() == compute::compute_device::RHI ? "RHI" : "CPU") +
            " GPU 失败原因=" + gout.message());
    auto r = forward(in.cpu);
    if (!r.ok()) {
        gpu_output_cache_ = gpu::GpuTensor();
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    gpu_output_cache_ = gpu::GpuTensor();
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

// GPU 核：nearest 上采样，输出保持在 GPU（不下载）
mylib::result<gpu::GpuTensor> UpsampleOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    if (mode_ != "nearest" || scale_factor_ <= 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unsupported,
            "Upsample GPU: 仅支持 nearest 且 scale_factor>0");
    }

    // ① 输入 H/W：本轮张量自带 shape 优先（GPU→GPU 链）
    {
        size_t h = 0, w = 0;
        if (extract_spatial_shape(input, h, w)) {
            gpu_in_h_ = h;
            gpu_in_w_ = w;
        }
    }
    // ② 几何校验 + out 元素数
    size_t out_c = 0, out_elements = 0;
    if (!prepare_upsample_geometry(input, scale_factor_, gpu_in_h_, gpu_in_w_,
                                   out_c, out_elements)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "Upsample GPU: 输入几何未知或与元素数不自洽（回退 CPU）");
    }

    // ③ 输出 shape：供 GPU→GPU 链后算子（Concat 等）解析几何
    std::vector<size_t> out_shape;
    if (input.has_shape()) {
        out_shape = derive_out_shape(input.shape(), scale_factor_);
    }

    // ④ 分配输出 + dispatch
    // P2：输出存储随输入 dtype（nearest 坐标在 int 域，与 half 无关）
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, out_elements, input.layout(), input.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_upsample_forward_glsl,
            gpu::shaders::k_upsample_forward_fp16_glsl,
            gpu::shaders::k_upsample_forward_hlsl,
            gpu::shaders::k_upsample_forward_fp16_hlsl,
            "upsample_forward",
            ctx.backend() == rhi::backend_type::directx12, input.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(gpu_in_h_),
        static_cast<uint32_t>(gpu_in_w_),
        static_cast<uint32_t>(out_c),
        static_cast<uint32_t>(scale_factor_)
    };

    auto* disp = ctx.dispatcher();
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "设置 upsample 前向着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "创建 upsample 前向描述符集失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(out_elements), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "Upsample GPU 调度失败: " + dr.error_message);
    }

    if (!out_shape.empty()) out.set_shape(out_shape);
    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// 回退 CPU backward 前补 CPU 反向缓存：nearest 只需 shape，零数据下载
bool UpsampleOperator::sync_cpu_backward_cache_from_gpu() {
    // 已有 shape（from_cpu 免费填充 / 本层 CPU 前向）→ 无需再补
    if (!cached_input_shape_.empty()) return true;
    // 从 GPU 输入缓存的 shape 还原输入几何
    if (gpu_input_cache_.has_shape()) {
        cached_input_shape_ = gpu_input_cache_.shape();
        return true;
    }
    // 无 shape：无法安全反向（CPU backward 依赖 cached_input_shape_）
    return false;
}

// GPU 张量反向：gather 累加（每输入一线程，无原子），dX 不出 GPU
mylib::result<gpu::GpuTensor> UpsampleOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    if (mode_ != "nearest" || scale_factor_ <= 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unsupported,
            "Upsample backward GPU: 仅支持 nearest 且 scale_factor>0");
    }
    const size_t n_dy = grad_output.element_count();
    if (!grad_output.has_gpu_buffer() || n_dy == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Upsample backward: grad_output 无有效 GPU 缓冲");
    }

    // 几何供源：优先前向记录的 H/W；否则从输出 shape / scale 反推
    size_t in_h = gpu_in_h_;
    size_t in_w = gpu_in_w_;
    if ((in_h == 0 || in_w == 0) && grad_output.has_shape()) {
        const auto& gs = grad_output.shape();
        if (gs.size() == 4) {
            in_h = gs[2] / static_cast<size_t>(scale_factor_);
            in_w = gs[3] / static_cast<size_t>(scale_factor_);
        } else if (gs.size() == 3) {
            in_h = gs[1] / static_cast<size_t>(scale_factor_);
            in_w = gs[2] / static_cast<size_t>(scale_factor_);
        }
    }
    if (in_h == 0 || in_w == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Upsample backward GPU: 输入几何未知（回退 CPU）");
    }

    size_t out_c = 0, in_elements = 0;
    const size_t spatial = in_h * in_w;
    if (spatial == 0 || (n_dy % (spatial * scale_factor_ * scale_factor_)) != 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Upsample backward: 梯度元素数与几何不自洽");
    }
    out_c = n_dy / (spatial * static_cast<size_t>(scale_factor_) *
                    static_cast<size_t>(scale_factor_));
    in_elements = out_c * spatial;
    if (out_c == 0 || in_elements == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Upsample backward: 推导的输入尺寸非法");
    }

    gpu::GpuTensor gpu_dx;
    // P2：本核只读 dy、写 dx ⇒ 轴 = dy dtype（OFF 恒 fp32 零变化）
    if (!ctx.allocate_gpu_tensor(gpu_dx, in_elements, LayoutKind::image,
                                 grad_output.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    // 输出 shape = 输入几何（dy 的 H/W 除以 sf 还原）
    if (grad_output.has_shape()) {
        auto s = grad_output.shape();
        const size_t sf = static_cast<size_t>(scale_factor_);
        if (s.size() == 4) { s[2] /= sf; s[3] /= sf; gpu_dx.set_shape(s); }
        else if (s.size() == 3) { s[1] /= sf; s[2] /= sf; gpu_dx.set_shape(s); }
    } else if (gpu_input_cache_.has_shape()) {
        gpu_dx.set_shape(gpu_input_cache_.shape());
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_upsample_backward_glsl,
            gpu::shaders::k_upsample_backward_fp16_glsl,
            gpu::shaders::k_upsample_backward_hlsl,
            gpu::shaders::k_upsample_backward_fp16_hlsl,
            "upsample_backward",
            ctx.backend() == rhi::backend_type::directx12, grad_output.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(in_h),
        static_cast<uint32_t>(in_w),
        static_cast<uint32_t>(out_c),
        static_cast<uint32_t>(scale_factor_)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "Upsample backward 着色器设置失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(in_elements), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "Upsample backward 调度失败: " + dr.error_message);
    }
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

// GPU backward（CPU 梯度通道，旧 run_gpu_backward 路径）：上传 dy → GPU 核 → 下载 dX
mylib::result<Tensor> UpsampleOperator::backward_gpu_impl(const Tensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    gpu::GpuTensor gpu_dy;
    // P2：dy 存储随反向锚（OFF 恒 fp32 零变化）
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::image,
                                 backward_anchor_dtype())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    {
        diagnostics::upload_site_scope site("upsample_bwd_dy");
        if (!ctx.upload_to_gpu(gpu_dy)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error,
                "Upsample backward GPU 上传失败");
        }
    }

    auto dx = backward_gpu_tensor(gpu_dy);
    if (!dx.ok()) {
        return mylib::result<Tensor>::failure(dx.error(), dx.message());
    }
    gpu::GpuTensor dl = dx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error,
            "Upsample backward GPU 下载 grad_input 失败");
    }
    Tensor result(grad_output.ndim() > 0 ? grad_output.shape()
                                        : std::vector<size_t>{dl.host_data().size()});
    // 梯度形状是**输出**形状（dy），dX 形状是输入形状 —— 用 cached_input_shape_ 还原
    if (!cached_input_shape_.empty()) {
        result = Tensor(cached_input_shape_);
    }
    const size_t n_copy = std::min(result.size(), dl.host_data().size());
    std::copy(dl.host_data().begin(),
              dl.host_data().begin() + static_cast<std::ptrdiff_t>(n_copy),
              result.data());
    return mylib::result<Tensor>::success(std::move(result));
}

} // namespace AI::neural_network::operators
