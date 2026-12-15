// conv2d_operator.h - 卷积算子声明
// 提供 Conv2dOperator 类声明，继承 OperatorBase 接口
//
// 设计说明（有状态可训练）：
// - 内建 weight/bias 两个 Parameter，卷积实现为 im2col + core::gemm
// - weight 形状 [out_channels, in_channels*k*k]，bias 形状 [out_channels]
// - 结构参数（in/out_channels、kernel/stride/padding）经构造或 setup 提供
// - 输入为单样本 [C,H,W]（NCHW），输出 [Cout,Hout,Wout]
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/intraop_parallel.h"   // intraop_block_fn / intraop_op_kind
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <memory>
#include <vector>
#include <random>

namespace AI::neural_network::operators {

// T8 / S1-b：conv2d continuation 的**不透明**前向句柄（定义在 .cpp）。
// 只有本算子能构造/解读它；调用方按下面的自由函数取「块数 / 块体 / 保活 / 失败旗标」。
class Conv2dAsyncForward;

// 卷积算子（正方形卷积核，具备 GPU 快路径）
class Conv2dOperator : public OperatorBase, public gpu::GpuOperator {
public:
    // 默认构造：参数为空，需经 setup 或带参构造设置结构
    Conv2dOperator();

    // 直接指定结构参数构造（分配权重/偏置参数）
    Conv2dOperator(size_t in_channels, size_t out_channels,
                   size_t kernel_size, size_t stride, size_t padding);

    ~Conv2dOperator() override = default;

    // 从算子配置读取结构参数并分配参数张量
    mylib::result<void> setup(const OperatorConfig& config);

    // 前向传播：im2col -> gemm -> +bias
    mylib::result<Tensor> forward(const Tensor& input) override;

    // ==========================================================================
    // T8 / S1-b：continuation 前向（**新增入口**，`forward()` 一行不改）
    // ==========================================================================
    // 为什么必须是独立入口而不拆 `forward()`（方案 §6.6 F1）：`C2fOperator::run_chain`
    // 是 `result = op->forward(result.value())` 逐个子算子串行调用并**立即使用返回值**，
    // `SPPFOperator::forward` 同理。若 `forward()` 返回「未算完」，复合算子立刻读到
    // 未写完的 Tensor。而 V2 图里 conv2d 的绝大多数调用恰恰来自复合算子 ⇒ continuation
    // 只能给「叶子算子、值直接进 router」的形态用。
    // 附带的结构性好处：V1 与复合算子**物理上走不到**新代码 ⇒ C1 位级不变不是纪律，
    // 是结构保证，不需要任何 flag。
    //
    // 两段式契约：
    //   · `begin_forward_async(input)`：在**持本算子守卫**的线程上调用。它做形状校验、
    //     按负载/规模决策器定块数、并把「序」所需的一切（输入、col 缓冲、输出缓冲的所有权）
    //     从算子成员里 **move 进返回的句柄**。返回 nullptr ⇒ 调用方走原 `forward()`
    //     （单线程/复合算子/V1 语义完全不变）。
    //   · 块体跑完后调 `finish_forward_async(handle)`：把输出缓冲 move 回一个 Tensor 返回，
    //     并把 col 缓冲**归还到算子的空缓冲复用链**（见 .cpp 的 kColPoolMax 注释）。
    //
    // @note `begin_forward_async` 用的决策不预留同步执行器的在飞额度
    //       （`decide_intraop(desc, /*reserve_quota=*/false)`），额度由 continuation 的
    //       弹性份额统一发放 —— 否则两套账会互相挤占同一批池线程。
    std::shared_ptr<Conv2dAsyncForward> begin_forward_async(const Tensor& input);

    // 收：输出 Tensor（失败时 !ok() 且 message 说明原因）。
    mylib::result<Tensor> finish_forward_async(std::shared_ptr<Conv2dAsyncForward> handle);

    // 反向传播：计算 dw/db，col2im 回传 dx
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 参数列表（weight、bias）
    const std::vector<Parameter*>& parameters() override;

    // 获取算子类型
    std::string type() const override;

    // 参数初始化（He 初始化，对 ReLU）
    mylib::result<void> init_params(std::mt19937& rng) override;

