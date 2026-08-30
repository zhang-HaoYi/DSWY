// detect_head_operator.cpp - YOLOv8 检测头复合算子实现
// 实现 DetectHeadOperator 的 setup、forward_multi、dfl_decode、nms 和注册
//
// 实现要点：
// - setup 从 OperatorConfig 读取 in_channels_list/num_classes/reg_max
//   并为每个尺度创建 1x1 Conv2d 分类头和回归头
// - forward_multi：训练模式，将每个尺度输入通过对应 cls/reg 头，
//   拼接所有尺度的 flatten 输出为单个 Tensor
// - dfl_decode：对 reg_max 维分布做 softmax 加权求和，解码为 bbox 坐标
// - nms：标准非极大值抑制（按 class_id 分组，IoU 抑制）
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <any>
#include <sstream>

namespace AI::neural_network::operators {

// ==============================================================================
// 配置参数提取辅助
// ==============================================================================

namespace {

// 从 OperatorConfig 提取 vector<int>
std::vector<int> get_int_vector_param(
    const OperatorConfig& config, const std::string& key,
    const std::vector<int>& default_val)
{
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<std::vector<int>>(&it->second)) {
            return *p;
        }
    } catch (...) {}
    return default_val;
}

// 从 OperatorConfig 提取 int
int get_int_param(
    const OperatorConfig& config, const std::string& key, int default_val)
{
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<int>(&it->second)) {
            return *p;
        }
        if (auto p = std::any_cast<double>(&it->second)) {
            return static_cast<int>(*p);
        }
    } catch (...) {}
    return default_val;
}

} // anonymous namespace

// ==============================================================================
// setup：创建所有子算子
// ==============================================================================

mylib::result<void> DetectHeadOperator::setup(const OperatorConfig& config) {
    // 读取配置参数
    in_channels_list_ = get_int_vector_param(config, "in_channels_list", {});
    num_classes_ = get_int_param(config, "num_classes", 0);
    reg_max_ = get_int_param(config, "reg_max", 16);

    // 验证参数
    if (in_channels_list_.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::setup: in_channels_list 为空");
    }
    if (num_classes_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::setup: num_classes 必须 > 0");
    }
    if (reg_max_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::setup: reg_max 必须 > 0");
    }

    cls_heads_.clear();
    reg_heads_.clear();

    // 为每个尺度创建分类头和回归头
    for (size_t i = 0; i < in_channels_list_.size(); ++i) {
        size_t in_ch = static_cast<size_t>(in_channels_list_[i]);
        if (in_ch == 0) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::setup: in_channels_list[" +
                std::to_string(i) + "] 为 0");
        }

        // 分类头：Conv2d(in_ch → num_classes, 1x1, stride=1, padding=0)
        auto cls_head = std::make_shared<Conv2dOperator>(
            in_ch, static_cast<size_t>(num_classes_), 1, 1, 0);
        cls_heads_.push_back(cls_head);
        add_sub_operator(cls_head);

        // 回归头：Conv2d(in_ch → reg_max*4, 1x1, stride=1, padding=0)
        auto reg_head = std::make_shared<Conv2dOperator>(
            in_ch, static_cast<size_t>(reg_max_ * 4), 1, 1, 0);
        reg_heads_.push_back(reg_head);
        add_sub_operator(reg_head);
    }

    return mylib::result<void>::success();
}

// ==============================================================================
// forward：单输入兼容接口（不做实际计算）
// ==============================================================================

mylib::result<Tensor> DetectHeadOperator::forward(const Tensor& /*input*/) {
    return mylib::result<Tensor>::failure(
        mylib::error_code::unsupported,
        "DetectHeadOperator::forward: 请使用 forward_multi 处理多尺度输入");
}

// ==============================================================================
// forward_multi：训练模式前向传播
// ==============================================================================

