// gpu_operator.h - GPU 算子基类（内嵌分发层）
//
// 职责：
// - 提供"设备一致性 + 最少传输"的通用 GPU 输入准备模板（run_gpu_forward）：
//     前层 GPU → 共享 buffer（零传输）；前层 CPU → 本层自行上传（1 次）
// - 持有双通道缓存：gpu_input_cache_ / gpu_output_cache_（供反向与读回）
// - 由具体 GPU 算子多继承（OperatorBase + GpuOperator），override 其核接口
//
// 接口契约（子类实现）：
// - gpu_kernel_supported() : 本算子是否提供 GPU 核（默认 false）
// - forward_gpu_impl()     : GPU 核（输入已持 GPU buffer，返回 GPU 输出，不下载）
//
// 设计约束：
// - 不注入 OperatorBase 抽象层；仅作为可复用模板辅助（RK：多层抽象纯净）
// - CPU 回退由具体算子 forward_device 内决定（各算子掌握自身 shape 知识）
// - 全程 mylib::result，不抛异常

#pragma once

#include "mylib/result.hpp"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/gpu/compute_io.h"

namespace AI::neural_network::gpu {

// GPU 算子基类（内嵌分发层模板）
class GpuOperator {
public:
    virtual ~GpuOperator() = default;

    // 目标设备（由执行结构体在构建时设置，见方案 1.2）
    void set_compute_device(compute::compute_device d) { device_ = d; }
    compute::compute_device compute_device() const { return device_; }

    // 是否应走 GPU 快路径：设备=RHI && 本算子有核 && GPU 可用
    bool gpu_enabled() const {
        return device_ == compute::compute_device::RHI
            && gpu_kernel_supported()
            && compute::compute_context::instance().available();
    }

    // 通用 GPU 输入准备 + 核执行（具体算子 forward_device 内部调用）
    // @param in 设备感知输入（GPU→共享 buffer；CPU→本层自传上传，1 次）
    // @return success: 持有 GPU 缓冲的输出；failure: GPU 路径不可用，调用方回退 CPU
    //
    // ── `gpu_output_cache_` 契约（池化收口轮 / 任务 B：不变量放回**所有者**处）──
    // **`gpu_output_cache_` 仅在本函数成功返回后被写入；入口即无条件失效**
    // ⇒ 消费方可将**失败分支**留下的 `gpu_output_cache_` 视为**未定义**
    //   （本实现的入口失效使它实际恒为空张量，但契约只承诺「不得读」）。
    // 为什么必须在入口失效：本函数有 **5 个失败出口**（`!gpu_enabled()` / allocate 失败 /
    // upload 失败 / 无输入数据 / `forward_gpu_impl` 失败），而 y 只在成功分支末尾的 `gpu_output_cache_ = out.value()`（`7b0ef389` 时点 `:102`）写 ⇒
    // 出口逐一打补丁既易漏又不可证（且只覆盖本基类的调用者，不覆盖绕过本函数的前向）；
    // 入口一处失效用一个动作覆盖全部 5 个出口。
    // 成功路径随后**覆写** y ⇒ 对本轮成功的调用**零副作用**；旧 y 缓冲的释放时点由
    // 「下一次成功赋值」提前到「本次入口」，批处理链对该 buffer 的保活由
    // `compute_shader.h` 的 `bound_storage_buffer_owners_` 强引用负责，与本缓存无关。
    // ⚠️ **不经本函数的前向不受此不变量保证**（勿据「y 非空」假定「本轮产出」处处成立）：
    // ① `MaxPoolOperator::forward()`（纯 CPU 前向，SPPF 的 CPU 链直接调它）**已实测**可留下**上一轮**的 y；
    // ② `C2fOperator::forward_device` 的 `!want_gpu` 早退、③ `ConvBnSiLUOperator` 训练态子链委托
    // 则**从不调用** `run_gpu_forward` ⇒ 其本缓存不由本函数写入（② 实例 y 恒空；**不受保证**，非「必留陈旧 y」）。
    mylib::result<GpuTensor> run_gpu_forward(const ComputeInput& in) {
        gpu_output_cache_ = GpuTensor();   // 入口失效：失败分支的 y ⇒ 未定义（见上方契约）
        if (!gpu_enabled()) {
            return mylib::result<GpuTensor>::failure(
                mylib::error_code::unavailable, "GPU 路径不可用");
        }
        auto& ctx = compute::compute_context::instance();

        // 1) 最低传输的准备输入：复用前层或自传上传
        GpuTensor gpu_in;
        if (in.has_gpu()) {
            gpu_in = in.gpu.share_buffer();          // 前层 GPU 输出，零传输
        } else if (in.has_cpu()) {
            // P2：from_cpu 自传是链路入口之一 ⇒ 存储随精度状态（OFF 恒 fp32 逐位不变；
            // ON 为 packed fp16，upload 内部转换，方案 §3.3 转换收口①）
            if (!ctx.allocate_gpu_tensor(gpu_in, in.cpu.size(), in.layout,
                                         ctx.active_dtype())) {
                return mylib::result<GpuTensor>::failure(
                    mylib::error_code::internal_error, ctx.last_error());
            }
            gpu_in.set_host(in.cpu.values(), in.layout);
            // 传递形状信息（供 BN 等需要 B/C/H/W 的算子使用）
            if (in.cpu.ndim() > 0) {
                std::vector<size_t> shape(in.cpu.shape().begin(), in.cpu.shape().end());
                gpu_in.set_shape(shape);
            }
            {
                // T-P2：批内 from_cpu 自传站点分桶（batch_io_up 审计）
                diagnostics::upload_site_scope site("run_gpu_fwd");
                if (!ctx.upload_to_gpu(gpu_in)) {
                    return mylib::result<GpuTensor>::failure(
                        mylib::error_code::internal_error, ctx.last_error());
                }
            }
        } else {
            return mylib::result<GpuTensor>::failure(
                mylib::error_code::invalid_argument, "无输入数据");
        }

        gpu_input_cache_ = gpu_in;   // 缓存输入（供反向 / 回退读回）

        // 2) 执行 GPU 核
        auto out = forward_gpu_impl(gpu_in);
        if (!out.ok()) return out;

        // 3) 缓存 GPU 输出（不下载，后层按需共享）
        gpu_output_cache_ = out.value();
        return out;
    }

