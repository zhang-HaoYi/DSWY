// loss_bridge.h - T2 v1 语义桥：v3 训练复用 v1 Yolov8Loss + CQGLW-TAA + sample 分母
//
// 定位：v3 训练侧唯一的损失入口。本类不是第二套损失实现，而是把 v1 的
// Yolov8Loss（CIoU + BCE + DFL）经损失注册表取到 v3 命名空间下，以单段逐样本的
// 形态驱动它：一次 step_sample 同时产出该样本的损失与 dPred。
//
// 为什么是单段（历史形态与取代理由，R1 2026-12-12）：
// 本类曾按 v1 的 denom_scope=batch 两遍协议实现（begin_batch → 逐样本 compute →
// finish_pass1 → 逐样本 gradient → end_batch）。批分母必须等整批分子汇总，而 v3 的
// 逐样本前向 + 算子反向缓存只保最近一次前向 ⇒ pass2 只能重新前向，每样本前向两次
// （实测前向次数 2N，BN running 每批更新 2N 次）。用户 2026-12-12 裁定改用方案 1：
// 分母口径改成 sample，pass1 那一轮根本不需要——一次 forward 就能同时算损失与梯度。
// 该两遍形态在手册 §12 标为历史形态，本类不再保留它的任何状态机与缓冲。
//
// 单段语义（denom_scope=sample，与 v1 缺省口径一致）：
// - 每样本恰一次真实 assign：compute 内部完成 assign（并写 R2a 单槽缓存），紧随其后的
//   gradient 按 pred/target 的「数据指针 + 元素数」命中该缓存，不再 assign。故
//   assign_invoke_count() 的增量恰为 1/样本。——这要求两次调用喂同一个张量对象：
//   本类不做任何拷贝（拷贝会改指针 ⇒ 缓存失效 ⇒ 每样本两次 assign）。
// - dPred 只做非有限值归零清洗，不乘 1/nb：sample 口径没有批分母。批内梯度因此是
//   各样本之和而非批均值，量级约为批均值 × nb，故学习率需按 nb 重标定（见
//   trainer.h 的 kSampleScopeLr 与手册 §13.3 的 lr 试错表）。
//
// 结构性保证「v3 不得自造等价 loss / 分配器」（方案 C2 的落地点）：
// - 本类不含任何损失数值与分配算法，每一条数值都来自 LossRegistry::create("yolov8")
//   建出的 v1 实例（不 new、不复制 v1 的配置解析）。
// - 分配器类型由本类强制写成 cqglw_taa 并交给 v1 setup 走 AssignerRegistry 创建；
//   若 NetworkConfig 里写了别的类型，只记一条诊断，不静默改写调用方配置。
// - 配置键全部从同一份 NetworkConfig 派生（derive_params），派生规则集中在一处：
//   num_classes / reg_max / block_order / scale_sizes 取自 detect_head 算子配置
//   （detect_head 缺键时回退 loss.params），三个权重取自 loss.params，
//   denom_scope 与 assigner_type 由本类写死为单段口径。
// - 三个权重缺键时不在本桥复制 v1 常量：留给 Yolov8Loss 成员缺省，避免双份事实源。
//
// 错误码（确定性前缀 V3TR，全部走 mylib::result，构造与执行均不抛异常）：
//   V3TR1015 损失类型未配置 / 注册表无该工厂 / 创建失败
//   V3TR1016 损失 setup 失败（含 num_classes、reg_max 无法从配置解析）
//   V3TR1018 样本形状不符（pred 元素数与 nc/reg_max/scale_sizes 推出的布局不等，
//            或 target 不是 [N,5]，或 v1 返回的梯度元素数与布局不等）
//   V3TR1017 已随两遍协议移除（状态机不再存在，该编号不得重复使用）
// 损失自身的 compute / gradient 失败不改写错误码：原样透传 v1 的错误码与消息
// （与 v1 dag_trainer 的处理一致，避免把 v1 的失败原因压成桥自己的编号）。
//
// 与 v1 的关系：v1 训练代码零改动。本类是 v1 损失与分配器在 v3 训练侧的接入层，
// 不含任何 v1 文件的修改；v1 侧同一实例的两遍协议节拍原样可用（不受本桥影响）。

#pragma once

#include <any>
#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/core/tensor.h"
#include "mylib/result.hpp"

namespace AI::neural_network::loss {
class Yolov8Loss;
}  // namespace AI::neural_network::loss