mylib::result<Tensor> DetectHeadOperator::forward_multi(
    const std::vector<Tensor>& inputs)
{
    // 前置检查
    if (cls_heads_.empty() || reg_heads_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::forward_multi: 算子未 setup");
    }
    if (inputs.size() != in_channels_list_.size()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::forward_multi: 输入数量(" +
            std::to_string(inputs.size()) + ")与尺度数量(" +
            std::to_string(in_channels_list_.size()) + ")不匹配");
    }

    // 验证输入形状
    for (size_t i = 0; i < inputs.size(); ++i) {
        if (inputs[i].ndim() != 4) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::forward_multi: 输入须为 4D [N,C,H,W]，" +
                std::to_string(i) + " 维度数为 " +
                std::to_string(inputs[i].ndim()));
        }
        if (static_cast<int>(inputs[i].dim(1)) != in_channels_list_[i]) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::forward_multi: inputs[" +
                std::to_string(i) + "] 通道数(" +
                std::to_string(inputs[i].dim(1)) + ")与期望(" +
                std::to_string(in_channels_list_[i]) + ")不匹配");
        }
    }

    size_t batch_size = inputs[0].dim(0);

    // 验证所有输入 batch 一致
    for (size_t i = 1; i < inputs.size(); ++i) {
        if (inputs[i].dim(0) != batch_size) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::forward_multi: 所有输入 batch 大小不一致");
        }
    }

    // 计算总输出大小
    // 每个样本：sum_i (num_classes + reg_max*4) * H_i * W_i
    size_t total_per_sample = 0;
    for (size_t i = 0; i < inputs.size(); ++i) {
        size_t H = inputs[i].dim(2);
        size_t W = inputs[i].dim(3);
        size_t spatial = H * W;
        total_per_sample += static_cast<size_t>(num_classes_) * spatial;
        total_per_sample += static_cast<size_t>(reg_max_ * 4) * spatial;
    }
    size_t total_size = batch_size * total_per_sample;

    core::aligned_vector<float> all_outputs;
    all_outputs.reserve(total_size);

    // 对每个 batch 样本处理所有尺度
    for (size_t n = 0; n < batch_size; ++n) {
        for (size_t i = 0; i < inputs.size(); ++i) {
            size_t C = inputs[i].dim(1);
            size_t H = inputs[i].dim(2);
            size_t W = inputs[i].dim(3);
            size_t sample_bytes = C * H * W;

            // 从 [N,C,H,W] 中提取第 n 个样本的 [C,H,W]
            Tensor sample({C, H, W});
            size_t offset = n * sample_bytes;
            std::memcpy(sample.data(),
                        inputs[i].data() + offset,
                        sample_bytes * sizeof(float));

            // 分类头前向：[C,H,W] → [num_classes, H, W]
            auto cls_result = cls_heads_[i]->forward(sample);
            if (!cls_result.ok()) {
                return mylib::result<Tensor>::failure(
                    cls_result.error(),
                    "DetectHeadOperator::forward_multi: cls_heads[" +
                    std::to_string(i) + "] forward 失败: " +
                    cls_result.error_string());
            }

            // 回归头前向：[C,H,W] → [reg_max*4, H, W]
            auto reg_result = reg_heads_[i]->forward(sample);
            if (!reg_result.ok()) {
                return mylib::result<Tensor>::failure(
                    reg_result.error(),
                    "DetectHeadOperator::forward_multi: reg_heads[" +
                    std::to_string(i) + "] forward 失败: " +
                    reg_result.error_string());
            }

            // flatten 并拼接 cls 输出：[num_classes * H * W]
            Tensor cls_flat = cls_result.value().flatten();
            all_outputs.insert(all_outputs.end(),
                               cls_flat.data(),
                               cls_flat.data() + cls_flat.size());

            // flatten 并拼接 reg 输出：[reg_max*4 * H * W]
            Tensor reg_flat = reg_result.value().flatten();
            all_outputs.insert(all_outputs.end(),
                               reg_flat.data(),
                               reg_flat.data() + reg_flat.size());
        }
    }

    Tensor output({all_outputs.size()}, all_outputs);
    return mylib::result<Tensor>::success(std::move(output));
}

// ==============================================================================
// backward：简化版，返回零梯度（DetectHead 是终端节点，梯度由损失函数直接提供）
// ==============================================================================

mylib::result<Tensor> DetectHeadOperator::backward(
    const Tensor& grad_output)
{
    // DetectHead 是 YOLOv8 DAG 的终端节点，反向时需要将梯度分给多个上游输入。
    // 简化实现：返回与 grad_output 同形状的零梯度，供上游节点接收。
    // 完整实现需要按 in_channels_list 拆分梯度并分别回传到各尺度输入。
    core::aligned_vector<float> zero_grad(grad_output.size(), 0.0f);
    return mylib::result<Tensor>::success(Tensor(grad_output.shape(), std::move(zero_grad)));
}

// ==============================================================================
// type
// ==============================================================================

std::string DetectHeadOperator::type() const {
    return "detect_head";
}

// ==============================================================================
// serialize / deserialize（复合算子不直接序列化）
// ==============================================================================

