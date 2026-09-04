// detect_head_operator.h - YOLOv8 检测头复合算子声明
// 提供 DetectHeadOperator 类声明，继承 CompositeOperator 接口
//
// 设计说明：
// - 管理 3 个分类头（cls_heads）和 3 个回归头（reg_heads），均为 1x1 Conv2d
// - 训练模式 forward_multi 返回原始 logits（cls + reg 拼接）
// - 推理模式提供 dfl_decode 和 nms 静态方法（不在 forward 中调用）
// - 通过 add_sub_operator 注册所有子算子，参数递归收集由基类处理
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"

#include <vector>
#include <memory>
#include <string>
#include <random>

namespace AI::neural_network::operators {

// 检测头复合算子（YOLOv8-style）
class DetectHeadOperator : public CompositeOperator {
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
    std::vector<std::shared_ptr<Conv2dOperator>> cls_heads_;
    std::vector<std::shared_ptr<Conv2dOperator>> reg_heads_;
};

} // namespace AI::neural_network::operators
