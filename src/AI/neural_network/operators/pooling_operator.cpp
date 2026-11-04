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
#include "AI/neural_network/core/intraop_parallel.h"
// T4c：算子内并行宽度由「负载/规模感知决策器」给出（decide_intraop/run_intraop_decided/
// note_intraop_decision），取代旧的静态元素阈值
#include "AI/neural_network/core/intraop_scheduler.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/pooling_shader.h"
// intra-op 提示（core::intraop_subtasks，线程局部）
#include "AI/neural_network/core/gemm.h"
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"

#include <algorithm>
#include <atomic>
#include <cstring>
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

// 提取 **GPU 张量携带形状** 的单图高/宽，兼容 [N,C,H,W] 与 [C,H,W]
//
// ── A1（P4）：为什么必须在 GPU 核内部另开一条供源 ──
// `MaxPoolOperator::forward_device` 的既有供源只有两条：本轮 CPU 输入（`in.has_cpu()` →
// `extract_spatial_shape(in.cpu, ...)`）与 **自身上一轮** 的 `gpu_input_cache_`
//（`gpu_input_cache_.shape()`）。后者是**上一轮**的产物：`gpu_input_cache_` 由
// `GpuOperator::run_gpu_forward`（`gpu_operator.h:78`，`72f1faea` 时点；现为 `:95`）在调用 `forward_gpu_impl`
//（`:81`，`72f1faea` 时点；现为 `:98`）**之前**才写入，冷实例首次调用时它还是空的 ⇒ 在「GPU→GPU 链、无 CPU 镜像」
//（`ComputeInput::from_gpu`，SPPF/ 复合算子的分支链）上，H/W 恒为 0。
// 而 `forward_gpu_impl(const GpuTensor& input)` 收到的 `input` **就是本轮输入张量**，
// 且本仓 GPU 链上的产生方都会写 shape（`conv2d_operator.cpp` 的 `out.set_shape(...)`、
// `silu_operator.cpp:123-124`、`batch_norm_operator.cpp:487`，并经
// `GpuTensor::share_buffer()` 传递）⇒ 这里是唯一可靠的供源。
// 与 `Conv2dOperator::forward_gpu_impl` 在 GPU 核内部自行推导几何的既有做法一致。
// @return false：形状缺失或 rank 不受支持（调用方保留 `forward_device` 的既有供源）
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

