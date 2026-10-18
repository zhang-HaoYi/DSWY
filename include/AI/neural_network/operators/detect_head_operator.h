// detect_head_operator.h - YOLOv8 检测头复合算子声明
// 提供 DetectHeadOperator 类声明，继承 CompositeOperator + GpuOperator 接口
//
// 设计说明：
// - 管理 3 个分类头（cls_heads）和 3 个回归头（reg_heads），分支结构由 branch_depth 配置：
//     ├─ branch_depth = 1（默认，位级保旧）：每尺度每分支单层 1x1 Conv2d
//     └─ branch_depth = 3（官方 YOLOv8 detect 头 model.22 结构）：每尺度每分支
//        Conv3x3-BN-SiLU → Conv3x3-BN-SiLU → Conv1x1（末层无激活）
//   depth=3 时分支中间通道由 reg_branch_channels / cls_branch_channels 配置（逐尺度），
//   缺省公式：reg = max(16, in_ch/4, reg_max)；cls = max(in_ch, min(num_classes, 100))
// - 训练模式 forward_multi 返回原始 logits（cls + reg 拼接）
// - 推理模式提供 dfl_decode 和 nms 静态方法（不在 forward 中调用）
// - 通过 add_sub_operator 注册所有子算子，参数递归收集由基类处理
// - 全程 mylib::result，不抛异常
//
// GPU 半头路径（N2 阶段 1）：
// - supports_gpu() → true（DAG 多输入分流门）
// - forward_multi_device：全 GPU 输入时 6 个 1x1 头经 forward_device 驻留前向 +
//   detect_assemble shader 组装为与 CPU 同布局的 1D logits（store_compute 不下载）
// - 非全 GPU / GPU 失败：唯一出口回退纯 CPU 多输入（C1）；调用方已关批时批外下载
// - 反向：backward_gpu_multi_tensor 三阶段 GPU 常驻（disassemble → 6 链 GPU
//   反向 → add_gpu 求和）；失败 trainer clear_pending 后回退 CPU backward_multi，
//   sync 先补各头 CPU 反向缓存
// - 不改 loss 公式 / TAA 切片；NMS/DFL 解码不在训练前向路径

#pragma once

#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/gpu/compute_io.h"

#include <vector>
#include <memory>
#include <string>
#include <random>

namespace AI::neural_network::operators {

// 检测头复合算子（YOLOv8-style，含 GPU 阶段 1 半头路径）
class DetectHeadOperator : public CompositeOperator, public gpu::GpuOperator {
public:
    DetectHeadOperator() = default;
    ~DetectHeadOperator() override = default;

    // 从配置读取参数并创建所有子算子
    mylib::result<void> setup(const OperatorConfig& config);

    // 单输入前向（兼容接口，不执行实际检测逻辑，返回 failure）
    mylib::result<Tensor> forward(const Tensor& input) override;

    // 多输入前向：训练模式，返回所有尺度的 cls/reg 原始 logits
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;

    // 反向传播：简化版不实现（梯度由 Trainer 处理）
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 反向传播多输入：将 1D flat 梯度拆分回各尺度特征图的 4D 梯度
    mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;

    // 算子类型
    std::string type() const override;

    // 参数/初始化：委托给 CompositeOperator 基类（递归收集子算子参数）

    // 序列化/反序列化（复合算子不直接序列化，返回 failure）
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

    // ─── GPU 钩子（N2 阶段 1）───
    // DAG 分流门：多输入算子 supports_gpu==true 才进 forward_multi_device 路由
    // （反例实验开关：置 false 可回放改前 multi_dl/batch_split 行为；默认 true）
    bool supports_gpu() const override { return gpu_enabled_for_test_; }
    static void set_gpu_enabled_for_test(bool on) { gpu_enabled_for_test_ = on; }

    // 设备感知多输入前向：全 GPU → 头卷积 + 组装 shader 驻留；否则纯 CPU 回退
    mylib::result<gpu::ComputeOutput> forward_multi_device(
        const std::vector<gpu::ComputeInput>& inputs) override;

    // T-P1A Prologue：递归预热带参子算子（depth=1 为 6 个 1x1 Conv 权重驻留；
    // depth=3 经分支容器下沉到各带参层——CBS 的 conv 与末层 Conv）
    void warm_prologue_params(LayoutKind layout) override;