    // 序列化/反序列化（结构参数，不含权重——权重走参数接口）
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

    // ── GPU 快路径 ──
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

    // T-P1A Prologue：批前预热权重驻留（委托 ensure_params_on_gpu；version 未变零字节）
    void warm_prologue_params(LayoutKind layout) override;

    // T-P1B Epilogue：批尾下载 pending 的 dW/db 并累加到 Parameter（无 pending 则 no-op）
    void flush_param_grads_to_parameters() override;

    // N3：收集/完结（配合全网一次 multi 下载，fence 3N→3）
    void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
    void finish_pending_param_grads(bool ok) override;

    // T-P1B：丢弃尚未 readback 的 GPU 参数梯度（GPU 失败回退 CPU 前调用）
    void clear_pending_param_grads() override;

    // 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，见 GpuOperator 基类注释）
    bool sync_cpu_backward_cache_from_gpu() override;

    // GPU 张量反向（dX 不出 GPU）；参数梯度写 GPU scratch（T-P1B，批尾 flush 读回）
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;

    // 置脏 GPU 权重驻留缓存（权重被绕过 Parameter::dec_inplace 直接改写后调用）
    void invalidate_gpu_param_cache() { gpu_params_valid_ = false; }

    // 结构参数公开访问（供融合算子等复合算子读取卷积结构）
    size_t get_in_channels() const { return in_channels_; }
    size_t get_out_channels() const { return out_channels_; }
    size_t get_kernel_size() const { return kernel_size_; }
    size_t get_stride() const { return stride_; }
    size_t get_padding() const { return padding_; }

protected:
    bool gpu_kernel_supported() const override;
    mylib::result<gpu::GpuTensor> forward_gpu_impl(const gpu::GpuTensor& input) override;
    mylib::result<Tensor> backward_gpu_impl(const Tensor& grad_output) override;

    // 已配置结构参数访问
    size_t in_channels() const { return in_channels_; }
    size_t out_channels() const { return out_channels_; }
    size_t kernel_size() const { return kernel_size_; }
    size_t stride() const { return stride_; }
    size_t padding() const { return padding_; }

private:
    // 分配权重/偏置参数（带参构造或 setup 中调用）
    void allocate_params(size_t in_channels, size_t out_channels,
                         size_t kernel_size, size_t stride, size_t padding);

    // GPU 权重驻留：检查版本号/尺寸/dtype，未变则复用缓存（零重传），变化则重传
    // P2：dtype = 权重缓存存储精度（随链路——前向传 input.dtype()，Prologue 预热传
    // active_dtype()，OFF 轨恒 fp32）；ON 轨缓存为 packed fp16（上传边界由
    // compute_context::upload_to_gpu 转换），主权重仍 fp32 + version 机制不动。
    mylib::result<void> ensure_params_on_gpu(
        LayoutKind layout, gpu::GpuDType dtype = gpu::GpuDType::fp32);

    // GEMM 前向路径：im2col + tiled GEMM（大输入时使用）
    mylib::result<gpu::GpuTensor> forward_gpu_gemm_impl(
        const gpu::GpuTensor& input, int IC, int OC, int K, int S, int P,
        int H, int W, int OH, int OW, size_t B);

    // im2col 变换：将输入特征图展开为列矩阵，供 GEMM 使用
    static void im2col(
        const float* data_im, int channels, int height, int width,
        int ksize_h, int ksize_w, int pad_h, int pad_w,
        int stride_h, int stride_w,
        float* data_col, int col_h, int col_w);

    // col2im 逆变换：将梯度列矩阵还原为特征图
    static void col2im(
        const float* data_col, int channels, int height, int width,
        int ksize_h, int ksize_w, int pad_h, int pad_w,
        int stride_h, int stride_w,
        float* data_im);

    // 基于 cached_input_（非空）重建 im2col 列缓存 cached_col_（越界防护：空输入不填充）
    void build_cached_col_();