// 由输入单图 H/W 推导输出几何（与 CPU forward 同一公式：out = (in + 2p - k) / s + 1）
//
// 为什么单独抽一个助手：MaxPool / AvgPool 的 `forward_device` 都要在 GPU 链上补齐
// `out_h_/out_w_`（P3 修复 D2），而这两个值同时服务于「前向通用核的参数」与
// 「反向核的 dispatch 组数 / bc 换算」，必须只有一处公式。
//
// 与 CPU forward（pooling_operator.cpp `MaxPoolOperator::forward` / `AvgPoolOperator::forward`）
// 的差别：CPU 版用 size_t 计算 `H + 2*p - k`，输入过小时会**无符号回绕**，仅靠实现定义的行为
// 才偶然得到负数并被打到下游的 `out_h <= 0`。这里用带符号中间量，输入不足时显式写 0（= 无效），
// 不依赖实现定义行为。in_h/in_w 为 0（形状未知）时**不写**入参，保留调用方既有值。
void derive_out_hw(size_t in_h, size_t in_w, size_t kernel_size, size_t stride, size_t padding,
                   int& out_h, int& out_w) {
    if (in_h == 0 || in_w == 0 || kernel_size == 0 || stride == 0) return;
    const long long s  = static_cast<long long>(stride);
    const long long k  = static_cast<long long>(kernel_size);
    const long long sp = static_cast<long long>(padding) * 2;
    const long long eh = static_cast<long long>(in_h) + sp - k;
    const long long ew = static_cast<long long>(in_w) + sp - k;
    out_h = (eh >= 0) ? static_cast<int>(eh / s + 1) : 0;
    out_w = (ew >= 0) ? static_cast<int>(ew / s + 1) : 0;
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
    // P2：输出存储随输入 dtype（混合链自洽；OFF 轨恒 fp32 零变化）
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, out_elements, input.layout(), input.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_pooling_2x2_glsl,
            gpu::shaders::k_pooling_2x2_fp16_glsl,
            gpu::shaders::k_pooling_2x2_hlsl,
            gpu::shaders::k_pooling_2x2_fp16_hlsl,
            (mode == 0u) ? "max_pool_2x2" : "avg_pool_2x2",
            ctx.backend() == rhi::backend_type::directx12, input.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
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
    // P2：输出存储随输入 dtype（同 2x2 快路径）
    if (!ctx.allocate_gpu_tensor(out, out_elements, input.layout(), input.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_pooling_general_glsl,
            gpu::shaders::k_pooling_general_fp16_glsl,
            gpu::shaders::k_pooling_general_hlsl,
            gpu::shaders::k_pooling_general_fp16_hlsl,
            (mode == 0u) ? "max_pool_general" : "avg_pool_general",
            ctx.backend() == rhi::backend_type::directx12, input.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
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

    // P2：反向存储轴 = 前向输入缓存 dtype（本核读 x 作为 packed 的判据）；
    // dy/dx 分配随轴（OFF 恒 fp32 零变化），x/dy 一致性由轴统一
    const gpu::GpuDType bdt = input_cache.dtype();

    gpu::GpuTensor grad_input;
    if (!ctx.allocate_gpu_tensor(grad_input, in_elements, grad_output.layout(), bdt)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    std::vector<float> zeros(in_elements, 0.0f);
    grad_input.set_host(zeros, grad_output.layout());
    {
        diagnostics::upload_site_scope site("pool_bwd_zero");
        if (!ctx.upload_to_gpu(grad_input)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    gpu::GpuTensor gpu_grad_out;
    if (!ctx.allocate_gpu_tensor(gpu_grad_out, grad_output.size(), grad_output.layout(), bdt)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_grad_out.set_host(grad_output.values(), grad_output.layout());
    {
        diagnostics::upload_site_scope site("pool_bwd_dy");
        if (!ctx.upload_to_gpu(gpu_grad_out)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_maxpool_backward_glsl,
            gpu::shaders::k_maxpool_backward_fp16_glsl,
            gpu::shaders::k_maxpool_backward_hlsl,
            gpu::shaders::k_maxpool_backward_fp16_hlsl,
            "maxpool_backward",
            ctx.backend() == rhi::backend_type::directx12, bdt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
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
    // binding 3 = dx：gather 核按元素 float 写入（每线程独写）⇒ 结构化视图、非 raw
    disp->bind_buffer(3, &grad_input.buffer(), rhi::descriptor_type::storage_buffer);

    // gather 线程映射：每**输入**元素一线程（非 bc*oh*ow）
    auto dr = disp->dispatch_global(static_cast<uint32_t>(bc * in_h * in_w), 1, 1);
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

    // P2：本核只读 dy、写 dx（无前向缓存参与）⇒ 轴 = 精度状态（OFF 恒 fp32）；
    // dy 上传/下载边界各自转换，内部自洽即可
    const gpu::GpuDType bdt = ctx.active_dtype();

    gpu::GpuTensor grad_input;
    if (!ctx.allocate_gpu_tensor(grad_input, in_elements, grad_output.layout(), bdt)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    std::vector<float> zeros(in_elements, 0.0f);
    grad_input.set_host(zeros, grad_output.layout());
    {
        diagnostics::upload_site_scope site("pool_bwd_zero");
        if (!ctx.upload_to_gpu(grad_input)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    gpu::GpuTensor gpu_grad_out;
    if (!ctx.allocate_gpu_tensor(gpu_grad_out, grad_output.size(), grad_output.layout(), bdt)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_grad_out.set_host(grad_output.values(), grad_output.layout());
    {
        diagnostics::upload_site_scope site("pool_bwd_dy");
        if (!ctx.upload_to_gpu(gpu_grad_out)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_avgpool_backward_glsl,
            gpu::shaders::k_avgpool_backward_fp16_glsl,
            gpu::shaders::k_avgpool_backward_hlsl,
            gpu::shaders::k_avgpool_backward_fp16_hlsl,
            "avgpool_backward",
            ctx.backend() == rhi::backend_type::directx12, bdt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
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
    // binding 1 = dx：gather 核按元素 float 写入（每线程独写）⇒ 结构化视图、非 raw
    disp->bind_buffer(1, &grad_input.buffer(), rhi::descriptor_type::storage_buffer);

    // gather 线程映射：每**输入**元素一线程（非 bc*oh*ow）
    auto dr = disp->dispatch_global(static_cast<uint32_t>(bc * in_h * in_w), 1, 1);
    if (!dr.success) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "AvgPool backward GPU 调度失败");
    }

    ctx.download_from_gpu(grad_input);
    return mylib::result<Tensor>::success(
        Tensor({grad_output.dim(0), grad_output.dim(1), in_h, in_w}, grad_input.host_data()));
}

// ══════════════════════════════════════════════════════════════════════════════
// 反向入口共享守卫（P4 修复轮 / I-3）
//
// ── 取证：两条**旧**通道此前是裸奔的（实测逐行核对，非推断）──
// P3 给两条**新**通道（`MaxPoolOperator::backward_gpu_tensor` / `AvgPoolOperator::backward_gpu_tensor`）
// 加了完整前置守卫，但两个**旧**通道 `MaxPoolOperator::backward_gpu_impl` /
// `AvgPoolOperator::backward_gpu_impl` 只是原样转调自由函数
//（`maxpool_backward_gpu_impl` / `avgpool_backward_gpu_impl`），而这两个自由函数内部：
//   · **没有**「dy 元素数 vs `bc*oh*ow`」尺寸守卫；
//   · **没有**「驻留 y 同源」守卫（MaxPool 反向核把 `forward_output_cache` 绑到 u2，按
//     `x[in_idx] == y[out_idx]` 定位 argmax ⇒ 陈旧 y 会让它一次原子加都不执行）；
//   · **没有**几何守卫，于是自身的 `element_count() / (in_h*in_w)` 与
//     `size() / (out_h*out_w)` 在冷实例（`out_h_ == 0`）上是**整数除零**。
// 实测后果（本轮探针，GL 后端）：`AvgPoolOperator` 冷实例上调用 `run_gpu_backward` 使进程
// **CRASHED**（整数除零 ⇒ #DE）；`MaxPoolOperator` 同场景侥幸只返回失败（空 message）。
//
// ── 为什么放在算子侧、且与 `backward_gpu_tensor` 同码 ──
// 「驻留 y 是否同源」是**本算子实例的状态语义**（缓存对由 `GpuOperator::run_gpu_forward` 维护），
// 不是自由函数的输入；两条入口的调用方（`dag_trainer.cpp:564` 区块 / `:662` 区块）都只判 `ok()`
// ⇒ 返回 failure 一律被干净地转为「回退 CPU 反向」。
// ⚠️ **判据来源**：本助手与 `MaxPoolOperator::backward_gpu_tensor` 内的四条内联守卫**逐条同码**
//（缺缓存→unavailable / 几何缺失→unavailable / 尺寸不符→invalid_argument / y 不同源→unavailable；
// `d33fa98b` 时点位于 `pooling_operator.cpp:753-812`，本笔起行号前移）。新通道的**四条守卫本轮不动其文本**
//（P3 已验证，基线 `test_gpu_pooling_backward` 15/15 不得移动）。
// ⚠️〔P4 收尾轮补正〕原文写「新通道**本轮不动其文本**」—— 该表述**字面为假**：I-2 的后端门禁**就插在**
// `MaxPoolOperator::backward_gpu_tensor` 函数体内，该函数另追加了〔补正〕注释段 ⇒ 该函数**有**文本改动。
// 成立（也是本意）的是「**四条守卫**的文本未改」（守卫语义逐条与本助手同码）。
// ⇒ 两处判据必须**同步**修改；
// 「把新通道也切到本助手」登记为后续候选（不是本轮的改动）。
// 〔**2026-09-19 补正（池化收口轮 / 任务 A）**：该候选**已在本轮完成** ——
//   `MaxPoolOperator::backward_gpu_tensor` 的四条内联守卫已删除，改为在本函数体（同一位置、
//   同一顺序）调用**本助手** ⇒ 「同一组判据存在两份实现、靠注释维持同步」的结构性风险已除根；
//   上面那句「两处判据必须同步修改」**自本轮起不再适用**（只剩一处实现），原文保留以存史。〕
// ══════════════════════════════════════════════════════════════════════════════
mylib::result<void> check_maxpool_backward_residency(
    const gpu::GpuTensor& input_cache, const gpu::GpuTensor& output_cache,
    size_t in_h, size_t in_w, int out_h_i, int out_w_i, size_t dy_elements) {
    // ① 反向输入必须来自前向的 GPU 驻留缓存（缺少 ⇒ 交由调用方回退 CPU）
    if (!input_cache.has_gpu_buffer() || !output_cache.has_gpu_buffer()) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable,
            "MaxPool backward GPU: 缺少前向 GPU 输入/输出缓存");
    }
    // ② 几何必须由前向补齐（D2）；缺失时宁可不跑，也不用 out_h=0 静默产出全零梯度
    //（同时这就是自由函数内两处整数除零的入口守卫）
    if (in_h == 0 || in_w == 0 || out_h_i <= 0 || out_w_i <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable, "MaxPool backward GPU: 前向几何缓存缺失");
    }
    const size_t oh = static_cast<size_t>(out_h_i);
    const size_t ow = static_cast<size_t>(out_w_i);
    const size_t bc = input_cache.element_count() / (in_h * in_w);
    // ③ 尺寸守卫：dy 元素数必须恰好等于 bc*OH*OW —— 不等说明驻留缓存与本次梯度不同源
    if (bc == 0 || bc * oh * ow != dy_elements) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "MaxPool backward GPU: 梯度元素数与前向几何不一致");
    }
    // ④ 驻留输出缓存「同源」守卫（P3-R / B 的口径，本轮补到旧通道上）
    // ⚠️ **判据的准确表述（R1 返工轮更正；勿再写成它拦得住全部陈旧 y）**：本守卫比较的是
    // **基数相等**（`y.element_count() == bc*oh*ow`），**不是来源同一**（这里没有「本次 y 是否由本轮 x 产生」
    // 的判据）。合法同源流程下 y 恒为 `bc*out_h_*out_w_`（2x2 快路径与 A2 通用核都成立）⇒ 对合法流程零误报 ✓；
    // 但它**拦不住「基数恰好相同、来源不同」的陈旧 y**：实测构造（`[1,4,4,4]` 成功 ⇒ y=16 元素，
    // 随后 `[1,4,5,4]` 因 H 为奇数回退 CPU ⇒ `bc*oh*ow = 4*2*2 = 16`、dy 也是 16）会让本守卫与尺寸守卫
    // **双双通过** ⇒ 核用陈旧 y 定位 argmax ⇒ **success + 全零 dX**。
    // ⇒ 该组合的唯一有效处置是 R1（`MaxPoolOperator::forward_device` 的非 GPU 出口清 `gpu_output_cache_`，
    //   使其在此处退化为「缺 y 缓存」而响亮失败）；本守卫的定位随之收窄为**纵深防御**：
    //   拦「基数不同」的缓存对，以及任何绕过 `forward_device` 的入口。
    // 钉住该局限的用例：`test_gpu_pooling_backward.cpp`
    // `maxpool_same_cardinality_stale_output_cache_backward_fails_loudly`（修复前红 = success + 全零 dX）。
    if (output_cache.element_count() != bc * oh * ow) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable,
            "MaxPool backward GPU: 前向输出缓存与本次几何不同源（驻留 y 元素数 "
            + std::to_string(output_cache.element_count()) + " ≠ " + std::to_string(bc * oh * ow)
            + "），拒绝用陈旧 y 定位 argmax");
    }
    return mylib::result<void>::success();
}

// AvgPool 旧通道守卫：与 `AvgPoolOperator::backward_gpu_tensor` 同码
//（`d33fa98b` 时点位于 `pooling_operator.cpp:1197-1216`；本笔起行号前移），
// **但去掉「必须有前向输入缓存」一条** —— 与 MaxPool 的语义不对称（已核实）：
// `avgpool_backward_gpu_impl` 只绑 [0]=dy、[1]=dx 两个缓冲，**不读**输入缓存也不读前向输出
// ⇒ 把「输入缓存存在」列为前提会**误拒**一条本来正确的路径（假阴性）。因此本处只保留
// 「几何存在」（= 自由函数整数除零的入口守卫）与「dy 与几何自洽」两条，
// 并把输入缓存**降级为交叉校验**（存在时必须与 dy 推出的 bc 一致，否则本层状态与本轮梯度不同源）。
//
// 〔**2026-09-19 补正（池化收口轮 / 任务 A）**：本助手现同为**两条通道**的唯一实现 ——
//   `AvgPoolOperator::backward_gpu_tensor` 原先也有一份内联版（几何 + `bc*oh*ow != dy`），本轮已删除
//   并改为调用本助手。**语义等价性逐条核对如下**（新通道保留了自己的**入口局部前提**，见下一段）：
//     · 「几何缺失→`unavailable`」：助手 ①（同码同消息）；
//     · 「dy 与几何不自洽→`invalid_argument`」：助手 ②+③ 与内联的 `bc == 0 || bc*oh*ow != n`
//       **谓词等价**（`n % (oh*ow) == 0` 时 `bc_x*oh*ow != n` ⟺ `bc_x != n/(oh*ow)`；不整除时两侧同拒），
//       错误码相同；**消息有差异**：当 `n` 整除 `oh*ow` 而 `bc_x != bc_dy` 时，助手走 ③ 的
//       **更详细**消息（带两端 B*C），内联走 ② 的短消息。⇒ 这一处是**消息细化**、非行为变更
//       （错误码与检查顺序均未变），已登记在报告里。
//     · **入口局部前提**（助手刻意**不**含、由新通道自己保留在最前面）：`gpu_input_cache_.has_gpu_buffer()`
//       → `unavailable`「缺少前向 GPU 输入缓存」。新通道**确实需要** x（`in_elements` 是 dX 的分配
//       依据），而旧通道不需要（自由函数不绑 x）⇒ 该判据不是「双份」，是两条入口的**不同前提**。〕
mylib::result<void> check_avgpool_backward_residency(
    const gpu::GpuTensor& input_cache,
    size_t in_h, size_t in_w, int out_h_i, int out_w_i, size_t dy_elements) {
    if (in_h == 0 || in_w == 0 || out_h_i <= 0 || out_w_i <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable, "AvgPool backward GPU: 前向几何缓存缺失");
    }
    const size_t oh = static_cast<size_t>(out_h_i);
    const size_t ow = static_cast<size_t>(out_w_i);
    const size_t out_spatial = oh * ow;
    if (dy_elements == 0 || dy_elements % out_spatial != 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "AvgPool backward GPU: 梯度元素数与前向几何不一致");
    }
    const size_t bc_dy = dy_elements / out_spatial;
    if (input_cache.has_gpu_buffer()) {
        const size_t bc_x = input_cache.element_count() / (in_h * in_w);
        if (bc_x == 0 || bc_x != bc_dy) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "AvgPool backward GPU: 梯度元素数与前向几何不一致（驻留 x 推出 B*C="
                + std::to_string(bc_x) + "，dy 推出 B*C=" + std::to_string(bc_dy) + "）");
        }
    }
    return mylib::result<void>::success();
}

// ══════════════════════════════════════════════════════════════════════════════
// DX12 池化反向后端门禁（P4 修复轮 / I-2 → D5 修复后改恒真）
//
// ── 历史（P4/I-2，存史）──
// 曾实测 13 组几何 × 两条通道 × Max/Avg 在 DX12 上全部与 CPU 不符（9 组精确 2×、
// 重叠窗口另有额外交互），根因隔离为散射核 CAS 重试环 `out original` 误判（D5）
// ⇒ 门禁曾按后端 `backend() != directx12` 挡反向，交由调用方回退 CPU。
//
// ── 现状（D5 修复 / 方向 A）──
// 反向核已改为 **gather 式（每输入一线程、无原子）**，见
// `include/AI/neural_network/gpu/shaders/pooling_shader.h` 四个 `k_*_backward_*`
// 的「D5 修复 / 方向 A」注释：first-max 扫描与 CPU `val > max_val` 逐位一致，
// 累加顺序 = 窗口 (oh, ow) 字典序 ⇒ DX12/GL 双后端共用同一套核、与 CPU 对拍。
// 门禁改**恒真**（保留函数名与四处调用点，便于日后若再发现后端缺陷时只改本函数）。
// 前向门禁 `gpu_kernel_supported()` 仍恒真，一行未动。
// ══════════════════════════════════════════════════════════════════════════════
bool pooling_gpu_backward_trusted_on_active_backend() {
    // D5 已修：gather 化反向核去原子（pooling_shader.h）⇒ DX12 数值与 CPU 对拍通过
    // ⇒ 门禁恒真，双后端均允许走 GPU 反向。
    return true;
}

// 门禁失败时的统一措辞（四处反向入口共用，避免消息漂移）
// ⚠️ 当前门禁恒真 ⇒ 本串**不会**被触发；保留仅为日后若再关闭门禁时消息同源。
inline const char* k_pooling_backward_backend_gate_msg =
    "池化 GPU 反向在当前后端上被门禁关闭（历史 D5：散射核 CAS 路径；gather 修复后已开闸），"
    "拒绝走 GPU";

// ==============================================================================
// T4b：pooling 算子内多线程内核（按输出行切分）
// ==============================================================================
//
// 切分方式：把输出按「行」展开 —— 一行 = (n, c, oh) 定下来后的一整排 out_w 个输出元素，
// 行数 rows = N*C*out_h。块 = 一段连续行；块内逐行调用**与单线程完全相同的那段循环**
// （同一 kh/kw 顺序、同一 `val > max_val` 判据、同一 sum/count 累加）。
//
// 为什么按行切：池化没有 GEMM，窗口计算天然按输出元素独立；行是「连续 out_w 个元素」，
// 同一行的窗口在内存上相邻（缓存友好），行间完全独立（不同 (n,c,oh) 之间无共享输入位置
// 的写冲突——池化是 gather 不写输入）。
//
// 累加顺序（结果一致性依据）：
//   MaxPool：每个输出元素按 (kh,kw) 字典序扫描、严格 `>` 取 first-max ⇒ 与单线程逐位一致，
//            且 `cached_max_indices_`（argmax 扁平索引）也逐元素相同（反向因此同样一致）；
//   AvgPool：每个输出元素按 (kh,kw) 字典序累加 sum、count 计数后 sum/count ⇒ 逐位一致。
//   块只决定「哪些行在哪个线程算」，不改任何元素内部的扫描顺序。
//
// 池任务上下文（`runtime::in_pool_task()`）：块执行器检测到即退化为单线程内联执行并
// 计入 `intraop_op_stats::fallback_in_pool`；绝不「提交 + 同步等待」（死锁防护）。
// 数值不变（同一切分、串行算完）。
//
// 线程局部 intra-op 提示：池化自身不调 gemm，但块体仍以 block_hint=0 显式置位
// （与 conv2d 同口径），保证「块内不再派生并行」这条不变量在三类算子上一致。

// T4c：旧的静态阈值 `kPoolMinElemsPerBlock = 2048`（每块至少 2048 个输出元素）已删除——
// 它只看形状、不看负载与实测开销，@160 下会切出「每块工作量 ≈ 几 µs」的碎片块（派发/
// 收割开销盖过节省），是单帧延迟净退步的根因之一。切块数现由 `core::decide_intraop`
// 按「实测单位工作量耗时 + 实测派发/收割开销 + 当前负载」给出：
//   归一化工作量 work_units = 输出元素数 × k*k（每次输出要扫的窗口元素）；
//   可切分单元 total_units  = 输出行数 N*C*out_h（切分方式仍按输出行，逐位同源不变）。
// 见 core/intraop_scheduler.h 与 docs/开发手册/ai/neural_network/core/intraop_scheduler.md。

struct PoolRowBlockCtx {
    const float* in = nullptr;      ///< 输入 [N, C, H, W]
    float* out = nullptr;           ///< 输出 [N, C, out_h, out_w]
    size_t* max_idx = nullptr;      ///< MaxPool 的 argmax 索引表（AvgPool 为 nullptr）
    size_t C = 0, H = 0, W = 0;     ///< 通道/高/宽
    int out_h = 0, out_w = 0;       ///< 输出高/宽
    int k = 0, s = 0, p = 0;        ///< 池化核/步长/填充
    long long rows = 0;             ///< 行数 = N * C * out_h
    int blocks = 1;                 ///< 本次切分的块数
};

// MaxPool：单行 [ch 通道, oh 行] 的 out_w 个输出
void maxpool_row(const PoolRowBlockCtx& c, long long r) {
    const long long ch = r / c.out_h;                    // = n*C + c
    const int oh = static_cast<int>(r % c.out_h);
    const int h_start = oh * c.s - c.p;
    const size_t base = static_cast<size_t>(ch) * c.H * c.W;
    const size_t out_base = static_cast<size_t>(r) * static_cast<size_t>(c.out_w);
    const int H = static_cast<int>(c.H);
    const int W = static_cast<int>(c.W);
    for (int ow = 0; ow < c.out_w; ++ow) {
        const int w_start = ow * c.s - c.p;
        float max_val = -std::numeric_limits<float>::max();
        size_t max_idx = SIZE_MAX;
        for (int kh = 0; kh < c.k; ++kh) {
            const int ih = h_start + kh;
            if (ih < 0 || ih >= H) continue;
            const size_t row_base = base + static_cast<size_t>(ih) * c.W;
            for (int kw = 0; kw < c.k; ++kw) {
                const int iw = w_start + kw;
                if (iw < 0 || iw >= W) continue;
                const size_t flat_idx = row_base + static_cast<size_t>(iw);
                const float val = c.in[flat_idx];
                if (val > max_val) {
                    max_val = val;
                    max_idx = flat_idx;
                }
            }
        }
        if (max_idx == SIZE_MAX) max_val = 0.0f;
        c.out[out_base + static_cast<size_t>(ow)] = max_val;
        if (c.max_idx) c.max_idx[out_base + static_cast<size_t>(ow)] = max_idx;
    }
}

// AvgPool：单行 [ch 通道, oh 行] 的 out_w 个输出
void avgpool_row(const PoolRowBlockCtx& c, long long r) {
    const long long ch = r / c.out_h;
    const int oh = static_cast<int>(r % c.out_h);
    const int h_start = oh * c.s - c.p;
    const size_t base = static_cast<size_t>(ch) * c.H * c.W;
    const size_t out_base = static_cast<size_t>(r) * static_cast<size_t>(c.out_w);
    const int H = static_cast<int>(c.H);
    const int W = static_cast<int>(c.W);
    for (int ow = 0; ow < c.out_w; ++ow) {
        const int w_start = ow * c.s - c.p;
        float sum = 0.0f;
        int count = 0;
        for (int kh = 0; kh < c.k; ++kh) {
            const int ih = h_start + kh;
            if (ih < 0 || ih >= H) continue;
            const size_t row_base = base + static_cast<size_t>(ih) * c.W;
            for (int kw = 0; kw < c.k; ++kw) {
                const int iw = w_start + kw;
                if (iw < 0 || iw >= W) continue;
                sum += c.in[row_base + static_cast<size_t>(iw)];
                ++count;
            }
        }
        c.out[out_base + static_cast<size_t>(ow)] =
            (count > 0) ? (sum / static_cast<float>(count)) : 0.0f;
    }
}

// 块体：块号区间 [begin, end) → 行区间（按块号均分 rows，末块吃余数）
void pooling_row_block(void* raw, int begin, int end) {
    auto& c = *static_cast<PoolRowBlockCtx*>(raw);
    for (int b = begin; b < end; ++b) {
        const long long r0 = c.rows * b / c.blocks;
        const long long r1 = c.rows * (b + 1) / c.blocks;
        for (long long r = r0; r < r1; ++r) {
            if (c.max_idx) maxpool_row(c, r);
            else            avgpool_row(c, r);
        }
    }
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

    // ── T4c：算子内并行宽度由「负载/规模感知决策器」给出（按输出行切分；论证见
    //    本文件「pooling 算子内多线程内核」段）。提示 <= 1（缺省 0 = V1 / 训练链 /
    //    num_subtasks 缺省 0）时**整段不询问决策器**，直接走下面的原单线程循环，
    //    零开销、零行为变化（C1）。blocks >= 2 才切块并行（块内 block_hint=0），
    //    blocks == 1 则记账后走原单线程路径 ──
    core::intraop_decision sched;
    {
        const int hint = static_cast<int>(core::intraop_subtasks());
        if (hint > 1) {
            const long long rows = static_cast<long long>(N) * static_cast<long long>(C) *
                                   static_cast<long long>(out_h);
            core::intraop_work_desc wd;
            wd.kind = core::intraop_op_kind::pooling;
            // 归一化工作量 = 输出元素数 × k*k（每次输出要扫的窗口元素）
            wd.work_units = rows * static_cast<long long>(out_w) *
                            static_cast<long long>(k) * static_cast<long long>(k);
            wd.total_units = rows;
            wd.hint = hint;
            sched = core::decide_intraop(wd);
        }
    }
    const int row_blocks = sched.blocks;

    if (row_blocks >= 2) {
        PoolRowBlockCtx ctx;
        ctx.in = in_data;
        ctx.out = out_data;
        ctx.max_idx = cached_max_indices_.data();
        ctx.C = C;
        ctx.H = H;
        ctx.W = W;
        ctx.out_h = out_h;
        ctx.out_w = out_w;
        ctx.k = static_cast<int>(k);
        ctx.s = static_cast<int>(s);
        ctx.p = static_cast<int>(p);
        ctx.rows = static_cast<long long>(N) * static_cast<long long>(C) *
                   static_cast<long long>(out_h);
        ctx.blocks = row_blocks;
        core::run_intraop_decided(sched, /*block_hint=*/0, &pooling_row_block, &ctx);
    } else {
        core::note_intraop_decision(sched);   // 拒绝路径记账（hint <= 1 时 sched 保持缺省、不计）
        // T4c：单线程成本采样（hint>1 才计时；V1 零开销）——决策器算真加速比的唯一来源
        core::intraop_serial_timer serial_time(sched);
        // ── 原单线程路径（V1 / 训练链 / 决策器判定不值得并行；逐位不变）──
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
    }

    if (was_3d) {
        return mylib::result<Tensor>::success(output.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(output));
}

mylib::result<Tensor> MaxPoolOperator::backward(const Tensor& grad_output) {
    // D3（P3）门禁收紧：`cached_max_indices_` 为空（= 前向走了 GPU）或输出几何缺失时，
    // 必须**响亮失败**而不是走下面的 `continue` 静默返回全零梯度。
    // 原门禁只看 `cached_input_`，而 `sync_cpu_backward_cache_from_gpu()` 会把 `cached_input_`
    // 填回来（GPU 前向后回退 CPU 反向的必经之路）⇒ 索引表为空也能溜过门禁。
    if (cached_input_.size() == 0 || cached_max_indices_.empty() ||
        out_h_ <= 0 || out_w_ <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "MaxPoolOperator::backward: 未执行前向传播或缓存已失效"
            "（GPU 前向不产出 argmax 索引，需走 backward_gpu_tensor）");
    }

    // 统一为 4D 处理
    const bool was_3d = (cached_input_.ndim() == 3);
    Tensor g_4d = was_3d ? grad_output.unsqueeze(0) : grad_output;

    size_t N = g_4d.dim(0);
    size_t C = g_4d.dim(1);
    size_t out_h = static_cast<size_t>(out_h_);
    size_t out_w = static_cast<size_t>(out_w_);

    // 索引表长度必须与本次回传几何一致：否则下面的 `cached_max_indices_[out_idx]` 会越界读
    // （原实现无任何边界检查）。CPU forward 恒定把它 resize 成 N*C*out_h*out_w，故这里是纯守卫。
    if (cached_max_indices_.size() != N * C * out_h * out_w) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "MaxPoolOperator::backward: 最大值索引缓存长度与梯度形状不一致");
    }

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