    // ── T-P1A Prologue：批前参数驻留预热（begin_batch **之前**调用）──
    // 无参算子默认 no-op；带 GPU 权重缓存的算子（Conv2d/Dense）override 调
    // ensure_params_on_gpu（version 未变则 0 字节）；复合算子（C2f/SPPF/CBS）
    // override 以递归预热带参子算子。
    // 失败不参与控制流：Compute 段 forward/backward 内的 ensure 仍会再试，与改前一致。
    // use_gpu==false 时训练器不调用 ⇒ 纯 CPU 路径零行为变化。
    virtual void warm_prologue_params(LayoutKind /*layout*/) {}

    // ── T-P1B Epilogue：参数梯度批尾 readback（end_batch_submit **之后**调用）──
    // Compute 段契约：GPU 反向把 dW/db（BN 的 gamma/beta 梯度等）**只写 GPU scratch**，
    // 批内禁止为参数梯度调 download_from_gpu（否则首次下载即 flush，把整段 backward 拆碎）。
    // 本钩子在批尾统一下载 scratch 并 `add_grad_inplace` 累加到 Parameter（纯累积、不除
    // batch）；无 pending 的算子 no-op。复合算子（C2f/SPPF/CBS）override 递归子算子。
    // C1：某层 GPU 反向失败 ⇒ 不设 pending、该层走纯 CPU 累加；其它已驻留层的 pending
    // 不受影响（由 clear_pending_param_grads 在失败回退前只清本层子树）。
    // use_gpu==false 时训练器不调用 ⇒ 纯 CPU 路径零行为变化。
    virtual void flush_param_grads_to_parameters() {}

    // ── N3 Epilogue 批量 readback：先收集 pending 张量指针，再由调用方一次 multi 下载 ──
    // 相比逐算子 flush_param_grads_to_parameters（每张量一次三段 fence），
    // 全网收集后走 download_from_gpu_multi 可把 fence 从 3N 降为 3（DX12）。
    // collect：把本层（复合含子树）仍 pending 的 GPU 梯度张量指针追加到 out（稳定成员地址）。
    // finish：multi 下载成功后累加进 Parameter 并清 pending；ok=false 时丢弃 pending
    //（与逐算子 flush 失败路径「本步该层梯度丢弃」一致）。
    virtual void collect_pending_param_grads(std::vector<GpuTensor*>& /*out*/) {}
    virtual void finish_pending_param_grads(bool /*ok*/) {}

    // ── T-P1B：丢弃本层（复合算子含子树）尚未 readback 的 GPU 参数梯度 ──
    // 用途：GPU 反向中途失败、调用方回退纯 CPU backward 之前调用，
    // 避免「部分子算子已 pending + 随后 CPU 再累加」造成双重累加。
    // 默认 no-op（无参算子）。
    virtual void clear_pending_param_grads() {}

    // 供 CPU 回退时从本层 GPU 输入读回 CPU 镜像（调用方掌握 shape 语义）
    const GpuTensor& gpu_input_cache() const { return gpu_input_cache_; }
    const GpuTensor& gpu_output_cache() const { return gpu_output_cache_; }

    // ── P2 反向链存储精度锚（fp16/fp32 混合精度，方案 §10 P2；public：DAGTrainer
    //    反向入口的 dy 预传与本算子 backward_gpu_tensor 必须取同一锚）──
    // 反向的 dy/dx/权重缓存必须同一存储精度（着色器变体按单轴选择）。
    // 锚 = 前向 GPU 输入缓存的 dtype（驻留时，保证与前向链一致）；
    // 无驻留（前向走了 CPU / 尚无缓存）时取当前精度状态 active_dtype()。
    // OFF 轨（autocast=0）两分支均返回 fp32 ⇒ 全部消费点与改前逐位一致（C1）。
    GpuDType backward_anchor_dtype() const {
        if (gpu_input_cache_.has_gpu_buffer()) return gpu_input_cache_.dtype();
        return compute::compute_context::instance().active_dtype();
    }