    // T8 / S1-b：空 col 缓冲复用链（continuation 下「一算子一份缓存」不变量被打破：
    // 帧 A 的块还在池里跑时，帧 B 会立刻进入同一算子 ⇒ 每帧各持一份 col）。
    // 不设复用链的话，@640 每帧都要新建 ~7.4MB 的 col（3 帧 ≈ 22MB/秒的分配释放抖动）。
    // 链上限 `kColPoolMax = 3`（= max_concurrent_frames 缺省），取用时按 capacity 匹配
    // 最近的一份。只在 continuation 路径上使用；`forward()` 完全不碰它（C1）。
    static constexpr size_t kColPoolMax = 3;
    std::vector<core::aligned_vector<float>> col_pool_;
    core::aligned_vector<float> take_col_buffer(size_t need);
    void give_col_buffer(core::aligned_vector<float>&& buf);

    // ── P2-D（2026-10-21）：CPU 反向缓存 half 存储（门控=compute::fp16_storage，
    //    即既有 TrainConfig::autocast 经 precision_scope 置位；C1b 零新增配置键）──
    // 约定（存储 half、计算 fp32——路线 A 同构，C4）：
    //   OFF 轨（autocast=0 缺省）= cache_half_=false，half 字恒空，新路径
    //     零触达、与改前位级一致（C1）；
    //   ON 轨 = **只 half 化 cached_col_**（最大缓冲，CPU backward 唯一数据源）：
    //     col 打包为 packed half 字（每 uint32 存 2 元素，布局同 core/fp16.h
    //     pack_half2x16；RNE 单源、F16C 快路径与标量对拍）后**真释放** fp32 数据
    //    （置空赋值归还容量——clear() 只置 size=0 不还容量）。
    //     收益窗口（如实）=「前向完成 → backward 开始」的驻留期：col 从 4E_col
    //     降到 2E_col（省一半）；但 backward 期间仍会 unpack 出瞬态 fp32 col
    //     缓冲（4E_col），故 backward 窗口峰值可能仍高于 OFF 轨（详见开发手册
    //     conv2d_operator.md §5.4/§5.5）。backward 入口 unpack 到 fp32 临时缓冲后
    //     GEMM/colT/db 全 fp32 计算（C4）。
    //   范围裁决（如实，不假装收益）：
    //     · cached_input_ 不 half 化——其 fp32 数据是 im2col 重建源
    //       （build_cached_col_）与 GPU 重传源（backward GPU upload），Tensor 无
    //       「保形状释数据」机制，words 会是纯开销 ⇒ 本刀保留 fp32、不存 words；
    //     · dy 不 half 化——grad_output 是 backward 入参（瞬态），非算子自有
    //       缓存，无持久缓冲可 half 化；round-trip 仿真不省内存且仅注入舍入误差
    //       ⇒ 删除，dy 参与计算恒 fp32（与 C2/C4 一致）。
    // dW/dB 累加、BN、optimizer 均不进本刀（C3/C4 不动）。
    bool cache_half_ = false;   // 本缓存是否 half 存储（填充点置位；GPU 填充点亦置，防陈旧）
    core::aligned_vector<uint32_t> cached_col_words_;    // cached_col_ 的 half 字（ON 轨唯一 col 存储）

    size_t in_channels_ = 0;    // 输入通道数
    size_t out_channels_ = 0;   // 输出通道数
    size_t kernel_size_ = 0;    // 卷积核边长（正方形 k×k）
    size_t stride_ = 1;         // 卷积步长
    size_t padding_ = 0;        // 零填充（单边）

    Parameter weight_;          // 权重 [out, in*k*k]
    Parameter bias_;            // 偏置 [out]
    std::vector<Parameter*> parameters_;  // 参数指针列表

    Tensor cached_input_;       // 缓存前向输入 [N,C,H,W] 或 [C,H,W]
    core::aligned_vector<float> cached_col_;  // im2col 缓冲 [N * Cin*k*k * Hout*Wout]
    int out_h_ = 0;             // 输出高
    int out_w_ = 0;             // 输出宽
    size_t cached_batch_n_ = 1; // 缓存的 batch 大小

    // 可选 bias 初始化值（由 OperatorConfig::has_bias_init 驱动，如 YOLOv8 分类头 -4.595）
    bool has_bias_init_ = false;
    float bias_init_value_ = 0.0f;