// ── MaxPool GPU 前向（P4：2x2 快路径 + 任意 (k,s,p) 通用核）──
//
// ── A3（P4）：门禁由 `k==2 && s==2 && p==0` 放宽为恒真 ──
// 理由（三点，缺一不可）：
//   ① A2 已让本算子对**任意** (kernel, stride, padding) 都有真 GPU 实现（2x2 走快路径、
//      其余走通用核）⇒ 再按配置枚举门禁已无信息量（与 `AvgPoolOperator::gpu_kernel_supported`
//      的同类实现对齐：它自始即 `return true`）。
//   ② 退化输入（H/W 未知、输出几何非正）在 `forward_gpu_impl` 内被**显式拒绝**并返回 failure
//      ⇒ 仍由 `forward_device` 回退 CPU，门禁放宽不会产出错值，只会多一次「尝试后回退」。
//   ③ 旧门禁让 **SPPF 内部池化永远拿不到 GPU 核**：SPPF 固定按
//      `(kernel_size, stride=1, padding=kernel_size/2)` 构造（`sppf_operator.cpp:156/160/164`），
//      `stride==1` 对任何 kernel_size 都不满足 `s==2` ⇒ 1.14.17 那条「SPPF 整链 GPU 驻留前向」
//      在生产链上恒静默回退 CPU（死代码，见 CONTEXT「待完成/已知问题」）。
// ⚠️ 放宽门禁**不动** P3 的两处成果：`forward_device` 成功分支的 D3 缓存失效，以及
// `backward_gpu_tensor` 的 I-1「驻留输出缓存同源」守卫（`bc*oh*ow` 换算在一般几何下已重新核对，
// 见该守卫处注释）。
bool MaxPoolOperator::gpu_kernel_supported() const {
    return true;
}

