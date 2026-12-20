// elementwise_add_operator.cpp - 逐元素相加算子实现
//
// 语义：out[i] = sanitize(a[i] + b[i])，sanitize 把 NaN / ±inf 置 0（与 shader 逐行一致）
// - forward        ：单输入退化为逐元素 sanitize（保持 OperatorBase 契约可用）
// - forward_multi  ：两输入逐元素加（元素数必须一致）
// - forward_device ：**硬失败**（I2）：本算子是多输入算子，单输入的设备入口无从推断
//                    "另一个加数"；不 override 会静默返回 sanitize(a)（形状对、值错），
//                    故直接以 invalid_argument 失败，提示改走 forward_multi_device
// - backward       ：add 对单条输入支路的梯度 = grad_output 本身
// - backward_multi ：两条输入支路梯度均为 grad_output（各一份独立副本，避免共享同一张量）
// - forward_multi_device：设备感知入口。设备一致性契约（"前层与后层同设备"）：
//   GPU 分支优先共享前层 GPU 缓冲、缺则自行上传一次、输出 GPU 数据；
//   CPU 分支与之对称，优先 CPU 数据、缺则自行下载一次、输出 CPU 数据
// - add_gpu        ：静态 GPU 助手（GPU 缓冲进、GPU 缓冲出，全程不出 GPU）
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - GLSL / HLSL 双份 shader（DX12 用原生 HLSL，不经翻译器）
// - 无 setup()：本类型无超参，registry 构造即可用（与 silu / concat 等一致）