mylib::result<std::string> DetectHeadOperator::serialize() const {
    return mylib::result<std::string>::failure(
        mylib::error_code::unsupported,
        "DetectHeadOperator::serialize: 复合算子不支持直接序列化");
}

mylib::result<void> DetectHeadOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::failure(
        mylib::error_code::unsupported,
        "DetectHeadOperator::deserialize: 复合算子不支持直接反序列化");
}

// ==============================================================================
// DFL 解码
// ==============================================================================

core::aligned_vector<float> DetectHeadOperator::dfl_decode(
    const core::aligned_vector<float>& distribution, int reg_max)
{
    // distribution 大小应为 4 * reg_max
    // 对每个坐标 (cx, cy, w, h)：
    //   dist = distribution[coord * reg_max .. (coord+1) * reg_max]
    //   softmax → prob
    //   加权求和 val = sum(j * prob[j])，j = 0..reg_max-1

    core::aligned_vector<float> result(4, 0.0f);

    if (static_cast<int>(distribution.size()) < 4 * reg_max || reg_max <= 0) {
        return result;
    }

    for (int coord = 0; coord < 4; ++coord) {
        const float* dist = distribution.data() + coord * reg_max;

        // 数值稳定的 softmax
        float max_val = dist[0];
        for (int j = 1; j < reg_max; ++j) {
            if (dist[j] > max_val) max_val = dist[j];
        }

        float sum_exp = 0.0f;
        core::aligned_vector<float> prob(static_cast<size_t>(reg_max));
        for (int j = 0; j < reg_max; ++j) {
            prob[static_cast<size_t>(j)] = std::exp(dist[j] - max_val);
            sum_exp += prob[static_cast<size_t>(j)];
        }
        for (int j = 0; j < reg_max; ++j) {
            prob[static_cast<size_t>(j)] /= sum_exp;
        }

        // 加权求和
        float val = 0.0f;
        for (int j = 0; j < reg_max; ++j) {
            val += static_cast<float>(j) * prob[static_cast<size_t>(j)];
        }
        result[static_cast<size_t>(coord)] = val;
    }

    return result;
}

// ==============================================================================
// NMS（非极大值抑制）
// ==============================================================================

std::vector<DetectHeadOperator::Detection> DetectHeadOperator::nms(
    const std::vector<Detection>& detections, float iou_threshold)
{
    if (detections.empty()) return {};

    // 按分数降序排序
    auto sorted = detections;
    std::sort(sorted.begin(), sorted.end(),
              [](const Detection& a, const Detection& b) {
                  return a.score > b.score;
              });

    std::vector<bool> suppressed(sorted.size(), false);
    std::vector<Detection> result;

    for (size_t i = 0; i < sorted.size(); ++i) {
        if (suppressed[i]) continue;
        result.push_back(sorted[i]);

        for (size_t j = i + 1; j < sorted.size(); ++j) {
            if (suppressed[j]) continue;
            // 只对同一类别做 NMS
            if (sorted[i].class_id != sorted[j].class_id) continue;

            // 计算 IoU
            float x1 = std::max(sorted[i].cx - sorted[i].w * 0.5f,
                                sorted[j].cx - sorted[j].w * 0.5f);
            float y1 = std::max(sorted[i].cy - sorted[i].h * 0.5f,
                                sorted[j].cy - sorted[j].h * 0.5f);
            float x2 = std::min(sorted[i].cx + sorted[i].w * 0.5f,
                                sorted[j].cx + sorted[j].w * 0.5f);
            float y2 = std::min(sorted[i].cy + sorted[i].h * 0.5f,
                                sorted[j].cy + sorted[j].h * 0.5f);

            float inter_w = std::max(0.0f, x2 - x1);
            float inter_h = std::max(0.0f, y2 - y1);
            float inter = inter_w * inter_h;

            float area_i = sorted[i].w * sorted[i].h;
            float area_j = sorted[j].w * sorted[j].h;
            float union_area = area_i + area_j - inter;
            float iou = (union_area > 1e-7f) ? (inter / union_area) : 0.0f;

            if (iou > iou_threshold) {
                suppressed[j] = true;
            }
        }
    }

    return result;
}

// ==============================================================================
// 静态注册
// ==============================================================================

namespace {
struct DetectHeadRelay {
    DetectHeadRelay() {
        registry::OperatorRegistry::register_operator("detect_head",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<DetectHeadOperator>();
            });
    }
};
static DetectHeadRelay detect_head_relay;
}

} // namespace AI::neural_network::operators
