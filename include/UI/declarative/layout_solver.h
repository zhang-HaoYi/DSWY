// ============================================================================
// 两趟布局求解器 box_solver —— WindowUI 声明式重构 S2 阶段
// ----------------------------------------------------------------------------
// 纯函数、无窗口依赖的两趟求解器：
//   1. measure(测量)：基于 ui_node 声明尺寸/子级自然尺寸，计算含约束的期望尺寸。
//   2. layout(布局)：给定父矩形，按方向/权重/gap/对齐递归分配每个子节点的 bounds。
//
// 输出为「节点指针 → rect」映射，供编译器在编译时把结果写回现有控件
// （set_bounds 或 set_position + set_size）。求解器自身不触碰控件树，因此
// 可独立单测，也可供后续 S3 后台线程复用。
//
// 纯数据输入：仅依赖 ui_node 树（含 layout_descriptor），不依赖图形后端。
//
// 已知限制（本阶段明确保留，勿误当作完整 flex）：
//   * flex 权重分配为整数取整（余数补给靠前 flex 子项），精度按像素粒度；
//     flex-shrink 收缩分摊同样按整数取整（余数补给靠前可收缩子项）。
//
// flex-shrink（T4 已实现）：主轴空间不足（free<0）时按 CSS 加权收缩语义
// 收缩 flex>0 的子项——收缩量按 flex × 基准尺寸（自然主轴尺寸）加权分摊，
// 固定/声明尺寸子项（flex==0）优先保持自然尺寸；min 约束参与收缩下限，
// 被 min 卡住的子项把剩余收缩量按权重一轮重分摊给未触底者（不迭代收敛）。
// 空间充足（free>=0）路径与既有行为像素级一致。
// ============================================================================

#pragma once

#include <unordered_map>

#include "ui_node.h"
#include "../Window/core/ui_types.h"   // ui::rect / ui::size

namespace ui {
namespace declarative {

    // ========================================================================
    // 布局求解器 —— 两趟求解的纯函数入口
    // ========================================================================
    class box_solver {
    public:
        // 使用节点指针作为映射 key（编译时遍历的是同一棵 ui_node 树）
        using bounds_map = std::unordered_map<const ui_node*, ui::rect>;

        // 求解整棵子树布局。viewport 为根节点可用区域；结果写回 out。
        // 纯测量+布局，不修改任何 ui_node（只读遍历）。
        static void solve(const ui_node& root, const ui::rect& viewport, bounds_map& out);

    private:
        // 测量：基于声明尺寸/子级内容计算含约束的期望尺寸
        static ui::size   measure(const ui_node& n, const ui::size& avail, int depth);
        // 布局：把求解后的 bounds 写回 out，并递归分配子节点
        static void       layout(const ui_node& n, const ui::rect& bound,
                                 bounds_map& out, int depth);
    };

} // namespace declarative
} // namespace ui