#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/shaders/elementwise_add_shader.h"
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace AI::neural_network::operators {

namespace {

// 与 shader 语义一致的非有限值防护（CPU 路径必须与 GPU 逐元素同结果，否则对拍会红）
inline float sanitize(float v) {
    return (std::isnan(v) || std::isinf(v)) ? 0.0f : v;
}

// T8 诊断（MYLIB_C2F_BWD_TRACE=3）：非 dst 版 add_gpu 的分配段耗时，供 dst 版统一打点
//（dst 版本身无分配段，恒 0）。仅诊断用，缺省不读时钟。
thread_local double g_t8_add_alloc_ms = 0.0;

} // anonymous namespace

mylib::result<Tensor> ElementwiseAddOperator::forward(const Tensor& input) {
    Tensor out(input.shape());
    for (size_t i = 0; i < out.size(); ++i) {
        out.data()[i] = sanitize(input.data()[i]);
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> ElementwiseAddOperator::forward_multi(
    const std::vector<Tensor>& inputs) {
    if (inputs.size() != 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 需要恰好 2 个输入");
    }
    if (inputs[0].size() != inputs[1].size()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 两输入元素数不一致");
    }
    Tensor out(inputs[0].shape());
    for (size_t i = 0; i < out.size(); ++i) {
        out.data()[i] = sanitize(inputs[0].data()[i] + inputs[1].data()[i]);
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> ElementwiseAddOperator::backward(const Tensor& grad_output) {
    // y = a + b 对任一支路的偏导均为 1，故上游梯度原样传回
    return mylib::result<Tensor>::success(grad_output);
}

mylib::result<std::vector<Tensor>> ElementwiseAddOperator::backward_multi(
    const Tensor& grad_output) {
    // 两条输入支路梯度均为 grad_output 本身；各拷一份独立张量（下游会就地累加梯度，
    // 共享同一份会互相污染）
    std::vector<Tensor> out;
    out.reserve(2);
    out.push_back(grad_output);
    out.push_back(grad_output);
    return mylib::result<std::vector<Tensor>>::success(std::move(out));
}

// ==============================================================================
// GPU 多输出常驻反向：y = a + b 对任一支路的偏导均为 1，两支路梯度都是传入梯度本身
// 成功路径零分配、零 dispatch——两份 GpuTensor 经 share_buffer() 共享同一底层 buffer。
//
// 为什么共享不会互污（与 CPU 版深拷贝的语义差异及等价性论证）：
// - CPU 版 backward_multi 深拷贝两份，是因为 CPU 侧下游存在**就地累加**路径
//   （元素写回原张量），共享同一份会让两条支路的梯度互相覆盖。
// - GPU 侧则不存在任何原地写梯度缓冲的路径（已 grep 全分支核实：neural_network 下
//   无 clip/sanitize 类原地核，backward 各 dispatch 中 grad_output 恒以只读输入
//   binding 绑定，c2f 的 sanitize_grad_gpu 也是 add_gpu(g, zero) 函数式）：
//   trainer 的全部 GPU 梯度累加走本类静态助手 add_gpu(prev, part)
//   （dag_trainer.cpp:1552/1579，bwd_gpu_multi 块）——分配全新 out 缓冲、两输入
//   只读；首次写入 store_gpu_authoritative（dag_trainer.cpp:1595）后，后续对该
//   上游梯度的累加同样经 add_gpu 分配新缓冲，只读旧值。
// - 等价性：下游对 part 的全部消费（add_gpu 只读加数、store 共享保活、下载回读）
//   均为只读，两份共享同一缓冲与两份独立拷贝产出的上游梯度数值逐位一致。
// ==============================================================================

mylib::result<std::vector<gpu::GpuTensor>>
ElementwiseAddOperator::backward_gpu_multi_tensor(const gpu::GpuTensor& grad_output) {
    // ── 守卫（前缀 "ElementwiseAdd backward"）──
    auto& ctx = compute::compute_context::instance();
    // 1. GPU 上下文不可用
    if (!ctx.available()) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::unavailable, "ElementwiseAdd backward: GPU 上下文不可用");
    }
    // 2. 传入梯度必须持 GPU 缓冲且非空（元素数为 0 无梯度可传）
    if (!grad_output.has_gpu_buffer() || grad_output.element_count() == 0) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::invalid_argument,
            "ElementwiseAdd backward: grad_output 未持 GPU 缓冲或元素数为 0");
    }
    // 成功路径：两份 share_buffer（buffer/element_count/layout/shape/dtype 全随源，
    // 不拷 host 数据）——零分配、零 dispatch
    std::vector<gpu::GpuTensor> out;
    out.reserve(2);
    out.push_back(grad_output.share_buffer());
    out.push_back(grad_output.share_buffer());
    return mylib::result<std::vector<gpu::GpuTensor>>::success(std::move(out));
}

mylib::result<gpu::GpuTensor> ElementwiseAddOperator::add_gpu(
    const gpu::GpuTensor& a, const gpu::GpuTensor& b) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "ElementwiseAdd: GPU 上下文不可用");
    }
    if (!a.has_gpu_buffer() || !b.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 输入缺少 GPU 缓冲");
    }
    const size_t n = a.element_count();
    if (n == 0 || b.element_count() != n) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 元素数不匹配");
    }
    // P2 存储一致性守卫：双操作数 dtype 必须一致（着色器变体按单轴选择，
    // 混合 dtype = 静默按错误布局读）⇒ 明确失败，调用方回退 CPU（边界自动转换）
    if (a.dtype() != b.dtype()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ElementwiseAdd: 双操作数存储精度不一致，回退 CPU");
    }

    gpu::GpuTensor out;
    {
        const char* tr_e = std::getenv("MYLIB_C2F_BWD_TRACE");
        const bool tr3 = (tr_e != nullptr && tr_e[0] == '3' && tr_e[1] == '\0');
        // 仅在 TRACE=3 时读时钟：缺省路径无 steady_clock 计时开销（env 仍按每调用读纪律读取）
        std::chrono::steady_clock::time_point ta0{};
        if (tr3) ta0 = std::chrono::steady_clock::now();
        const bool ok = ctx.allocate_gpu_tensor(out, n, a.layout(), a.dtype());
        if (tr3) {
            g_t8_add_alloc_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - ta0).count();
        }
        if (!ok) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }
    // 形状/shader/绑定/调度全在 dst 重载里（与 in-place 路径同一实现，避免两份漂移）
    return add_gpu(a, b, out);
}