    // GPU 权重驻留缓存（权重/偏置常驻 GPU，仅版本号或尺寸变化时重传）
    gpu::GpuTensor gpu_weight_cache_;
    gpu::GpuTensor gpu_bias_cache_;
    uint64_t gpu_params_version_ = 0;   // 缓存对应的权重版本号
    bool gpu_params_valid_ = false;     // 缓存是否有效

    // T-P1B：参数梯度 GPU scratch（批内不 download；Epilogue flush 时统一读回累加）
    gpu::GpuTensor gpu_pending_dw_;
    gpu::GpuTensor gpu_pending_db_;
    bool has_pending_param_grads_ = false;
};

} // namespace AI::neural_network::operators

// ==============================================================================
// T8 / S1-b：continuation 句柄的**访问自由函数**（定义在 conv2d_operator.cpp）
// ==============================================================================
// 为什么用自由函数而不是把 `Conv2dAsyncForward` 定义到头文件：句柄里含
// `core::aligned_vector<float>` / `Tensor` / `std::atomic` 等重头，而**调用方只有引擎**
// （parallel_inference_engine.cpp）。前向声明 + 访问器既保住封装，也避免这里成为算子头
// 的编译负担；同时也让「谁能碰 continuation 内部」在类型层面就到 `Conv2dOperator`
// 为止（V1 / 复合算子物理上拿不到）。
//
// 命名空间留在 `operators`（本文件既有命名空间）：这些函数要用 `conv2d_operator.cpp`
// 匿名命名空间里的 `conv_col_block`，从 `core` 命名空间**无法**非限定引用它；
// 放到 `core` 还会让 core 层反向依赖 operators 层。
namespace AI::neural_network::operators {

// T8 / S1-b：continuation 的块体上下文（**不透明**，定义在 .cpp）。
// 它从 `Conv2dAsyncForward` 里摊出块体要的裸指针/形状；与句柄分开是因为：
//   · 块体签名是 C 风格 `void(*)(void*, int, int)`（`core::intraop_block_fn`），
//     不能带类型；
//   · 块任务与 on_complete 用**不同的** shared_ptr 保活（一个是 ctx、一个是句柄），
//     分开更不容易误用。
class Conv2dAsyncBlockCtx;

// 本次要切的块数（>= 2）
int conv2d_async_blocks(const std::shared_ptr<Conv2dAsyncForward>& h);

// 由句柄造块体上下文（返回非空即成功；块体只读它，故可安全跨线程共享）。
std::shared_ptr<Conv2dAsyncBlockCtx> conv2d_make_block_ctx(
    const std::shared_ptr<Conv2dAsyncForward>& h);

// 块体上下文 → `void*`（交给 `core::run_intraop_blocks_async` 的 ctx 形参）。
// 调用方**必须**把同一个 `conv2d_make_block_ctx` 的 shared_ptr 作为 ctx_hold 传下去，
// 否则块任务可能读到已释放的上下文。
void* conv2d_block_ctx_raw(const std::shared_ptr<Conv2dAsyncBlockCtx>& ctx);

// ── P0-3：块数口径回写（`ctx->blocks` 必须 == 执行器实际授予的块数）──────────
// 块体按 `units*b/blocks` 均分工作单元，分母是 `ctx->blocks`；执行器只跑块号
// `[0, granted)`。若 `ctx->blocks` 仍是决策器的 `want > granted` ⇒ 末尾
// `[granted, want)` 段的行单元永远无人计算 ⇒ **输出静默截断**。
// 调用方在**提交任何块之前**、于调用线程调用本函数一次（形参是最终授予块数）。
// 签名与 `core::intraop_grant_fn` 一致，可直接作为 `on_grant` 传入。
void conv2d_block_ctx_set_blocks(void* raw, int granted_blocks);

// 块体入口（签名与 `core::intraop_block_fn` 一致）
void conv2d_async_block_entry(void* ctx, int begin, int end);

// 失败旗标（块内 gemm 失败会置位；引擎据此把节点判失败）
const std::atomic<bool>& conv2d_async_failed(const std::shared_ptr<Conv2dAsyncForward>& h);

} // namespace AI::neural_network::operators