// GPU 核：输入已在 GPU 缓冲上，输出保持在 GPU（不下载）
//
// ── A1（P4）：形状供源解在本函数内部 ──
// 契约：优先用**本轮输入张量自带**的 shape 解出 H/W（`extract_spatial_shape(const GpuTensor&)`），
// 解不出时沿用 `forward_device` 已填的 `gpu_in_h_/gpu_in_w_`（保持 from_cpu 路径与 P3 的 D2 语义）。
// 输出几何仍由 `derive_out_hw` 单点推导（公式与 CPU `forward` 逐字一致），并把结果写回
// `out_h_/out_w_` —— 它们同时是反向核的 dispatch 组数（`bc*oh*ow`）与 bc 换算的输入。
mylib::result<gpu::GpuTensor> MaxPoolOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    // ① 输入 H/W：本轮张量自带的 shape 优先（GPU→GPU 链上唯一可靠供源，见上）
    {
        size_t h = 0, w = 0;
        if (extract_spatial_shape(input, h, w)) {
            gpu_in_h_ = h;
            gpu_in_w_ = w;
        }
    }
    // ② 输出几何（唯一实现在 derive_out_hw；失败/未知时不猜，直接交调用方回退 CPU）
    derive_out_hw(gpu_in_h_, gpu_in_w_, kernel_size_, stride_, padding_, out_h_, out_w_);
    if (gpu_in_h_ == 0 || gpu_in_w_ == 0 || out_h_ <= 0 || out_w_ <= 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "MaxPool GPU: 输入/输出几何未知或非法（回退 CPU）");
    }

    // ③ 输出 shape：供 GPU→GPU 链的后算子解析几何，也是
    //    `SPPFOperator::sync_cpu_backward_cache_from_gpu` 重建 `Tensor(shape)` 的前提
    //    （该处要求 `copy.has_shape()`，否则整条 sync 直接失败 ⇒ 回退反向不可用）
    std::vector<size_t> out_shape;
    if (input.has_shape() && input.shape().size() == 4) {
        out_shape = {input.shape()[0], input.shape()[1],
                     static_cast<size_t>(out_h_), static_cast<size_t>(out_w_)};
    } else if (input.has_shape() && input.shape().size() == 3) {
        out_shape = {input.shape()[0],
                     static_cast<size_t>(out_h_), static_cast<size_t>(out_w_)};
    }

    // ── A2（P4）：2x2/stride=2/无 padding 走既有快路径；**其余配置走通用核**（mode=0=Max）──
    // 通用核的零有效元素窗口（`padding >= kernel_size` 时必然出现）已在 P3-R/D 中与 CPU 对齐为
    // `0.0f`（`k_pooling_general_glsl` / `k_pooling_general_hlsl` 的 `found` 标志）—— 当时该分支
    // 是零覆盖死码，本轮起由下方 `test_gpu_pooling_general` 的 Max 用例真跑覆盖。
    auto out = (kernel_size_ == 2 && stride_ == 2 && padding_ == 0)
        ? pool_forward_gpu_impl(input, gpu_in_h_, gpu_in_w_, 0u, "MaxPool")
        : pool_forward_general_gpu_impl(
              input, gpu_in_h_, gpu_in_w_,
              static_cast<size_t>(out_h_), static_cast<size_t>(out_w_),
              kernel_size_, stride_, padding_, 0u);
    if (out.ok() && !out_shape.empty()) out.value().set_shape(out_shape);
    return out;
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
    // ── D2（P3）：补齐输出几何，公式与 CPU forward 完全一致 ──
    // **必须放在 run_gpu_forward 之前**（而不是只在下面的 GPU 成功分支里写）：
    // 反向核的 dispatch 组数是 `bc * out_h * out_w`（见下方 backward_gpu_impl/
    // backward_gpu_tensor），fresh 实例上 out_h_/out_w_ 恒为 0 ⇒ 组数为 0 ⇒ 反向
    // 静默返回全零梯度、且返回 success。放在此处可同时覆盖「GPU 成功」与「CPU 回退」两条路径
    //（CPU 回退分支随后用 forward() 覆写同一组值，取值相同，无副作用）。
    derive_out_hw(gpu_in_h_, gpu_in_w_, kernel_size_, stride_, padding_, out_h_, out_w_);

    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        // ── D3（P3）：GPU 前向成功 ⇒ 本层 CPU 反向缓存必须失效 ──
        // 否则「GPU 前向 → sync_cpu_backward_cache_from_gpu() → backward()」这条链会沿用
        // 某个**更早**的 CPU 前向留下的陈旧缓存（本仓已有同类前科：BatchNorm 的
        // 「一次性闩锁」静默陈旧梯度）。
        // MaxPool 的 CPU 反向依赖 argmax 索引，而索引无法从 GPU 缓冲反推 ⇒ 清空后
        // `backward()` 会**响亮失败**（not_initialized），而不是静默返回全零。
        cached_input_ = Tensor();
        cached_max_indices_.clear();
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }
    // CPU 回退：需 CPU 输入
    if (!in.has_cpu()) {
        // ── R1（P4 返工轮）：非 GPU 出口必须一并释放 `gpu_output_cache_`（见下）──
        gpu_output_cache_ = gpu::GpuTensor();
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "MaxPool GPU 回退缺少 CPU 输入");
    }
    auto r = forward(in.cpu);
    if (!r.ok()) {
        gpu_output_cache_ = gpu::GpuTensor();   // R1：同上（本层前向未产出任何 GPU 结果）
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    // ── R1（P4 返工轮）：CPU 回退出口释放 `gpu_output_cache_` ──
    // 缺口（规格门静态论证 + 本轮**实测复现**）：`gpu_output_cache_` 只在本函数上面的**GPU 成功分支**
    //（由 `GpuOperator::run_gpu_forward` 写）被更新，非 GPU 出口原先**既不更新也不清空** ⇒
    // 「本实例曾成功过一次、本轮 GPU 前向失败」时缓存对 =（**本轮新鲜 x**，**上轮陈旧 y**）。
    // P3 的「驻留 y 同源」守卫对这种组合**零区分力**：它的判据是**基数相等**（`y.count == bc*oh*ow`）
    // 而不是**来源同一** —— 只要新旧几何的 y 元素数**恰好相同**（实测构造：`[1,4,4,4]` ⇒ y=16，
    // 随后 `[1,4,5,4]`（H 奇数 ⇒ 快路径拒绝）⇒ `bc*oh*ow = 4*2*2 = 16`，而 dy 也是 16），
    // 尺寸守卫与同源守卫**双双通过** ⇒ 核按 `x[in_idx] == y[out_idx]` 用陈旧 y 定位 argmax
    // ⇒ 新鲜 x 与陈旧 y 恒不相等 ⇒ **success + 全零 dX**（静默错值且不回退 CPU）。
    // 清空后该场景退化为「缺 y 缓存」⇒ `backward_gpu_impl`/`backward_gpu_tensor` 都**响亮失败**
    //（`unavailable`）⇒ 调用方回退 CPU。回归判据：`test_gpu_pooling_backward` 的
    // `maxpool_same_cardinality_stale_output_cache_backward_fails_loudly`（修复前红：全零 dX）。
    // ⚠️ **只清 y、不清 x**：`gpu_input_cache_` 在非 GPU 出口持有的是**本轮新鲜输入**
    //（`run_gpu_forward` 在调核**之前**写入）⇒ 它不是陈旧来源，清掉反而会让「同轮 x 可用」的信息丢失。
    // ⚠️ **不改基类**：`gpu_operator.h` 的 `run_gpu_forward` 一行未动（其语义影响全部算子）。
    //     〔**2026-09-19 补正（池化收口轮 / 任务 B）**：上句**自本轮起为假** —— 基类已改为在
    //      `run_gpu_forward` **入口无条件失效** `gpu_output_cache_`（契约注释见 `gpu_operator.h`），
    //      故本段的三处 `gpu_output_cache_ = gpu::GpuTensor();` **变为冗余**。
    //      **保留**（不作删除）的理由：① 零运行时成本（本处 y 已被基类入口清空时是给空张量赋值）；
    //      ② 它把「本层前向未产出任何 GPU 结果 ⇒ 不得留下上一轮的 y」这条不变量**同时钉在算子自己身上**，
    //      不依赖基类契约（基类由 8 个算子共用、语义可能再变）；
    //      ③ 本段文字是可复现缺陷（`maxpool_same_cardinality_stale_output_cache_backward_fails_loudly`）
    //      的取证记录，删除会让用例的「为什么需要它」失去就近解释。
    //      定位改述（质量门 M-1 修正）：这三处出口**全部位于** `run_gpu_forward` **之后** ⇒ 在基类入口失效之下**均已无用**；保留仅作**纵深防御**（仅覆盖「基类入口失效被移除/弱化」这一退化情形；**不含**将来在 `run_gpu_forward` **之前**早退的新出口 —— 那种出口须在**其自身**处清 y），**不得据此为新出口再添副本**。〕
    gpu_output_cache_ = gpu::GpuTensor();
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

// MaxPool backward GPU 核（旧通道：CPU 梯度进 / CPU 梯度出；由 `GpuOperator::run_gpu_backward` 分派）
//
// ── P4 修复轮：本入口此前**没有任何前置守卫** ──
// 见上方 `check_maxpool_backward_residency` 的取证段（自由函数内部无尺寸守卫、无 y 同源守卫、
// 无几何守卫 ⇒ 整数除零）。补法 = 与 `backward_gpu_tensor` 同码的四条守卫 + I-2 后端门禁。
// ⚠️ 调用方契约（实测核对 `dag_trainer.cpp:659-704`）：本入口的任何 failure 都只被当成
// 「GPU 反向不可用」⇒ `_war` 记录后落 CPU 反向，**不会被当成训练错误**。故两条守卫返回
// `unavailable` / `invalid_argument` 在两侧都安全。
mylib::result<Tensor> MaxPoolOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_inf, "<MaxPool> [DIAG] entering backward_gpu_impl");
    // ① I-2：后端门禁（DX12 上池化反向核数值不可信）
    if (!pooling_gpu_backward_trusted_on_active_backend()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, k_pooling_backward_backend_gate_msg);
    }
    // ② I-3：驻留缓存同源 / 尺寸 / 几何四条守卫（与 `backward_gpu_tensor` 同码）
    if (auto g = check_maxpool_backward_residency(
            gpu_input_cache_, gpu_output_cache_, gpu_in_h_, gpu_in_w_,
            out_h_, out_w_, grad_output.size());
        !g.ok()) {
        return mylib::result<Tensor>::failure(g.error(), g.message());
    }
    return maxpool_backward_gpu_impl(
        grad_output, gpu_input_cache_, gpu_output_cache_,
        gpu_in_h_, gpu_in_w_,
        static_cast<size_t>(out_h_), static_cast<size_t>(out_w_),
        kernel_size_, stride_, padding_);
}