    // ── CPU 反向缓存按需取回（lazy 方案，最少传输）──
    // DAG 训练器在「GPU backward 失败 → 回退 CPU backward」前调用：
    // 若本算子前向走了 GPU（cached_input_ 等 CPU 反向缓存为空）、且本层 GPU 输入缓存
    // 持有 GPU buffer，则从 GPU buffer 取回一次填充 CPU 反向缓存，供 CPU backward 使用。
    // 严格语义：仅在真正回退 CPU backward 时才发生这一次下载；GPU backward 成功路径不触发。
    // 默认实现返回 true（算子无需 CPU 反向缓存同步）。返回 false 表示无法取回（CPU 回退不安全）。
    virtual bool sync_cpu_backward_cache_from_gpu() { return true; }

    // ── backward GPU 入口（与 forward_device 对称）──
    // 输入 grad_output（CPU），输出 grad_input（CPU Tensor）
    mylib::result<Tensor>
    run_gpu_backward(const Tensor& grad_output) {
        if (!gpu_enabled()) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::unavailable, "GPU backward 路径不可用");
        }
        return backward_gpu_impl(grad_output);
    }

    // ── backward GPU 张量入口（与 run_gpu_backward 并存，职责分离）──
    // grad_output 已在 GPU 上时使用：全程不出 GPU，返回 GPU 上的 dX。
    // T-P1B：参数梯度（权重/偏置/BN 的 gamma,beta）**不再**核内下载——只写 GPU
    // scratch 成 pending，由 Epilogue 的 flush_param_grads_to_parameters 批尾读回
    // （见该钩子契约）。反向所需的输入只能来自前向的 gpu_input_cache_（零重传）；
    // 缺失时由子类返回 unavailable，交由调用方回退 CPU。
    // ⚠️ 本入口**不经过** gpu_enabled()/compute_device() 门（与 run_gpu_forward/run_gpu_backward
    // 不对称）：只由各 override 自检 ctx.available()。故 Task 4 若漏了给算子
    // set_compute_device(RHI)，症状会是「前向失败、反向却照跑」——不是前向那样的干净回退。
    // 默认不实现 → 调用方回退 CPU 路径。
    // （不复用 run_gpu_backward：它绑定 CPU 张量边界，走它会强制一次上传+下载）
    virtual mylib::result<GpuTensor> backward_gpu_tensor(const GpuTensor& /*grad_output*/) {
        return mylib::result<GpuTensor>::failure(
            mylib::error_code::unavailable, "算子无 GPU 张量反向实现");
    }

    // 多输出 GPU 常驻反向：单输入梯度进、按输入数拆成多份 GPU 梯度出。
    // 多输入算子（concat/elementwise_add 等）覆写；默认失败→调用方回退 CPU backward_multi。
    // 契约：返回 vector.size() 必须与前向输入数一致；各 GpuTensor 已持 GPU 缓冲、不下载。
    virtual mylib::result<std::vector<GpuTensor>> backward_gpu_multi_tensor(
        const GpuTensor& /*grad_output*/) {
        return mylib::result<std::vector<GpuTensor>>::failure(
            mylib::error_code::unavailable, "算子无 GPU 多输出反向实现");
    }

protected:
    // 子类是否提供 GPU 核
    virtual bool gpu_kernel_supported() const { return false; }

    // 子类 GPU 核：输入已持 GPU 缓冲，返回新 GPU 输出（不下载）
    // 无 GPU 核的算子（默认）返回 failure
    virtual mylib::result<GpuTensor> forward_gpu_impl(const GpuTensor& /*input*/) {
        return mylib::result<GpuTensor>::failure(
            mylib::error_code::unavailable, "算子无 GPU 核实现");
    }

    // 子类 GPU backward 核（默认不实现，回退 CPU）
    virtual mylib::result<Tensor> backward_gpu_impl(const Tensor& /*grad_output*/) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "算子无 GPU backward 核实现");
    }

    compute::compute_device device_ = compute::compute_device::CPU;  // 目标设备
    GpuTensor gpu_input_cache_;   // 本层 GPU 输入缓存（前层 GPU 输出共享）
                                  // ⚠️ 可能被旧通道反向的输入补传改写（见 silu 的
                                  // backward_gpu_impl 驻留缓存重传），Task 4/5 不要把它当纯前向产物读
    GpuTensor gpu_output_cache_;  // 本层 GPU 输出缓存（dispatch 成功，不下载）
                                  // 不变量「非空 ⇒ 本轮前向产出」由 `run_gpu_forward` 的
                                  // **入口失效 + 成功分支写入**共同保证（见该函数上方契约）；
                                  // 绕过 `run_gpu_forward` 的前向路径不在该保证内。
};

} // namespace AI::neural_network::gpu