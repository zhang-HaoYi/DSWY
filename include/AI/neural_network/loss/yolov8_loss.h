// yolov8_loss.h - YOLOv8 联合损失函数
// 组合 CIoU + BCE + DFL 三个子损失，通过权重系数加权求和
//
// 功能：
// - Yolov8Loss：YOLOv8 完整训练损失（box回归 + 类别分类 + 分布聚焦）
// - 通过 LossRegistry 注册为 "yolov8" 类型
// - setup() 从参数 map 读取权重配置和 detect head 元数据
// - compute() 解析 detect head 1D 输出，DFL 解码，GT 分配，计算损失
// - format_loss() 输出每个子损失的详细信息
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 配置驱动：通过元数据理解 detect head 输出布局，不硬编码特定架构

#pragma once

#include "AI/neural_network/core/loss.h"
#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include <vector>
#include <memory>
#include <utility>
#include <map>
#include <any>
#include <cstdint>

namespace AI::neural_network::loss {

// YOLOv8 联合损失：box_weight * CIoU + cls_weight * BCE + dfl_weight * DFL
class Yolov8Loss : public LossBase {
public:
    Yolov8Loss();

    // 从参数 map 读取：
    // - 权重: box_weight, cls_weight, dfl_weight
    // - detect head 元数据: num_classes, reg_max, scale_sizes (vector of {H,W})
    mylib::result<void> setup(const std::map<std::string, std::any>& params) override;

    // 计算联合损失
    mylib::result<float> compute(const Tensor& pred, const Tensor& target) override;

    // 计算梯度（数值微分近似）
    mylib::result<Tensor> gradient(const Tensor& pred, const Tensor& target) override;

    std::string type() const override { return "yolov8"; }

    // 格式化最近一次损失值（含子损失详情）
    std::string format_loss() const override;

    // 序列化配置
    mylib::result<std::string> serialize_config() const override;

    // ─── 只读观测（测试/诊断用，不提供写入口）───
    // 累积后的请求分配器类型（配置驱动：只有显式传入 assigner_type 才改变）
    const std::string& assigner_type() const { return setup_assigner_type_; }
    // 当前生效的分配器实例（setup 每次按累积类型新建）
    const std::shared_ptr<training::AssignerBase>& assigner() const { return assigner_; }
    // 成员分配器 assign 实际调用次数（只计训练路径；只读评估的拷贝路径不计）。
    // R2a 单次分配的探针：一次 compute→gradient 配对应 +1（修复前为 +2）。
    size_t assign_invoke_count() const { return assign_invoke_count_; }
    // 最近一次训练路径 compute 写入的分配结果（R2a 缓存）；
    // 仅在 compute 之后、紧随其后的 gradient 消费之前有效，否则返回 nullptr。
    const training::AssignerResult* last_train_assign() const {
        return cache_valid_ ? &cached_assign_ : nullptr;
    }

    // ─── R2a-2：评估只读模式（DAGTrainer::evaluate_loss 用；非虚，LossBase 接口不动）───
    // 只读模式下 compute 的分配经**浅拷贝分配器**执行：分配结果照常返回，
    // 但成员分配器状态（ema_/last_neg_max_/q_ema_/q_align_）与分配缓存、
    // 样本身份判据一律不动 —— 验证/测试集不推进训练状态机。
    void set_eval_mode(bool on) { eval_mode_ = on; }
    bool eval_mode() const { return eval_mode_; }

private:
    // 子损失
    std::shared_ptr<LossBase> ciou_loss_;
    std::shared_ptr<LossBase> bce_loss_;
    std::shared_ptr<LossBase> dfl_loss_;

    // 权重
    float box_weight_ = 7.5f;
    float cls_weight_ = 0.5f;
    float dfl_weight_ = 1.5f;

    // 负样本是否参与分类 BCE（target=0）。
    // 对齐 ultralytics v8DetectionLoss：分类损失在全部 anchor 上计算（负样本 target=0），
    // 只有 box/DFL 才限定在正样本（fg_mask）上。关掉会让冗余 anchor 的分类分数永不被压低，
    // 推理时凭随机分数越过 conf 阈值，输出其未训练 DFL 解出的大框。
    // 参与时分母为全 anchor 数 na（单图可收敛到完美框）；÷tss 会把 cls 梯度放大约 8400×
    // 导致验证零框（2026-09-22 实测回退）。box/DFL 仍 ÷ num_pos。
    bool cls_loss_on_negatives_ = true;

    mutable bool warned_cid_mismatch_ = false;  // GT 类别 id 越界告警只发一次（防刷屏；lambda 常量捕获内需 mutable）

    // detect head 元数据（配置驱动，从网络配置提取）
    int num_classes_ = 80;
    int reg_max_ = 16;
    // 配置驱动：raw 输出块顺序（与 detect_head 的 block_order 同读，单一事实源）
    std::string block_order_ = "cls_first";     // "reg_first"|"cls_first"：raw 块顺序
    mutable std::vector<std::pair<int,int>> scale_sizes_;  // {(H,W)} per scale（mutable 允许 compute/gradient 自动推断）