    // T-P1B Epilogue：递归 flush 子算子 pending 参数梯度
    //（阶段 1 头反向走 CPU 时子算子无 pending，本调用为 no-op，为阶段 2 预留）
    void flush_param_grads_to_parameters() override;

    // N3：递归收集/完结 pending 张量（阶段 1 恒空；阶段 2 预留）
    void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
    void finish_pending_param_grads(bool ok) override;

    // T-P1B：递归丢弃子算子 pending 参数梯度
    void clear_pending_param_grads() override;

    // 回退 CPU backward 前按需补各头 CPU 反向缓存（阶段 1：sync 下载在批外）
    bool sync_cpu_backward_cache_from_gpu() override;

    // GPU 多输出常驻反向：flat 梯度经 disassemble 拆回各头 → 6 链 GPU 反向
    // → add_gpu 逐尺度求和。覆写 GpuOperator::backward_gpu_multi_tensor；
    // 失败由调用方（dag_trainer）clear_pending 后回退 CPU backward_multi。
    mylib::result<std::vector<gpu::GpuTensor>>
    backward_gpu_multi_tensor(const gpu::GpuTensor& grad_output) override;

    // ─── 推理辅助方法（不在 forward 中调用） ───

    // DFL 解码：将 reg_max 维分布解码为 4 个 bbox 坐标 (cx, cy, w, h)
    // distribution 大小为 4 * reg_max，返回 4 个 float
    static core::aligned_vector<float> dfl_decode(
        const core::aligned_vector<float>& distribution, int reg_max);

    // 检测结果结构（统一 ltrb 绝对坐标）
    struct Detection {
        float l, t, r, b;   // bbox 左/上/右/下
        int class_id;        // 类别 ID
        float score;         // 置信度分数
    };

    // NMS 后处理：非极大值抑制
    // 返回抑制后的检测结果列表
    static std::vector<Detection> nms(
        const std::vector<Detection>& detections, float iou_threshold);

    // ─── 访问器 ───
    size_t num_scales() const { return in_channels_list_.size(); }
    int num_classes() const { return num_classes_; }
    int reg_max() const { return reg_max_; }
    const std::vector<int>& in_channels_list() const { return in_channels_list_; }

private:
    int num_classes_ = 0;
    int reg_max_ = 16;
    std::vector<int> in_channels_list_;
    // 配置驱动变点：各尺度步长与 raw 输出块顺序（forward_multi 拼序与损失解析同读）
    std::vector<int> strides_;                 // 各尺度 stride（默认 {8,16,32}）
    std::string block_order_ = "cls_first";    // "reg_first"|"cls_first"：raw 块顺序
    // 前向缓存的各尺度输入形状 [N,C,H,W]（供 backward 拆分 4D 梯度，消灭尺寸反推）
    std::vector<std::vector<size_t>> cached_input_shapes_;

    // 子算子指针（同时注册到 CompositeOperator 基类）
    // 类型放宽为 OperatorBase：depth=1 装 Conv2dOperator（与旧语义一致）；
    // depth=3 装 ConvBnSiLUOperator（3x3 中间层）或 Conv2dOperator（末层 1x1）
    std::vector<std::shared_ptr<OperatorBase>> cls_heads_;
    std::vector<std::shared_ptr<OperatorBase>> reg_heads_;

    // ── 分支深度配置（配置驱动变点，见文件头设计说明）──
    int branch_depth_ = 1;                          // 分支深度：1=单层 1x1（保旧）；3=官方三层结构
    std::vector<int> reg_branch_channels_;          // 回归分支中间通道数（逐尺度，depth=3 生效）
    std::vector<int> cls_branch_channels_;          // 分类分支中间通道数（逐尺度，depth=3 生效）

    // GPU 前向是否成功（sync 阶段 1 判据：本轮走了 GPU 头前向才需补缓存）
    bool gpu_forward_valid_ = false;

    // 反例实验静态开关（默认开）：false 时 supports_gpu 回落 false ⇒ 多输入恒 CPU
    static bool gpu_enabled_for_test_;
};

} // namespace AI::neural_network::operators