mylib::result<gpu::GpuTensor> ElementwiseAddOperator::add_gpu(
    const gpu::GpuTensor& a, const gpu::GpuTensor& b, gpu::GpuTensor& dst) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "ElementwiseAdd: GPU 上下文不可用");
    }
    if (!a.has_gpu_buffer() || !b.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 输入缺少 GPU 缓冲");
    }
    const size_t n = a.element_count();
    if (n == 0 || b.element_count() != n) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 元素数不匹配");
    }
    if (a.dtype() != b.dtype()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ElementwiseAdd: 双操作数存储精度不一致，回退 CPU");
    }
    // T8 dst 守卫：目标缓冲必须已就位且与操作数同轴（元素数/存储精度），
    // 不满足即 failure —— 绝不静默改回「新分配」（那会让 in-place 开关假生效）。
    if (!dst.has_gpu_buffer() || dst.element_count() != n) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ElementwiseAdd: 目标缓冲未就位或元素数不一致（dst 需预分配）");
    }
    if (dst.dtype() != a.dtype()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ElementwiseAdd: 目标缓冲存储精度与操作数不一致");
    }
    // 形状随 a 传播（逐元素加不改变形状）；调用方据此解析 B/C/H/W
    // （in-place 时 dst 即 a，形状相同，重复设置为幂等）
    if (a.has_shape()) dst.set_shape(a.shape());

    // T8 诊断（MYLIB_C2F_BWD_TRACE=3）：add_gpu 四段计时（alloc/shader/bind/dispatch），
    // 用于定位 c2f 反向「每 dispatch 录制 1.36ms」的去向；缺省（未设/≠3）零行为变化。
    // alloc 段取非 dst 版的分配耗时（dst 版本身无分配，g_t8_add_alloc_ms 恒 0）。
    const char* tr_e = std::getenv("MYLIB_C2F_BWD_TRACE");
    const bool tr3 = (tr_e != nullptr && tr_e[0] == '3' && tr_e[1] == '\0');
    std::chrono::steady_clock::time_point t_v{}, t_s1{}, t_b1{};
    if (tr3) t_v = std::chrono::steady_clock::now();

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_elementwise_add_glsl,
            gpu::shaders::k_elementwise_add_fp16_glsl,
            gpu::shaders::k_elementwise_add_hlsl,
            gpu::shaders::k_elementwise_add_fp16_hlsl,
            "elementwise_add",
            ctx.backend() == rhi::backend_type::directx12, a.dtype());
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
            mylib::error_code::internal_error, "ElementwiseAdd 着色器设置失败");
    }
    if (tr3) t_s1 = std::chrono::steady_clock::now();
    // a/b 为 const&：bind_buffer 只借用 shared_ptr 的地址做描述符写入与保活快照，
    // 不修改指针本身，故 const_cast 安全（与 channel_slice_operator.cpp 同写法）
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(a.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(b.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &dst.buffer(), rhi::descriptor_type::storage_buffer);
    if (tr3) t_b1 = std::chrono::steady_clock::now();

    auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "ElementwiseAdd 调度失败: " + dr.error_message);
    }
    if (tr3) {
        const auto t_d1 = std::chrono::steady_clock::now();
        const auto ms = [](auto x, auto y) {
            return std::chrono::duration<double, std::milli>(y - x).count();
        };
        std::fprintf(stderr,
                     "[c2f-add-trace] n=%llu alloc=%.3f shader=%.3f bind=%.3f disp=%.3f batch=%d\n",
                     static_cast<unsigned long long>(n), g_t8_add_alloc_ms, ms(t_v, t_s1),
                     ms(t_s1, t_b1), ms(t_b1, t_d1), (disp && disp->is_batching()) ? 1 : 0);
        std::fflush(stderr);
    }
    // 返回缓冲共享视图（**不 move dst**：in-place 调用方的驻留槽必须保留缓冲）
    return mylib::result<gpu::GpuTensor>::success(dst.share_buffer());
}

mylib::result<gpu::ComputeOutput> ElementwiseAddOperator::forward_device(
    const gpu::ComputeInput& /*in*/) {
    // 硬失败点（I2）：本算子是多输入算子（恰好 2 个输入），单输入的设备入口无从推断
    // "另一个加数"。OperatorBase 的默认 forward_device 会退化为 forward(in.cpu)，
    // 而本算子的单输入 forward 语义是"逐元素 sanitize" —— 那会静默产出形状对、值错的
    // success 结果且不留日志，让路由失误变成难查的错值。故这里显式失败：错误码用
    // invalid_argument（契约违反），而不是 unavailable（那条留给"GPU 上下文不可用"）。
    // 正确的设备侧入口是 forward_multi_device（下方的恰好 2 输入硬校验）。
    return mylib::result<gpu::ComputeOutput>::failure(
        mylib::error_code::invalid_argument,
        "ElementwiseAdd: 本算子需恰好 2 个输入，单输入设备入口不可用，请走 forward_multi_device");
}

