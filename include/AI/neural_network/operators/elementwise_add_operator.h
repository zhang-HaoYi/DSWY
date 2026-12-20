// elementwise_add_operator.h - 逐元素相加算子（内部算子，供复合算子编排使用）
//
// 语义：out = a + b（逐元素），结果非有限（NaN / ±inf）时置 0（与 shader 同源约定）
// 用途：C2f bottleneck 的 shortcut 前向（f_{i+2} = t + f_{i+1}）与反向梯度累加
//       （grad_f[i+1] += g_res / += g_out）
//
// 设计说明：
// - 内部算子，经 registry 注册为 "_elementwise_add"，由 CompositeOperator::create_sub 构造
// - 多输入契约：forward_multi / backward_multi（恰好 2 个输入；add 的两条输入支路梯度
//   均为 grad_output 本身，故 backward_multi 直接复制两份）
// - 设备一致性契约（"假定前层与后层同设备"）：forward_multi_device 的 GPU 分支优先共享前层
//   GPU 缓冲（零传输）、缺则自行上传一次、输出 GPU 数据；CPU 分支与之对称（优先 CPU 数据、
//   缺则自行下载一次、输出 CPU 数据）。**不存在"因输入还在 CPU 就整体回退 CPU"的判定**
// - **add_gpu 为静态助手**：供 DAGTrainer 在反向循环里做 GPU 梯度累加（无需算子实例，
//   也不需要构造 registry 对象）；全程不出 GPU（输入 GPU 缓冲进、输出 GPU 缓冲出）
// - NaN 防护下沉在本原语（见 shader 头注释）：它覆盖的是 C2f 反向的**add 累加点**
//   （grad_f[i+1] += g_res / += g_out），故以零额外 kernel/传输的代价阻断"经累加传播"的 NaN；
//   **这不等于 CPU 版 sanitize_grad 的功能等价**：对 grad_input 的**最终** sanitize（含非 add
//   路径：cv1 反向链的输出、只经 _channel_slice 而不参与任何 add 的 grad_f[0]）必须由 C2f
//   层次显式再做一次（见 plan Task 5 的验收要求）
// - 无超参（serialize/deserialize 恒为空对象 "{}"）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

class ElementwiseAddOperator : public OperatorBase, public gpu::GpuOperator {
public:
    ElementwiseAddOperator() = default;
    ~ElementwiseAddOperator() override = default;

    // 单输入语义退化为「逐元素 sanitize」（保持 OperatorBase 契约可用）
    mylib::result<Tensor> forward(const Tensor& input) override;
    // 恰好 2 个输入、元素数一致，否则失败
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;

    const std::vector<Parameter*>& parameters() override { return parameters_; }
    std::string type() const override { return "_elementwise_add"; }
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }
    // 无超参：无状态算子，无需序列化任何结构信息
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }

    bool supports_gpu() const override { return true; }
    // **单输入的设备入口是硬失败点（I2）**：本算子是**多输入算子**，单输入时无从推断
    // "另一个加数"，若沿用 OperatorBase 的默认 forward_device 会静默返回 sanitize(a)
    // （形状对、值错、success、无日志），令路由失误变成难查的错值。故此处显式 override
    // 并直接以 invalid_argument 失败，提示改走 forward_multi_device（错误码约定：
    // unavailable = GPU 上下文不可用；invalid_argument = 契约违反）。
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
    mylib::result<gpu::ComputeOutput>
    forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) override;

    // GPU 多输出反向：两支路梯度均为传入梯度本身。零 dispatch 共享缓冲返回
    //（两份 GpuTensor share 同一底层 buffer）——GPU 侧梯度累加全为 add_gpu 函数式
    // 非原地（分配新 out、输入只读），共享不会互污；CPU 版深拷贝因 CPU 侧存在
    // 就地累加路径，语义差异已在手册注明。
    mylib::result<std::vector<gpu::GpuTensor>> backward_gpu_multi_tensor(
        const gpu::GpuTensor& grad_output) override;

    // GPU 逐元素相加助手：out = sanitize(a + b)，全程不出 GPU（零下载/上传）
    // 供 DAGTrainer 反向梯度累加复用（无需算子实例）；校验上下文可用、两输入均有 GPU 缓冲、
    // 元素数非 0 且一致，失败返回 failure 而非静默
    static mylib::result<gpu::GpuTensor> add_gpu(const gpu::GpuTensor& a,
                                                 const gpu::GpuTensor& b);

    // T8（MYLIB_V3_C2F_BWD_ADD_INPLACE）：结果写入调用方提供的目标缓冲 dst（**不再分配**）。
    // dst 允许与 a 或 b 同一缓冲（in-place）：shader 逐元素、线程 i 只读写下标 i，
    // 无跨线程依赖 ⇒ dst==a / dst==b 与出点分配版位级同结果（fp16 打包写的半字原子
    // 只碰自己那半字，读的是本线程自己的半字，同样安全）。
    // 前置校验：dst 必须已持 GPU 缓冲、元素数 == a 元素数、dtype 与 a 一致；
    // 任一不满足 → failure（调用方回退到 add_gpu(a,b)），绝不静默改分配。
    static mylib::result<gpu::GpuTensor> add_gpu(const gpu::GpuTensor& a,
                                                 const gpu::GpuTensor& b,
                                                 gpu::GpuTensor& dst);

private:
    std::vector<Parameter*> parameters_;
};

} // namespace AI::neural_network::operators