// MaxPool backward GPU 张量核（dX 不出 GPU）
//
// 与 run_gpu_backward 的分工：本入口的 dy 已在 GPU 上、返回值也在 GPU 上，全程零下载
//（无上传、无读回）；run_gpu_backward 保留原样，供 CPU 梯度通道使用。
// 反向所需的两份输入只能来自前向驻留缓存（零重传）：
//   gpu_input_cache_  = 原始输入 x（在窗口内定位等于最大值的那个位置）
//   gpu_output_cache_ = 前向输出 y（窗口最大值本身）
mylib::result<gpu::GpuTensor> MaxPoolOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    // ── I-2（P4 修复轮）：DX12 后端门禁 ──
    // 实测（本机 RTX 5060）DX12 上**所有**池化反向几何都错（含 2x2 无写竞争组，精确 2× 偏差）
    // ⇒ 别用 `(k,s,p)` 分档，按后端拒绝；失败交由 `dag_trainer.cpp:630-632` 记台账后回退 CPU。
    // 只挡反向：前向门禁 `gpu_kernel_supported()` 一行未动。
    if (!pooling_gpu_backward_trusted_on_active_backend()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, k_pooling_backward_backend_gate_msg);
    }
    const size_t n = grad_output.element_count();
    // 与 silu/conv2d/bn 的同名契约校验对齐：`set_host()` 能构造出「有 host、有 element_count、
    // 但无 buffer」的合法对象，放行会让 bind_buffer 拿到空 shared_ptr。
    if (!grad_output.has_gpu_buffer() || n == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "MaxPool backward: grad_output 无有效 GPU 缓冲");
    }
    // 反向输入必须来自前向的 GPU 驻留缓存；缺失则交由调用方回退 CPU
    //
    // ── 〔**2026-09-19 补正（池化收口轮 / 任务 A）**：以下四条内联守卫**已删除**，改为一处调用 ──
    // 本函数原先内联了「缺缓存→unavailable / 几何缺失→unavailable / 尺寸不符→invalid_argument /
    // y 不同源→unavailable」四条守卫，与匿名命名空间的 `check_maxpool_backward_residency`
    // （旧通道 `backward_gpu_impl` 调它）**逐条同码**，同步责任只写在注释里 ⇒ 未来只改一份会让
    // 两条通道对同一状态给出**不同**结论（一条拒绝、一条静默走错值）。
    // 本轮起**唯一实现**是 `check_maxpool_backward_residency`（四条判据的谓词 / 顺序 / 错误码 /
    // 消息逐条与内联版相同，已逐项核对）；本处只保留**本入口专有**的三条前置判据：
    // `ctx.available()` / DX12 后端门禁 / `grad_output` 缓冲有效（它们不是「驻留缓存判据」，
    // 旧通道各有自己的等价前提前置）。
    // ⚠️ **调用点必须在 `bc` 的除法之前**：助手 ②（几何守卫）是 `in_elements / (in_h * in_w)`
    // 整数除零的**唯一**入口守卫（与内联版的相对顺序完全一致）。
    // 下方那段（④ 守卫的机理与 R1/R3/A3 补正）原文保留 —— 它描述的判据未变，
    // 只是**代码位置**从内联移到了助手 ④。
    if (auto g = check_maxpool_backward_residency(
            gpu_input_cache_, gpu_output_cache_, gpu_in_h_, gpu_in_w_,
            out_h_, out_w_, n);
        !g.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(g.error(), g.message());
    }

    // 以下几何量助手已校验，此处重新取出供分配 / push constant 使用（取值同上）
    const size_t in_h = gpu_in_h_;
    const size_t in_w = gpu_in_w_;
    const size_t oh = static_cast<size_t>(out_h_);
    const size_t ow = static_cast<size_t>(out_w_);
    const size_t in_elements = gpu_input_cache_.element_count();
    const size_t bc = in_elements / (in_h * in_w);
    // ── 〔补正（任务 A）〕此处原为「尺寸守卫」（`bc == 0 || bc*oh*ow != n`）与
    //    「驻留输出缓存同源守卫」（`gpu_output_cache_.element_count() != bc*oh*ow`）两条内联 if。
    //    两条均已并入 `check_maxpool_backward_residency` 的 ③ / ④，**断言与错误码一字未改**。〕
    // ── 驻留输出缓存「同源」守卫（P3-R / B，**防护性 guard-only**）──
    // 机理（**推理链，未在生产链上复现**）：`GpuOperator::run_gpu_forward`（`gpu_operator.h:78`，`72f1faea` 时点；现为 `:95`）
    // **先**写 `gpu_input_cache_ = gpu_in`、**后**在 `:81`（`72f1faea` 时点；现为 `:98`）调 `forward_gpu_impl`；而
    // `gpu_output_cache_` **只在成功分支**（`:85`，`72f1faea` 时点；现为 `:102`）写，失败既不清也不置空
    // ⇒「本实例曾成功过一次、本次 GPU 前向失败」时缓存对 =（**本轮新鲜 x**，**上轮陈旧 y**）。
    // 反向核按 `x[in_idx] == y[out_idx]` 用 y 定位窗口最大值 ⇒ 陈旧 y 与新鲜 x 几乎不相等
    // ⇒ **一次原子加都不执行 ⇒ 返回 success 而 dX 全零**；若陈旧 y 元素数小于 `bc*oh*ow`，
    // 核内 `y[out_idx]` 还是**越界读**。而 `dag_trainer.cpp:570-625` 会把 success 的结果
    // `store_gpu_authoritative` + `continue` ⇒ 全零梯度成为**权威值且不回退 CPU**。
    // 上面的 `bc*oh*ow != n` 守卫拦不住它：那条只比较 **dy 与几何**，不校验 y 的来源。
    // 本守卫只校验「y 的元素数是否等于本次几何下的 y 应有元素数」——2x2 快路径产出的 y
    // 元素数恒等于 `bc*out_h_fast*out_w_fast`，而 even 输入下它与 `bc*oh*ow` 同值
    //（`(in-2)/2+1 == in/2`）⇒ **对合法同源流程零误报**，只会拦下不同源的缓存对。
    // 〔**2026-09-19 补正（P4 返工轮 / R1/R6）**：上句末「**只会拦下不同源的缓存对**」**已被实测证伪** ——
    //   本守卫的判据是**基数相等**（`y.element_count() == bc*oh*ow`），**不是来源同一**。实测构造
    //（同一 `(2,2,0)` 实例：`[1,4,4,4]` 成功 ⇒ y=16；随后 `[1,4,5,4]`（H 奇数）⇒ CPU 回退，
    //   而 `derive_out_hw` 已把 `out_h_/out_w_` 写成 2/2 ⇒ `bc*oh*ow = 16`，dy 亦 16）会让本守卫
    //   与尺寸守卫**双双通过** ⇒ 核用陈旧 y 定位 argmax ⇒ **success + 全零 dX**（用例
    //   `maxpool_same_cardinality_stale_output_cache_backward_fails_loudly`，修复前红）。
    //   ⇒ 该组合已改由 R1 处置：`MaxPoolOperator::forward_device` 的非 GPU 出口清 `gpu_output_cache_`
    //   （本守卫在此处退化为「缺 y 缓存」而响亮失败）；本守卫自身仍是**纵深防御**，也**同样**覆盖
    //   `MaxPoolOperator::backward_gpu_impl` 这条旧通道。〕
    // 【P4 / A3 补正】门禁放宽后 y 还多了一个来源：**通用前向核**（任意 k/s/p）。它产出的
    // y 元素数恒为 `bc*out_h_*out_w_`，而 `out_h_/out_w_` 正是 A1 在本轮 `forward_gpu_impl`
    // 内由 `derive_out_hw` 写入、并被下方 `bc*oh*ow` 复用的同一对值 ⇒ 一般几何下本条守卫
    // 依旧「对合法同源流程零误报」。`bc` 的推导 `in_elements/(in_h*in_w)` 在一般几何下同样
    // 是**精确**除法：`element_count` 恒为形状之积，而 `in_h/in_w` 取自同一形状的最后两维 ⇒
    // 商恰为 B*C（形状与元素数不自洽时商被截断，但那种输入会先被 `bc == 0` 或
    // `input.element_count() % in_spatial != 0` 的守卫拦下）。
    // 〔**2026-09-19 补正（P4 返工轮 / R3 同源）**：`input.element_count() % in_spatial != 0` 这条守卫
    // **只存在于前向核**（`pooling_operator.cpp:116` 的 2x2 快路径与 `:189` 的通用核；本文件行号随时点漂移）——
    // 它**不构成反向侧的保护**。反向侧当时只有 `bc == 0 || bc*oh*ow != n`；且 `bc` 本身由
    // `element_count/(in_h*in_w)` 算出 ⇒ 「几何缺失（`in_h == 0`）」时**先整数除零**，那条守卫根本轮不到。
    // 现行处置：两条入口前置**几何守卫**（`check_maxpool_backward_residency` / 同名的 AvgPool 助手，
    // 见本文件上方「反向入口共享守卫」段）。〕
    // 不可达时的处置方向是**回退 CPU 反向**（`unavailable` = 本层 GPU 路径不可用），
    // 与相邻两条「缺前向 GPU 缓存」守卫同码，便于调用方统一判据。
    // 与 AvgPool 的**语义不对称**（已核实）：AvgPool 的反向核只绑 [0]=dy、[1]=dx，
    // **不绑** `gpu_output_cache_` ⇒ 本守卫**只适用 MaxPool**，不移植到 AvgPool。
    // 〔**2026-09-19 补正（池化收口轮 / 任务 A + 任务 B）**：上面这一整段机理与判据**原文保留**，
    //   但其对应的 `if`（`gpu_output_cache_.element_count() != bc*oh*ow`）**已从本函数删除** ——
    //   唯一实现在本文件上方匿名命名空间的 `check_maxpool_backward_residency` ④（本函数与旧通道
    //   `backward_gpu_impl` 现在调**同一个助手**）；判据、错误码（`unavailable`）与消息原文均未改。
    //   同时**任务 B** 把 `gpu_output_cache_` 的失效点搬回了**所有者**
    //   （`GpuOperator::run_gpu_forward` 入口无条件失效，见 `gpu_operator.h` 的契约注释）⇒
    //   本段原文第 3-4 行「`gpu_output_cache_` **只在成功分支**（`:85`）写，**失败既不清也不置空**」（该 `:85` 为原文所引，`72f1faea` 时点；现为 `:102`）
    //   **自本轮起为假**（失败分支的 y 现在恒为空张量，「本轮新鲜 x + 上轮陈旧 y」这一缓存对
    //   在基类层面已被排除）。原文保留以存史；判据 ④ 本身**继续保留**作为纵深防御，因为
    //   **绕过 `run_gpu_forward`** 的前向路径（如 `MaxPoolOperator::forward()` 这条纯 CPU 口 ——
    //   SPPF 的 CPU 前向正是直接调 `mp1_/mp2_/mp3_->forward(...)`）**仍不受**基类入口失效的约束。〕
    // dx 必须预置零（散射式反向：未被任何窗口命中的位置要保持 0）
    // P2 存储一致性守卫：dy 与前向输入缓存 dtype 不一致（混合链）⇒ 回退 CPU；
    // 一致时反向轴 = dy dtype（dx/zeros/dy 分配与着色器变体同轴，OFF 恒 fp32）
    if (gpu_input_cache_.has_gpu_buffer() &&
        grad_output.dtype() != gpu_input_cache_.dtype()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "MaxPool backward GPU: dy 与前向输入缓存存储精度不一致，回退 CPU");
    }
    const gpu::GpuDType bdt = grad_output.dtype();
    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, in_elements, LayoutKind::image, bdt)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    std::vector<float> zeros(in_elements, 0.0f);
    gpu_dx.set_host(zeros, LayoutKind::image);
    {
        // T-P2：批内零预置上传是 batch_io_up 热点（pool_bwd_dx_zero）——关批再传（P1C 同型），
        // 上传落批外；end_batch 不计 flush（flush 仅 download 路径）。
        auto* disp = ctx.dispatcher();
        const bool was_batching = disp && disp->is_batching();
        if (was_batching) disp->end_batch_submit();
        {
            diagnostics::upload_site_scope site("pool_bwd_dx_zero");
            if (!ctx.upload_to_gpu(gpu_dx)) {
                if (was_batching) disp->begin_batch();
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, ctx.last_error());
            }
        }
        if (was_batching) disp->begin_batch();
    }
    // 归还「dX 不出 GPU」契约：预置零用的 host 镜像用完即弃。
    // `host_data_` 的定义本就是「可选 CPU 镜像：仅上传/读回时填充，GPU 常驻缓存时可为空」，
    // 而 silu/conv2d/bn 三个算子的 backward_gpu_tensor 返回的 dx **都没有** host 镜像
    //（它们的反向核会写满 dx，无需预置零）。池化是第一个需要预置零的算子：若保留这个镜像，
    // 同一接口在四个算子上就返回**不同构**的对象，下游按 `has_host()` 分流的逻辑会被误导。
    // 真要读回时 `download_from_gpu` 会自行 resize 重建镜像，故此处清空无副作用。
    gpu_dx.host_data().clear();
    if (gpu_input_cache_.has_shape()) {
        gpu_dx.set_shape(gpu_input_cache_.shape());
    } else if (grad_output.has_shape() && grad_output.shape().size() == 4) {
        gpu_dx.set_shape({grad_output.shape()[0], grad_output.shape()[1], in_h, in_w});
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_maxpool_backward_glsl,
            gpu::shaders::k_maxpool_backward_fp16_glsl,
            gpu::shaders::k_maxpool_backward_hlsl,
            gpu::shaders::k_maxpool_backward_fp16_hlsl,
            "maxpool_backward",
            ctx.backend() == rhi::backend_type::directx12, bdt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(in_h),
        static_cast<uint32_t>(in_w),
        static_cast<uint32_t>(bc),
        static_cast<uint32_t>(kernel_size_),
        static_cast<uint32_t>(stride_),
        static_cast<uint32_t>(padding_),
        static_cast<uint32_t>(oh),
        static_cast<uint32_t>(ow)
    };
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
        {3, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "MaxPool backward 着色器设置失败");
    }
    // 绑定顺序与 maxpool_backward_gpu_impl 完全一致：dy=0, x=1, y=2, dx=3
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_input_cache_.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_output_cache_.buffer(), rhi::descriptor_type::storage_buffer);
    // binding 3 = dx：gather 核按元素 float 写入（每线程独写）⇒ 结构化视图、非 raw
    disp->bind_buffer(3, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    // gather 线程映射：每**输入**元素一线程（非 bc*oh*ow）
    auto dr = disp->dispatch_global(static_cast<uint32_t>(bc * in_h * in_w), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "MaxPool backward 调度失败: " + dr.error_message);
    }
    // dX 不下载：直接返回 GPU 缓冲
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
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

    // ── T4c：算子内并行宽度由「负载/规模感知决策器」给出（按输出行切分，与 MaxPool
    //    同构；论证见本文件「pooling 算子内多线程内核」段）。提示 <= 1 时整段不询问
    //    决策器、直接走下面的原单线程循环（C1 零开销面）──
    core::intraop_decision sched;
    {
        const int hint = static_cast<int>(core::intraop_subtasks());
        if (hint > 1) {
            const long long rows = static_cast<long long>(N) * static_cast<long long>(C) *
                                   static_cast<long long>(out_h);
            core::intraop_work_desc wd;
            wd.kind = core::intraop_op_kind::pooling;
            // 归一化工作量 = 输出元素数 × k*k（每次输出要扫的窗口元素）
            wd.work_units = rows * static_cast<long long>(out_w) *
                            static_cast<long long>(k) * static_cast<long long>(k);
            wd.total_units = rows;
            wd.hint = hint;
            sched = core::decide_intraop(wd);
        }
    }
    const int row_blocks = sched.blocks;

    if (row_blocks >= 2) {
        PoolRowBlockCtx ctx;
        ctx.in = in_data;
        ctx.out = out_data;
        ctx.max_idx = nullptr;   // AvgPool 不产 argmax
        ctx.C = C;
        ctx.H = H;
        ctx.W = W;
        ctx.out_h = out_h;
        ctx.out_w = out_w;
        ctx.k = static_cast<int>(k);
        ctx.s = static_cast<int>(s);
        ctx.p = static_cast<int>(p);
        ctx.rows = static_cast<long long>(N) * static_cast<long long>(C) *
                   static_cast<long long>(out_h);
        ctx.blocks = row_blocks;
        core::run_intraop_decided(sched, /*block_hint=*/0, &pooling_row_block, &ctx);
    } else {
        core::note_intraop_decision(sched);   // 拒绝路径记账（hint <= 1 时 sched 保持缺省、不计）
        // T4c：单线程成本采样（hint>1 才计时；V1 零开销）——决策器算真加速比的唯一来源
        core::intraop_serial_timer serial_time(sched);
        // ── 原单线程路径（V1 / 训练链 / 决策器判定不值得并行；逐位不变）──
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
    }

    if (was_3d) {
        return mylib::result<Tensor>::success(output.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(output));
}