mylib::result<gpu::ComputeOutput> ElementwiseAddOperator::forward_multi_device(
    const std::vector<gpu::ComputeInput>& inputs) {
    if (inputs.size() != 2) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 需要恰好 2 个输入");
    }
    auto& ctx = compute::compute_context::instance();
    // 【与 ConcatOperator 的偏差：GPU 侧判定】多输入算子 ConcatOperator::forward_multi_device 的
    // 约定是"非全 GPU 输入则整体回退 CPU"；本算子刻意不照搬：它与姊妹**叶子原语**
    // ChannelSliceOperator::forward_device 同契约，want_gpu 只看「设备=RHI 且 ctx 可用」，
    // GPU 分支里缺 GPU 数据的输入由本层上传一次（与 GpuOperator::run_gpu_forward 一致）。
    // 理由：若这里要求输入已在 GPU，"前层仍是 CPU 路径"时本层只会退回 CPU，
    // C2f 子链的 GPU 覆盖率会被每次前层回退吃掉，而上传一次的开销远小于整层 CPU 计算。
    bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available();
    // P2-4（R-Q 审计）：两输入皆 GPU 时前置校验 dtype 一致（对齐 concat :602 / 本算子
    // add_gpu :143 后置拒绝）—— 不一致直接落下方 CPU 回退路径（下载重算），避免
    // GPU 分支中途失败语义含糊。仅两源皆 GPU 才可比；单侧 GPU 走自传 target_dt 无冲突。
    if (want_gpu && inputs[0].has_gpu() && inputs[1].has_gpu() &&
        inputs[0].gpu.dtype() != inputs[1].gpu.dtype()) {
        want_gpu = false;
    }
    if (!want_gpu) {
        // CPU 分支的**对称语义**（"cpu 同理"）：优先取 CPU 数据；该输入只有 GPU 数据时，
        // 本层自行下载一次转成 CPU Tensor，一路传 CPU 数据（照 ConcatOperator 的回退写法）。
        // 只有两个源都没有数据才算非法输入。
        // T-P3-2：含 GPU 输入的下载记入回退台账（设备=RHI 却落 CPU 时尤其重要）。
        {
            bool any_gpu = false;
            for (const auto& in : inputs) {
                if (in.has_gpu()) { any_gpu = true; break; }
            }
            if (any_gpu) {
                diagnostics::note_gpu_fallback(
                    "elementwise_add",
                    "forward_multi_device !want_gpu → CPU 分支（含 GPU 输入下载）");
            }
        }
        std::vector<Tensor> cpu_inputs;
        cpu_inputs.reserve(inputs.size());
        for (const auto& in : inputs) {
            if (in.has_cpu()) {
                cpu_inputs.push_back(in.cpu);
            } else if (in.has_gpu()) {
                gpu::GpuTensor copy = in.gpu.share_buffer();
                if (!ctx.download_from_gpu(copy)) {
                    return mylib::result<gpu::ComputeOutput>::failure(
                        mylib::error_code::internal_error,
                        "ElementwiseAdd CPU 回退: GPU 输入下载失败");
                }
                Tensor t;
                if (copy.has_shape() && !copy.shape().empty()) {
                    t = Tensor(copy.shape());
                } else {
                    // 无形状信息时退化为元素数一维张量（形状不影响逐元素加的结果）
                    t = Tensor({copy.host_data().size()});
                }
                std::copy(copy.host_data().begin(), copy.host_data().end(), t.data());
                cpu_inputs.push_back(std::move(t));
            } else {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument,
                    "ElementwiseAdd: 输入既无 CPU 数据也无 GPU 缓冲");
            }
        }
        auto r = forward_multi(cpu_inputs);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), inputs[0].layout));
    }

    // 输入准备：GPU 输入 → 共享缓冲（零传输）；CPU 输入 → 本层上传一次
    // （与 GpuOperator::run_gpu_forward 的"前层 CPU → 本层自传"约定一致）
    // P2：自传存储取「已在 GPU 的输入 dtype」（保证双操作数一致），两侧皆 CPU
    // 时随精度状态（OFF 恒 fp32 零变化）
    gpu::GpuDType target_dt = ctx.active_dtype();
    for (const auto& in : inputs) {
        if (in.has_gpu()) { target_dt = in.gpu.dtype(); break; }
    }
    std::vector<gpu::GpuTensor> gpu_inputs(inputs.size());
    for (size_t k = 0; k < inputs.size(); ++k) {
        const auto& in = inputs[k];
        if (in.has_gpu()) {
            gpu_inputs[k] = in.gpu.share_buffer();
        } else if (in.has_cpu()) {
            if (!ctx.allocate_gpu_tensor(gpu_inputs[k], in.cpu.size(), in.layout,
                                         target_dt)) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::internal_error, ctx.last_error());
            }
            gpu_inputs[k].set_host(in.cpu.values(), in.layout);
            if (in.cpu.ndim() > 0) {
                std::vector<size_t> shape(in.cpu.shape().begin(), in.cpu.shape().end());
                gpu_inputs[k].set_shape(shape);
            }
            {
                diagnostics::upload_site_scope site("elem_add_from_cpu");
                if (!ctx.upload_to_gpu(gpu_inputs[k])) {
                    return mylib::result<gpu::ComputeOutput>::failure(
                        mylib::error_code::internal_error, ctx.last_error());
                }
            }
        } else {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "ElementwiseAdd: 输入既无 GPU 缓冲也无 CPU 数据");
        }
    }

    auto g = add_gpu(gpu_inputs[0], gpu_inputs[1]);
    if (!g.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(g.error(), g.message());
    }
    // 形状/布局语义：逐元素加不改变形状，结果与第一个输入同形同布局
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::gpu_result(g.value(), inputs[0].layout));
}

} // namespace AI::neural_network::operators