namespace AI::neural_network::v3::train {

// 错误码常量（与文件头的错误码表一一对应；message 里以字符串前缀形式出现）
inline constexpr const char* kErrLossCreate = "V3TR1015";
inline constexpr const char* kErrLossSetup = "V3TR1016";
inline constexpr const char* kErrSampleShape = "V3TR1018";

// v1 语义基线的分配器类型（CQGLW-TAA；由本类强制写入）
inline constexpr const char* kBridgeAssignerType = "cqglw_taa";
// 分母口径（由本类强制写入）。sample = v1 缺省口径，与单段逐样本节拍一致。
inline constexpr const char* kBridgeDenomScope = "sample";

// 桥构造配置
struct LossBridgeConfig {
    // det 头输出 value 名（run::TrainPlan 的 plan.values 口径，注入 dPred 时同名）
    std::string det_value = "det";
    // 训练画布边长（用于 scale_sizes 派生；0 = 取 NetworkConfig.dataset.img_size）
    int img_size = 0;
    // det 头三个尺度的 stride（与 head spec 一致；用于 scale_sizes 派生）
    std::vector<int> strides = {8, 16, 32};
};

// 单样本单段结果：损失 + 该样本的输出梯度（已做非有限值归零清洗，无批分母）
struct SampleStep {
    float loss = 0.0f;
    std::vector<float> dpred;
};

class LossBridge {
public:
    // net 只借用配置（不持有引用）；cfg.det_value 必须与计划里的 det 输出 value 同名
    LossBridge(const NetworkConfig& net, LossBridgeConfig cfg);

    LossBridge(const LossBridge&) = delete;
    LossBridge& operator=(const LossBridge&) = delete;

    bool valid() const noexcept { return error_.empty(); }
    const std::string& error() const noexcept { return error_; }

    // ─── 派生口径只读视图（诊断与测试用，不提供写入口）───
    // 传给 v1 setup 的完整参数表（键名以 yolov8_loss.cpp 实际读取者为准）
    const std::map<std::string, std::any>& derived_params() const noexcept {
        return params_;
    }
    const std::string& det_value() const noexcept { return cfg_.det_value; }
    int num_classes() const noexcept { return num_classes_; }
    int reg_max() const noexcept { return reg_max_; }
    const std::string& block_order() const noexcept { return block_order_; }
    const std::vector<std::pair<int, int>>& scale_sizes() const noexcept {
        return scale_sizes_;
    }
    // 单个样本的 det 输出元素数（nc + 4*reg_max 乘各尺度网格面积之和）
    std::size_t expected_pred_size() const noexcept { return expected_pred_size_; }
    // 配置里与强制口径冲突的项（如 assigner_type 写成别的类型），仅供打印与排查
    const std::vector<std::string>& config_notes() const noexcept { return notes_; }

    // ─── 单段逐样本：一次调用同时产出 loss 与 dPred ───
    // pred 为 det 输出（元素数必须等于 expected_pred_size()），target 为 [N,5]。
    // 内部 compute → gradient 用调用方的同一对张量对象（不拷贝），故每样本恰一次 assign。
    // 失败时原样透传 v1 的错误码；形状不符给 V3TR1018。
    mylib::result<SampleStep> step_sample(const Tensor& pred, const Tensor& target);

    // ─── 运行期读数 ───
    // assign 调用计数：本类开工至今的绝对值（应恰等于 step_sample 的成功次数）
    std::size_t assign_invoke_count() const noexcept;
    // v1 侧只读观测透传
    const std::string& assigner_type() const noexcept;
    const std::string& denom_scope() const noexcept;

    // v1 损失实例（只读借用；诊断与序列化配置用）
    const LossBase* loss() const noexcept { return loss_.get(); }

private:
    void fail(const char* code, const std::string& what);

    LossBridgeConfig cfg_;
    std::shared_ptr<LossBase> loss_;
    ::AI::neural_network::loss::Yolov8Loss* yolo_ = nullptr;  // 与 loss_ 同对象，非虚入口
    std::map<std::string, std::any> params_;
    std::vector<std::string> notes_;

    int num_classes_ = 0;
    int reg_max_ = 0;
    std::string block_order_;
    std::vector<std::pair<int, int>> scale_sizes_;
    std::size_t expected_pred_size_ = 0;

    std::string error_;
};

}  // namespace AI::neural_network::v3::train