mylib::result<Tensor> AvgPoolOperator::backward(const Tensor& grad_output) {
    // D3（P3）门禁收紧：输出几何缺失时必须响亮失败。
    // 修好 D2 之后 `out_h_/out_w_` 在 GPU 链上已由 forward_device 补齐，此门禁是把
    // 「D2 万一没修好」的形态从**静默全零**变成**响亮失败**（`bc`/`out_h` 为 0 时下面
    // `grad_out_data[...]` 会按 0 宽索引，产出全零梯度且返回 success）。
    if (cached_input_.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "AvgPoolOperator::backward: 未执行前向传播或缓存已失效");
    }
    if (out_h_ <= 0 || out_w_ <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "AvgPoolOperator::backward: 输出几何缺失（未执行前向传播）");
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
    // ── D2（P3）：补齐输出几何，公式与 CPU forward 完全一致 ──
    // **必须放在 run_gpu_forward 之前**，对 AvgPool 尤其关键：通用前向核自己就把
    // out_h_/out_w_ 当参数（见下方 forward_gpu_impl 的 `pool_forward_general_gpu_impl(...,
    // static_cast<size_t>(out_h_), static_cast<size_t>(out_w_), ...)`），fresh 实例上恒为 0
    // ⇒ out_elements = 0 ⇒ `allocate_gpu_tensor` 拒绝 0 元素 ⇒ **非 2x2 的通用前向核在
    // fresh 实例上恒静默回退 CPU**（只在 GPU 成功分支里赋值无法修好这一条，那时核已跑完）。
    // 同时它也修掉反向核的 `bc = size / (out_h*out_w)` 除零。
    derive_out_hw(gpu_in_h_, gpu_in_w_, kernel_size_, stride_, padding_, out_h_, out_w_);

    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        // ── D3（P3）：GPU 前向成功 ⇒ 本层 CPU 反向缓存失效 ──
        // 与 MaxPool 的**语义不对称**（已核实）：AvgPool 的 CPU 反向不需要 argmax，
        // 只依赖 `cached_input_` 的 ndim/dims 与 `out_h_/out_w_` ⇒ 清空后
        // `sync_cpu_backward_cache_from_gpu()` 会重新取回一次，CPU 反向**可用且正确**
        //（而 MaxPool 在同一条链上是响亮失败）。清空的目的是不沿用更早那次 CPU 前向的陈旧输入。
        cached_input_ = Tensor();
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }
    // ── R1（P4 返工轮）取证结论：本函数**有意不做** MaxPool 那样的 y 缓存清理 ──
    // 取证（逐行核对，非推断）：`AvgPoolOperator` 的**两条**反向通道都**不绑定**前向输出缓存：
    //   · 旧通道 `avgpool_backward_gpu_impl`（本文件上方）的绑定是 [0]=dy、[1]=dx，只按几何把 dy
    //     均匀摊回窗口；
    //   · 新通道 `AvgPoolOperator::backward_gpu_tensor` 同为 [0]=dy、[1]=dx。
    // ⇒ 「用陈旧 y 定位 argmax ⇒ success + 全零 dX」这条缺口对 AvgPool **不适用**（无 argmax、也不读 y）
    // ⇒ 此处**零改动**（不为与 MaxPool 对称而引入无意义的缓存清零；那会白白丢掉一条可用的
    //   「同轮 x 可用」信息）。
    // MaxPool 侧的对应处置见 `MaxPoolOperator::forward_device` 的 R1 段；两条反向入口的守卫见
    // `check_avgpool_backward_residency`（与 MaxPool 的**有意不对称**：不要求输入缓存存在）。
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

