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
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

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

    // ── P2-D（2026-10-21）：CPU 反向缓存 half 存储（门控=compute::fp16_storage，
    //    即既有 TrainConfig::autocast 经 precision_scope 置位；C1b 零新增配置键）──
    // 约定（存储 half、计算 fp32——路线 A 同构，C4）：
    //   OFF 轨（autocast=0 缺省）= cache_half_=false，所有 half 字为空，新路径
    //     零触达、与改前位级一致（C1）；
    //   ON 轨 = 下列缓存的**数据**改存 packed half 字（每 uint32 存 2 元素，布局
    //     同 core/fp16.h pack_half2x16；RNE 单源、F16C 快路径与标量对拍）。
    //     · cached_col_words_ = cached_col_ 的 half 字（col 是最大头，backward
    //       入口 unpack 到 fp32 临时缓冲后 GEMM/colT/db 全 fp32 计算）；
    //     · cached_input_words_ = cached_input_ 的 half 字（内存收益——ON 轨真正
    //       被 half 化保存的数据）；
    //     · dy = grad_output 在 backward 入口按 half 位型 round-trip 后计算
    //       （复刻「dy 存 half」的舍入；字存于 dy_words_，见 backward 注释）。
    // dW/dB 累加、BN、optimizer 均不进本刀（C3/C4 不动）。
    bool cache_half_ = false;   // 本缓存是否 half 存储（仅填充时 fp16_storage==true）
    core::aligned_vector<uint32_t> cached_input_words_;  // cached_input_ 的 half 字
    core::aligned_vector<uint32_t> cached_col_words_;    // cached_col_ 的 half 字
    core::aligned_vector<uint32_t> dy_words_;            // dy round-trip 的 half 字（backward 内）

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