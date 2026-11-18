// target_adapter.h - V3 T9 前置：训练目标适配器（全局 slot 三元组 → 本类 j=0 压缩）
//
// 问题（T8 质量轮裁定为 T9 前置）：
//   T8 数据层按 KPT_SHAPE 的**全局 slot** 产出 mask/target（真 schema [4,9]）；
//   T7 LossSpec::kpt_class_mask 按**类内点序号 j**（j = 0..ch/3-1）消费。
//   直接把数据层 target 喂给 T7 ⇒ grass_b/c 的点会被 loss 读到 target 的第 0 点（= 0 位），
//   本类 slot 的真实点永远进不到 loss。
//
// 本适配器把「本类唯一 slot 的三元组 (x,y,vis)」压缩到 **j=0** 的三元组位置，使每类目标
// 行宽 = HeadLayout::loss_mask_shape[1] = 3*maxK：
//   - 真 schema（每草种 K_s=1）：loss_mask_shape = [4,3]，每类 1 个三元组；
//     grass_a/b/c 的全局 slot 0/1/2 → 各自行的 j=0；
//   - T7 夹具（K_s=3）：loss_mask_shape = [4,9]，类内 3 点 → j=0/1/2，
//     与既有 [4,9] 口径逐元素一致（用例 test_target_adapter 的等价性断言，差异 0）。
// 压缩规则是单一公式 j = slot - class_slot_base[c]，**没有** K=1 / K>1 分支。
//
// 类条件（跨类不互通，与解析期 V3D3003 形成双防线）：
//   - 只读本类自己的 slot 区间；别的 slot 有点也一律忽略（不写进本类行）；
//   - 作物类（class_kpt_channels == 0）整行 0；
//   - 实例本类 slot 全 vis=0（无标注）⇒ 整行 0；
//   - mask 与 target 同步：mask 只在本行 j 三元组的 vis=1 处为 1，其余 0。
//   - 同一张图同类多实例：本适配器定义的是「每类一条目标行」，行内容取最后一个带标注
//     实例（多实例→anchor 分配属 T9 parity 框架，不在本轮）。
//
// 本文件不改变 T7 loss 语义、不改 T8 解析语义；只做两侧口径之间的桥。

#pragma once

#include <cstdint>
#include <vector>

#include "AI/neural_network/v3/data/dataset.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::data {

// 类别 → slot 布局（由 T5 HeadSpec 派生；通道表与 derive_head_layout 逐项一致）。
// slot 分配顺序 = 类别顺序中首次引用该物种的顺序（与 HeadLayout::class_kpt_offset 同序）。
struct SlotLayout {
    std::int64_t nc = 0;
    std::int64_t num_slots = 0;                   // Σ 被类别引用的非作物物种 K_s
    std::vector<std::int64_t> class_slot_base;    // 每类本类 slot 起点；-1 = 无关键点
    std::vector<std::int64_t> class_slot_count;   // 每类 slot 数 K_s；0 = 无关键点
    std::vector<std::int64_t> class_kpt_channels;  // [nc]，= 3*K_s
    std::vector<std::int64_t> class_kpt_offset;    // [nc]，= 3*slot_base；-1 = 无
    std::vector<std::int64_t> loss_mask_shape;     // {nc, 3*maxK}

    std::int64_t width() const {
        return loss_mask_shape.size() == 2 ? loss_mask_shape[1] : 0;
    }
    std::int64_t max_k() const { return width() / 3; }
};

// 由 HeadSpec 派生 slot 布局（错误码与 T5 同前缀 V3T1002/V3T1003/V3T1006）。
mylib::result<SlotLayout> slot_layout_from_head_spec(const HeadSpec& spec);

// 与 T5 HeadLayout 交叉校验：nc / class_kpt_offset / class_kpt_channels /
// loss_mask_shape / kpt_channels 全等（证明适配器与 T5 同源，不是另立口径）。
mylib::result<void> check_layout_against_head_layout(const SlotLayout& layout,
                                                     const HeadLayout& head_layout);

// 每类一条目标记录：宽度 = loss_mask_shape[1]（三元组排布，j=0 起）。
struct ClassTarget {
    std::int64_t class_id = -1;
    std::vector<float> xy_vis;  // [width]：j*3 + {0,1,2} = (x, y, vis)
    std::vector<float> mask;    // [width]：本行 j 三元组参与 loss 为 1，否则 0
};

// 一张图的目标：rows[c] 即类 c 的记录；xy_vis/mask 为 [nc*width] 扁平（行主序），
// 形状与 HeadLayout::loss_mask_shape 一致（真 schema [4,3] / T7 夹具 [4,9]）。
struct TargetBatch {
    std::int64_t nc = 0;
    std::int64_t width = 0;
    std::vector<ClassTarget> rows;  // [nc]
    std::vector<float> xy_vis;      // [nc*width]
    std::vector<float> mask;        // [nc*width]

    bool shape_matches(const std::vector<std::int64_t>& shape) const noexcept;
};

// 把一个 T8 Sample 转成类条件目标（每类一行）。
// 错误：类别越界 / 实例 kpts 短于本类 slot 区间 ⇒ result 失败（不静默截断）。
mylib::result<TargetBatch> build_class_targets(const SlotLayout& layout, const Sample& sample);

}  // namespace AI::neural_network::v3::data