// AvgPool backward GPU 核（旧通道）
//
// ── P4 修复轮：本入口此前同样没有任何前置守卫 ──
// 实测（探针，GL 后端）：冷实例（`out_h_ == out_w_ == 0`）调用 `run_gpu_backward` 使进程
// **CRASHED** —— `avgpool_backward_gpu_impl` 内的 `size() / (out_h * out_w)` 是整数除零（#DE）。
// 补法 = 几何 + dy/几何自洽两条守卫（`check_avgpool_backward_residency`，与
// `AvgPoolOperator::backward_gpu_tensor` 同码，去掉「必须有输入缓存」以不误拒正确路径）
// + I-2 后端门禁。
mylib::result<Tensor> AvgPoolOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_inf, "<AvgPool> [DIAG] entering backward_gpu_impl");
    // ① I-2：后端门禁（DX12 上池化反向核数值不可信）
    if (!pooling_gpu_backward_trusted_on_active_backend()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, k_pooling_backward_backend_gate_msg);
    }
    // ② I-3：几何 / dy 尺寸守卫（缺前者 = 自由函数整数除零）
    if (auto g = check_avgpool_backward_residency(
            gpu_input_cache_, gpu_in_h_, gpu_in_w_, out_h_, out_w_, grad_output.size());
        !g.ok()) {
        return mylib::result<Tensor>::failure(g.error(), g.message());
    }
    return avgpool_backward_gpu_impl(
        grad_output, gpu_in_h_, gpu_in_w_,
        static_cast<size_t>(out_h_), static_cast<size_t>(out_w_),
        kernel_size_, stride_, padding_);
}

