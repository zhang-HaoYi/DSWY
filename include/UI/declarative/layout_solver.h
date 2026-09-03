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
//   * flex-shrink（收缩）：当容器主轴空间不足（free<=0）时，flex 子项被
//     分配 0 且不压缩固定子项；flex 子项不会按比例收缩「让出」空间。该
//     收缩语义留待 S3/S4 补齐。
//   * flex 权重分配为整数取整（余数补给靠前 flex 子项），精度按像素粒度。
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