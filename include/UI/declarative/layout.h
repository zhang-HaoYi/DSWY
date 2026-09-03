// ============================================================================
// 声明式布局描述 —— WindowUI 声明式重构 S2 阶段（布局引擎全量功能性重构）
// ----------------------------------------------------------------------------
// 定义声明式布局的纯数据描述（layout_descriptor），参照现代 flex 语义：
//   * 「容器级」：flex 方向（row/column）、主/次轴对齐、主轴 gap、内边距、
//     子级 stretch（次轴填充）与 flex（主轴权重）、min/max 尺寸约束、百分比。
//   * 「叶子级」：固定尺寸 / 弹性（flex 权重）/ 锚点（次轴对齐）/ 边距。
//
// 本文件为纯数据、无窗口依赖：只定义「布局意图」，由 S2 的 box_solver
// 负责两趟求解（measure + layout），再由编译器把结果 bounds 写回现有控件。
// ============================================================================

#pragma once

#include <cstdint>

namespace ui {
namespace declarative {

    // ========================================================================
    // 布局方向 —— 主轴方向（row=横向排列，column=纵向排列）
    // ========================================================================
    enum class flex_direction {
        row,      // 主轴为水平方向
        column    // 主轴为垂直方向
    };

    // ========================================================================
    // 对齐方式 —— 既用于主轴（justify）也用于次轴（align）
    //   * 主轴：沿主轴方向的排列起始/居中/结束
    //   * 次轴：沿交叉轴方向的定位（含 stretch 拉伸填充）
    // ========================================================================
    enum class flex_align {
        start,      // 起点对齐
        center,     // 居中对齐
        end,        // 终点对齐
        stretch     // 沿次轴拉伸填充（仅次轴合法）
    };

    // ========================================================================
    // 边距（四边一致或逐边）—— 叶子级外边距 / 容器级内边距
    // ========================================================================
    struct layout_inset {
        int left   = 0;
        int top    = 0;
        int right  = 0;
        int bottom = 0;

        layout_inset() = default;
        explicit layout_inset(int all) : left(all), top(all), right(all), bottom(all) {}
        layout_inset(int h, int v) : left(h), right(h), top(v), bottom(v) {}
        layout_inset(int l, int t, int r, int b) : left(l), top(t), right(r), bottom(b) {}

        // 是否存在任一非零边
        bool has_any() const { return left != 0 || top != 0 || right != 0 || bottom != 0; }
    };

    // ========================================================================
    // 布局描述符 —— 一个节点（容器或叶子）的完整声明式布局意图
    // ------------------------------------------------------------------------
    // 设计说明：
    //   * 一个节点同时可能「作为父容器」参与后代布局，也「作为子项」被父级
    //     分配位置。故描述符同时承载两方面信息：
    //       - 容器级字段（direction/align/gap/padding）仅当本节点是容器时生效；
    //       - 子级参与字段（flex/margin/width/height/min/max/align_self）
    //         描述本节点被父容器布局时如何占据空间。
    //   * 尺寸字段支持三种形态：固定 px、百分比（相对于父可用主轴/次轴）、
    //     自动（auto，content sized 或不指定）。用 (width_set, width_percent)
    //     标志位组合表达。
    // ========================================================================
    struct layout_descriptor {
        // ---- 容器级：本节点作为 flex 容器时的布局模式 ----
        bool is_flex_container   = false;         // 是否显式启用 flex 容器布局
        flex_direction direction = flex_direction::column;  // 主轴方向
        int  gap                 = 0;             // 主轴子级间距（px）
        layout_inset padding;                     // 容器内边距
        flex_align align_items   = flex_align::stretch;  // 次轴默认对齐
        flex_align justify       = flex_align::start;    // 主轴排列

        // ---- 子级参与：本节点被父容器布局时的行为 ----
        int flex         = 0;                     // 主轴弹性权重（>0 参与分配剩余）
        layout_inset margin;                      // 外边距
        flex_align align_self = flex_align::stretch; // 覆盖父容器 align_items（仅次轴）
        bool align_self_set  = false;             // 是否显式设置 align_self

        // ---- 尺寸声明（固定 px / 百分比 / 自动）----
        bool width_set      = false;
        bool width_percent  = false;              // true 时 width 为百分比(0~100)
        int  width          = 0;
        bool height_set     = false;
        bool height_percent = false;
        int  height         = 0;

        // ---- 尺寸约束（min/max，px 绝对值，作用于主轴/次轴最终尺寸）----
        bool min_w_set = false;  int min_w = 0;
        bool min_h_set = false;  int min_h = 0;
        bool max_w_set = false;  int max_w = 0;
        bool max_h_set = false;  int max_h = 0;

        // ====================================================================
        // 便捷静态工厂 —— 以函数式风格快速构造描述（供 DSL/测试直接使用）
        // ====================================================================

        // go-static 行布局／列布局容器
        static layout_descriptor row(layout_inset padding = {}, int gap = 0) {
            layout_descriptor d;
            d.is_flex_container = true;
            d.direction = flex_direction::row;
            d.padding   = padding;
            d.gap       = gap;
            return d;
        }
        static layout_descriptor column(layout_inset padding = {}, int gap = 0) {
            layout_descriptor d;
            d.is_flex_container = true;
            d.direction = flex_direction::column;
            d.padding   = padding;
            d.gap       = gap;
            return d;
        }

        // 固定像素尺寸
        layout_descriptor& size_px(int w, int h) {
            width_set = height_set = true;
            width = w; height = h;
            return *this;
        }
        // 主轴弹性权重
        layout_descriptor& with_flex(int f) { flex = f; return *this; }
        // 外边距
        layout_descriptor& with_margin(const layout_inset& m) { margin = m; return *this; }
        // 次轴对齐（覆盖父容器）
        layout_descriptor& self_align(flex_align a) { align_self = a; align_self_set = true; return *this; }

        // ====================================================================
        // 判定本节点是否含实际布局声明（供编译器判断是否需要求解/写回）
        // ====================================================================
        bool has_layout() const {
            if (is_flex_container) return true;
            if (gap != 0) return true;
            if (flex != 0) return true;
            if (margin.left || margin.top || margin.right || margin.bottom) return true;
            if (padding.left || padding.top || padding.right || padding.bottom) return true;
            if (width_set || height_set) return true;
            if (min_w_set || min_h_set || max_w_set || max_h_set) return true;
            return false;
        }
    };

} // namespace declarative
} // namespace ui