// AvgPool backward GPU 张量核（dX 不出 GPU）
//
// 与 MaxPool 的差别：AvgPool 反向**不需要**前向输出缓存（无 argmax），核内只按几何把
// dy 均匀摊回窗口 ⇒ 绑定只有 [0]=dy、[1]=dx 两个（与 avgpool_backward_gpu_impl 同序）。
// 前向输入缓存仍然要求存在：它是「本层前向确实走过 GPU」的证据，也是 in_elements/bc 的
// 权威来源（避免拿调用方给的形状凭空推算）。
// 〔**2026-09-19 补正（池化收口轮 / 任务 A）**：本入口的「几何 + dy/几何自洽」两条**内联守卫已删除**，
//   改为调用匿名命名空间的 `check_avgpool_backward_residency`（= 旧通道 `backward_gpu_impl` 用的同一个）；
//   「输入缓存必须存在」那条**保留内联**（它是本入口专有前提，助手刻意不含 ⇒ 见该助手的〔任务 A〕补正）。
//   两处判据因此**只剩一处实现**。〕
mylib::result<gpu::GpuTensor> AvgPoolOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    // ── I-2（P4 修复轮）：DX12 后端门禁（同 MaxPool；实测 AvgPool 反向在 DX12 上同为精确 2× 偏差）
    if (!pooling_gpu_backward_trusted_on_active_backend()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, k_pooling_backward_backend_gate_msg);
    }
    const size_t n = grad_output.element_count();
    if (!grad_output.has_gpu_buffer() || n == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "AvgPool backward: grad_output 无有效 GPU 缓冲");
    }
    if (!gpu_input_cache_.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "AvgPool backward GPU: 缺少前向 GPU 输入缓存");
    }
    // ── 〔**2026-09-19 补正（池化收口轮 / 任务 A）**：以下两条内联守卫**已删除**，改为调用助手 ──
    // 原先此处内联了「几何缺失→unavailable」与「`bc == 0 || bc*oh*ow != n`→invalid_argument」两条，
    // 与匿名命名空间的 `check_avgpool_backward_residency`（旧通道 `backward_gpu_impl` 调它）
    // **判据等价**（谓词等价性逐条论证见该助手的〔任务 A〕补正段）⇒ 本轮改为调用同一助手。
    // 上面那条「缺前向 GPU 输入缓存」**保留**：它是**本入口专有前提**（dX 的分配依据是
    // `gpu_input_cache_.element_count()`），助手刻意不含它（旧通道不绑 x）⇒ 不是双份判据。
    // ⚠️ 相对顺序与内联版一致：① 缺缓存 → ② 几何 → ③ dy 与几何自洽。
    // ⚠️ 调用点必须在 `bc` 的除法之前（助手的**几何**守卫（= 上方〔任务 A〕补正段所列 ①）是整数除零的入口守卫）。
    if (auto g = check_avgpool_backward_residency(
            gpu_input_cache_, gpu_in_h_, gpu_in_w_, out_h_, out_w_, n);
        !g.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(g.error(), g.message());
    }

    // 以下几何量助手已校验，此处重新取出供分配 / push constant 使用（取值同上）
    const size_t in_h = gpu_in_h_;
    const size_t in_w = gpu_in_w_;
    const size_t oh = static_cast<size_t>(out_h_);
    const size_t ow = static_cast<size_t>(out_w_);
    const size_t in_elements = gpu_input_cache_.element_count();
    const size_t bc = in_elements / (in_h * in_w);

    // P2：本入口只读 dy、写 dx（不绑 x/y）⇒ 轴 = dy dtype（dx/zeros 随轴，OFF 恒 fp32）
    const gpu::GpuDType bdt = grad_output.dtype();
    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, in_elements, LayoutKind::image, bdt)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    std::vector<float> zeros(in_elements, 0.0f);
    gpu_dx.set_host(zeros, LayoutKind::image);
    {
        // T-P2：同 MaxPool——关批再传零预置，避免 batch_io_up（pool_bwd_dx_zero）
        auto* disp = ctx.dispatcher();
        const bool was_batching = disp && disp->is_batching();
        if (was_batching) disp->end_batch_submit();
        {
            diagnostics::upload_site_scope site("pool_bwd_dx_zero");
            if (!ctx.upload_to_gpu(gpu_dx)) {
                if (was_batching) disp->begin_batch();
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, ctx.last_error());
            }
        }
        if (was_batching) disp->begin_batch();
    }
    // 同 MaxPool：预置零用的 host 镜像用完即弃，保持与 silu/conv2d/bn 的返回对象同构
    gpu_dx.host_data().clear();
    if (gpu_input_cache_.has_shape()) {
        gpu_dx.set_shape(gpu_input_cache_.shape());
    } else if (grad_output.has_shape() && grad_output.shape().size() == 4) {
        gpu_dx.set_shape({grad_output.shape()[0], grad_output.shape()[1], in_h, in_w});
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_avgpool_backward_glsl,
            gpu::shaders::k_avgpool_backward_fp16_glsl,
            gpu::shaders::k_avgpool_backward_hlsl,
            gpu::shaders::k_avgpool_backward_fp16_hlsl,
            "avgpool_backward",
            ctx.backend() == rhi::backend_type::directx12, bdt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(in_h),
        static_cast<uint32_t>(in_w),
        static_cast<uint32_t>(bc),
        static_cast<uint32_t>(kernel_size_),
        static_cast<uint32_t>(stride_),
        static_cast<uint32_t>(padding_),
        static_cast<uint32_t>(oh),
        static_cast<uint32_t>(ow)
    };
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "AvgPool backward 着色器设置失败");
    }
    // 绑定顺序与 avgpool_backward_gpu_impl 完全一致：dy=0, dx=1
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
                      rhi::descriptor_type::storage_buffer);
    // binding 1 = dx：gather 核按元素 float 写入（每线程独写）⇒ 结构化视图、非 raw
    disp->bind_buffer(1, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    // gather 线程映射：每**输入**元素一线程（非 bc*oh*ow）
    auto dr = disp->dispatch_global(static_cast<uint32_t>(bc * in_h * in_w), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "AvgPool backward 调度失败: " + dr.error_message);
    }
    // dX 不下载：直接返回 GPU 缓冲
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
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