    // 目标分配器（配置驱动：assigner_type 经 AssignerRegistry 创建，累积成员默认 cqglw_taa）
    std::shared_ptr<training::AssignerBase> assigner_;
    // 累积的分配器类型（跨 setup 调用保留）：params 里有 assigner_type 键才更新，
    // 缺键保留旧值——与白名单键 setup_assigner_params_ 的累积语义一致。
    // 配置驱动：JSON build 期设的类型不会被后续不带该键的 setup 打回内建默认。
    std::string setup_assigner_type_ = "cqglw_taa";
    // 分配器白名单参数的**累积**结果（跨 setup 调用保留，同名键新值覆盖旧值）。
    // setup 可被多次调用（DAGTrainer::build 注入 JSON loss.params → run() 再覆盖注入），
    // 而每次都新建分配器；不累积则二次调用不带的 JSON 键（alpha/topk/eps/greedy_fallback…）
    // 会被静默丢弃。每次创建分配器后用本成员（合并后）configure。
    std::map<std::string, std::any> setup_assigner_params_;

    // 最近一次损失值（mutable 允许 const 方法中更新）
    mutable float last_box_ = 0.0f;
    mutable float last_cls_ = 0.0f;
    mutable float last_dfl_ = 0.0f;

    // 诊断（只读，不参与反传）：区分「高置信负样本」vs「中心偏出却仍是正样本」
    mutable int last_num_pos_ = 0;
    mutable int last_num_neg_high_ = 0;   // 负样本中 sigmoid(p)≥0.5 的个数
    mutable float last_neg_max_p_ = 1.0f; // 负样本最高 sigmoid(p)

    // ─── R2a 分配结果缓存（单次分配：compute 写入，紧随其后的 gradient 复用）───
    // 判据 = pred/target 的 data() 指针 + 元素数：compute→gradient 之间同一
    // Tensor 对象与缓冲不变（dag_trainer 样本循环先 copy 再 compute→gradient，
    // 中间无任何写入/重建；批内两个不同样本的 target 同时存活 ⇒ 地址必不同），
    // 且缓存**一次性消费**（gradient 命中即失效，下一次 compute 必重新 assign）
    // ⇒ 状态机节拍 = 每样本每步 1 次 assign，且无跨样本/跨步假命中。
    // 刻意不用内容哈希：同图跨步 pred 内容每步都变（权重更新）、target 内容
    // 恒定 ⇒ 内容哈希要么把 compute→gradient 拆散（pred 哈希）、要么跨步假命中
    // 把状态机冻结在首次 assign（target 哈希做缓存键），两者都不可接受。
    mutable training::AssignerResult cached_assign_;
    mutable const float* cache_pred_data_ = nullptr;
    mutable size_t cache_pred_size_ = 0;
    mutable const float* cache_target_data_ = nullptr;
    mutable size_t cache_target_size_ = 0;
    mutable bool cache_valid_ = false;

    // ─── R2b 样本身份判据（target 内容 FNV-1a 指纹）───
    // pred 不能作身份：每步权重更新都改变 pred 内容（同一样本跨步内容必变），
    // 且 nb>1 时 pred_slice 循环外分配、data() 跨样本恒定（指针判据失效）。
    // target（GT 标注）是样本身份的稳定载体：同一样本跨步不变、不同样本
    // （除同内容副本外）不同 ⇒ 指纹变化 = 换样本 ⇒ 切到该样本身份自己的记忆仓
    // （R4 记忆按样本身份持久化，样本间仍完全隔离）。
    mutable uint64_t last_target_hash_ = 0;
    mutable size_t last_target_size_ = 0;
    mutable bool has_last_target_ = false;

    // 评估只读模式（set_eval_mode 切换；非 const 接口）与 assign 调用计数探针
    bool eval_mode_ = false;
    mutable size_t assign_invoke_count_ = 0;

    // R4：训练路径 assign 前调用 —— target 指纹变化（换样本）时切到该样本身份的
    // 记忆（switch_sample_memory，持久化仓：命中恢复 / 新样本新开仓；门与诊断计数
    // 保留）；同指纹（同批同内容副本、单图跨步）不切换，单图记忆跨步累积的旧行为
    // 逐位保留（活跃记忆原样不动）。
    void note_sample_identity(const float* target_data, size_t target_size) const;
    // R2a 缓存：键匹配（指针+尺寸）且有效；store 只在训练路径 compute 中调用
    bool match_assign_cache(const float* pred_data, size_t pred_size,
                            const float* target_data, size_t target_size) const;
    void store_assign_cache(const float* pred_data, size_t pred_size,
                            const float* target_data, size_t target_size,
                            const training::AssignerResult& res) const;
    // 只读评估的分配（浅拷贝 cqglw / 无状态分配器直调），结果写入 res
    void assign_readonly(const std::vector<std::pair<float, float>>& anchor_centers,
                         const std::vector<std::array<float, 4>>& pred_boxes,
                         const std::vector<std::vector<float>>& pred_scores,
                         const std::vector<training::Target>& gt_targets,
                         training::AssignerResult& res) const;

    // 内部辅助：计算联合损失（供 compute 和 gradient 共用）
    float compute_loss_impl(const float* pred_data, size_t pred_size,
                           const float* target_data, size_t target_size) const;

    // 内部辅助：计算损失 + 解析梯度（供 gradient 使用）
    float compute_loss_impl_with_grad(const float* pred_data, size_t pred_size,
                                     const float* target_data, size_t target_size,
                                     float* grad_out) const;
};

} // namespace AI::neural_network::loss
