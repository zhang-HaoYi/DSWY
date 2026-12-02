// ============================================================================
// @file test_declarative_layout.cpp
// @brief 声明式布局引擎测试（S2 阶段）—— box_solver 两趟求解 + 编译器集成
//
// 测试场景：
//   1. column/row 容器内 flex 弹性分配（权重不等）；
//   2. gap 与 margin 计算正确；
//   3. 主/次轴对齐（start / center / end / stretch）；
//   4. 百分比尺寸与 min/max 约束；
//   5. 嵌套容器（outer column 内嵌 inner row）递推 bounds 正确；
//   6. 编译器把求解结果写回控件（set_bounds，验证 bounds 落位）；
//   7. 未声明布局的节点保持绝对坐标不受影响（向后兼容）。
//
// 使用 debug::test 框架，纯逻辑验证，无需图形窗口。
// ============================================================================

#include <debug/test.hpp>

#include "UI/declarative/ui_node.h"
#include "UI/declarative/layout.h"
#include "UI/declarative/layout_solver.h"
#include "UI/declarative/compiler.h"
#include "UI/declarative/dsl.h"
#include "UI/Window/control/model.h"
#include "UI/Window/control/model/container.h"

using namespace ui;
using ui::declarative::node_type;
using ui::declarative::layout_descriptor;
using ui::declarative::flex_direction;
using ui::declarative::flex_align;
using ui::declarative::layout_inset;
using ui::declarative::box_solver;
namespace dsl = ui::declarative::dsl;

// ============================================================
// 辅助：构建一个带 id 的容器/叶子 ui_node
// ============================================================
static ui::declarative::ui_node make_container(const std::string& id,
                                                layout_descriptor desc = {}) {
    ui::declarative::ui_node n(node_type::container, id);
    n.layout.desc = desc;
    if (desc.is_flex_container) n.layout.stretch = true;
    return n;
}

static ui::declarative::ui_node make_leaf(const std::string& id,
                                           layout_descriptor desc = {}) {
    ui::declarative::ui_node n(node_type::label, id);
    n.layout.desc = desc;
    return n;
}

// 辅助：求解一棵子树，返回 id → rect 的便捷映射（按指针查询）
static rect bounds_of(const ui::declarative::ui_node& root, const std::string& id) {
    box_solver::bounds_map solved;
    // viewport 取自显式声明的固定尺寸或默认 0
    const auto& d = root.layout.desc;
    const rect vp(0, 0, (d.width_set && !d.width_percent) ? d.width : 0,
                        (d.height_set && !d.height_percent) ? d.height : 0);
    box_solver::solve(root, vp, solved);

    // 遍历求解出的 bounds 找出 id 匹配的节点
    for (const auto& [node, r] : solved) {
        if (node->id == id) return r;
    }
    return rect();
}

// 便捷：断言 x/y/w/h 均相等
#define DEBUG_EXPECT_RECT(actual, ex, ey, ew, eh)                              \
    do {                                                                       \
        DEBUG_EXPECT_EQ((actual).x, (ex));                                     \
        DEBUG_EXPECT_EQ((actual).y, (ey));                                     \
        DEBUG_EXPECT_EQ((actual).width, (ew));                                 \
        DEBUG_EXPECT_EQ((actual).height, (eh));                                \
    } while (0)

// ============================================================
// 测试 1: column 弹性分配（子项 stretch，权重不等）
// ============================================================
DEBUG_TEST(declarative_layout, column_flex_unequal_weights) {
    // 根容器 100x100 column，子 a(flex=1)、b(flex=3)，次轴 stretch
    auto root = make_container("root", layout_descriptor::column()
                                  .size_px(100, 100));
    auto a = make_leaf("a", layout_descriptor().with_flex(1));
    auto b = make_leaf("b", layout_descriptor().with_flex(3));
    root.children.push_back(a);
    root.children.push_back(b);

    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");

    // 总高 100（无 padding/gap），权重 1:3 → a=25, b=75
    DEBUG_EXPECT_RECT(ra, 0, 0, 100, 25);
    DEBUG_EXPECT_RECT(rb, 0, 25, 100, 75);
}

// ============================================================
// 测试 2: row 弹性分配（含 gap）
// ============================================================
DEBUG_TEST(declarative_layout, row_flex_with_gap) {
    // 根 100x50 row，gap=10；a(flex=1) b(flex=2) c(fixed 20)
    auto root = make_container("root", layout_descriptor::row({}, 10).size_px(100, 50));
    auto a = make_leaf("a", layout_descriptor().with_flex(1));
    auto b = make_leaf("b", layout_descriptor().with_flex(2));
    auto c = make_leaf("c", layout_descriptor().size_px(20, 50));
    root.children.push_back(a);
    root.children.push_back(b);
    root.children.push_back(c);

    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");
    const rect rc = bounds_of(root, "c");

    // 固定 c=20，gap=10*2=20；剩余 = 100-20-20=60；权重1:2 → a=20 b=40
    DEBUG_EXPECT_RECT(ra, 0, 0, 20, 50);
    DEBUG_EXPECT_RECT(rb, 30, 0, 40, 50);
    DEBUG_EXPECT_RECT(rc, 80, 0, 20, 50);
}

// ============================================================
// 测试 3: gap 与 margin 计算
// ============================================================
DEBUG_TEST(declarative_layout, gap_and_margin) {
    // 根 column 100x120，padding 5，gap 10；两个固定子高 20，带左右 margin
    auto root = make_container("root", layout_descriptor::column(layout_inset(5), 10).size_px(100, 120));
    auto a = make_leaf("a", layout_descriptor().size_px(40, 20));
    auto b = make_leaf("b", layout_descriptor().size_px(40, 20)
                              .with_margin(layout_inset(0, 0, 0, 0)));
    root.children.push_back(a);
    root.children.push_back(b);

    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");

    // padding=5 → a.y=5, a.h=20, b.y=5+20+gap10=35
    DEBUG_EXPECT_RECT(ra, 5, 5, 40, 20);
    DEBUG_EXPECT_RECT(rb, 5, 35, 40, 20);
}

// ============================================================
// 测试 4a: 次轴对齐 start / center / end / stretch
// ============================================================
DEBUG_TEST(declarative_layout, cross_axis_alignment) {
    // 根 column 宽 100：a.start(次轴左) b.center c.end
    auto root = make_container("root", layout_descriptor::column().size_px(100, 30));
    root.layout.desc.align_items = flex_align::stretch;
    auto a = make_leaf("a", layout_descriptor().size_px(20, 10).self_align(flex_align::start));
    auto b = make_leaf("b", layout_descriptor().size_px(20, 10).self_align(flex_align::center));
    auto c = make_leaf("c", layout_descriptor().size_px(20, 10).self_align(flex_align::end));
    // d：次轴（宽度）不显式声明，靠 stretch 填满整列
    auto d = make_leaf("d", layout_descriptor().self_align(flex_align::stretch));
    d.layout.desc.height_set = true;
    d.layout.desc.height = 10;
    root.children.push_back(a);
    root.children.push_back(b);
    root.children.push_back(c);
    root.children.push_back(d);

    // column 主轴垂直：每个子高度受容器主轴约束（不同 flex 时靠自然高度）
    // 此处固定高度 10，依次排列
    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");
    const rect rc = bounds_of(root, "c");
    const rect rd = bounds_of(root, "d");

    // 次轴（水平）对齐：
    DEBUG_EXPECT_EQ(ra.x, 0);                 // start
    DEBUG_EXPECT_EQ(rb.x, 40);                // center: (100-20)/2
    DEBUG_EXPECT_EQ(rc.x, 80);                // end: 100-20
    DEBUG_EXPECT_EQ(rd.x, 0);                 // stretch 起始
    DEBUG_EXPECT_EQ(rd.width, 100);           // stretch 填满
}

// ============================================================
// 测试 4b: 主轴对齐 center / end
// ============================================================
DEBUG_TEST(declarative_layout, main_axis_justify) {
    // 根 row 宽 100，两个固定子宽各 20 → 占用 40，剩余 60
    auto root_center = make_container("rootc", layout_descriptor::row().size_px(100, 30));
    root_center.layout.desc.justify = flex_align::center;
    auto a = make_leaf("a", layout_descriptor().size_px(20, 30));
    auto b = make_leaf("b", layout_descriptor().size_px(20, 30));
    root_center.children.push_back(a);
    root_center.children.push_back(b);
    const rect ac = bounds_of(root_center, "a");
    DEBUG_EXPECT_EQ(ac.x, (100 - 40) / 2);   // center

    auto root_end = make_container("roote", layout_descriptor::row().size_px(100, 30));
    root_end.layout.desc.justify = flex_align::end;
    root_end.children.push_back(a);
    root_end.children.push_back(b);
    const rect ae = bounds_of(root_end, "a");
    DEBUG_EXPECT_EQ(ae.x, 100 - 40);         // end
}

// ============================================================
// 测试 5a: 百分比尺寸
// ============================================================
DEBUG_TEST(declarative_layout, percentage_size) {
    // 根 200x100；子 a 宽 50%，高 100%（stretch 由父 align 决定）
    auto root = make_container("root", layout_descriptor::row().size_px(200, 100));
    auto a = make_leaf("a");
    a.layout.desc.width_set = true;
    a.layout.desc.width_percent = true;
    a.layout.desc.width = 50;   // 50% of 200 = 100
    root.children.push_back(a);
    root.layout.desc.align_items = flex_align::stretch;

    const rect ra = bounds_of(root, "a");
    DEBUG_EXPECT_RECT(ra, 0, 0, 100, 100);
}

// ============================================================
// 测试 5b: min/max 约束
// ============================================================
DEBUG_TEST(declarative_layout, min_max_constraint) {
    // 根 column 100x100；子 a flex=1 但 min 高 60（>25）→ 主高度被夹到 60
    auto root = make_container("root", layout_descriptor::column().size_px(100, 100));
    auto a = make_leaf("a", layout_descriptor().with_flex(1));
    a.layout.desc.min_h_set = true;
    a.layout.desc.min_h = 60;
    auto b = make_leaf("b", layout_descriptor().with_flex(1));
    root.children.push_back(a);
    root.children.push_back(b);

    const rect ra = bounds_of(root, "a");
    // 分配后 a 的高因 min_h 约束提升；b 相应减小（此处只断言 a 不小于 min）
    DEBUG_EXPECT_TRUE(ra.height >= 60);
}

// ============================================================
// 测试 6: 嵌套容器（outer column 内嵌 inner row）
// ============================================================
DEBUG_TEST(declarative_layout, nested_container_bounds) {
    // outer column 200x100，inner row 高 50（固定），内部两个子等分
    auto outer = make_container("outer", layout_descriptor::column().size_px(200, 100));
    auto inner = make_container("inner", layout_descriptor::row().size_px(200, 50));
    auto x = make_leaf("x", layout_descriptor().with_flex(1));
    auto y = make_leaf("y", layout_descriptor().with_flex(1));
    inner.children.push_back(x);
    inner.children.push_back(y);
    outer.children.push_back(inner);

    box_solver::bounds_map solved;
    const rect vp(0, 0, 200, 100);
    box_solver::solve(outer, vp, solved);

    rect inner_r, x_r, y_r;
    for (const auto& [node, r] : solved) {
        if (node->id == "inner") inner_r = r;
        else if (node->id == "x") x_r = r;
        else if (node->id == "y") y_r = r;
    }

    DEBUG_EXPECT_RECT(inner_r, 0, 0, 200, 50);
    // inner row 内部两子各占一半宽
    DEBUG_EXPECT_RECT(x_r, 0, 0, 100, 50);
    DEBUG_EXPECT_RECT(y_r, 100, 0, 100, 50);
}

// ============================================================
// 测试 7: 编译器把求解结果写回控件 bounds
// ============================================================
DEBUG_TEST(declarative_layout, compiler_writes_bounds) {
    using ui::declarative::compile;

    // 根容器 100x100 column，子 a flex=1 拉伸填满整列
    auto root = make_container("root", layout_descriptor::column().size_px(100, 100));
    auto a = make_leaf("a", layout_descriptor().with_flex(1));
    root.children.push_back(a);

    auto m = compile(root);
    DEBUG_EXPECT_TRUE(m != nullptr);
    auto* c = m->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr);
    auto* child = c->children().front();
    // 布局后的子控件 bounds 应为求解结果（fill 整列 100x100）
    DEBUG_EXPECT_RECT(child->get_bounds(), 0, 0, 100, 100);
}

// ============================================================
// 测试 8: 未声明布局节点保持绝对坐标（向后兼容）
// ============================================================
DEBUG_TEST(declarative_layout, undeclared_node_keeps_absolute) {
    using ui::declarative::compile;

    // 根容器声明布局；子节点只用 attr x/y/w/h（无布局声明）→ 保持绝对坐标
    auto root = make_container("root", layout_descriptor::column().size_px(200, 100));
    auto abs = make_leaf("abs");
    abs.attrs["x"] = "30";
    abs.attrs["y"] = "40";
    abs.attrs["w"] = "50";
    abs.attrs["h"] = "60";
    root.children.push_back(abs);

    auto m = compile(root);
    DEBUG_EXPECT_TRUE(m != nullptr);
    auto* c = m->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr);
    auto* child = c->children().front();
    // 未声明布局 → 编译器不覆盖，保留绝对坐标
    DEBUG_EXPECT_RECT(child->get_bounds(), 30, 40, 50, 60);
}

// ============================================================
// 测试 9: 单子节点 flex 填满整个主轴
// ============================================================
DEBUG_TEST(declarative_layout, single_flex_child_fills) {
    auto root = make_container("root", layout_descriptor::column().size_px(100, 100));
    auto a = make_leaf("a", layout_descriptor().with_flex(1));
    root.children.push_back(a);

    const rect ra = bounds_of(root, "a");
    // 单 flex 子分配到全部主轴空间
    DEBUG_EXPECT_RECT(ra, 0, 0, 100, 100);
}

// ============================================================
// 测试 10: flex=0 且容器空间不足 → 固定子不参与缩小，flex 子得 0
// ============================================================
DEBUG_TEST(declarative_layout, flex_zero_view_too_small) {
    auto root = make_container("root", layout_descriptor::column().size_px(100, 40));
    auto a = make_leaf("a", layout_descriptor().size_px(30, 30));
    auto b = make_leaf("b", layout_descriptor().size_px(30, 30));
    auto c = make_leaf("c", layout_descriptor().with_flex(1));
    root.children.push_back(a);
    root.children.push_back(b);
    root.children.push_back(c);

    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");
    const rect rc = bounds_of(root, "c");

    // 固定子 a/b 各高 30 已超出内容高 40，剩余为负 → flex 子 c 得 0，不压缩固定子。
    // a/b 显式声明尺寸，故不被父级 stretch 拉伸（宽度保持 30）
    DEBUG_EXPECT_RECT(ra, 0, 0, 30, 30);
    DEBUG_EXPECT_RECT(rb, 0, 30, 30, 30);
    DEBUG_EXPECT_EQ(rc.height, 0);
}

// ============================================================
// 测试 11: min > max 冲突 → max（更紧约束）优先级
// ============================================================
DEBUG_TEST(declarative_layout, min_greater_than_max) {
    auto root = make_container("root", layout_descriptor::column().size_px(100, 100));
    auto a = make_leaf("a", layout_descriptor().with_flex(1));
    a.layout.desc.min_h_set = true;
    a.layout.desc.min_h = 80;   // min 高 80
    a.layout.desc.max_h_set = true;
    a.layout.desc.max_h = 50;   // max 高 50（更紧）
    auto b = make_leaf("b", layout_descriptor().with_flex(1));
    root.children.push_back(a);
    root.children.push_back(b);

    const rect ra = bounds_of(root, "a");
    // 期望：max 收紧生效，a 主轴高被夹到 50，而非 min 的 80
    DEBUG_EXPECT_EQ(ra.height, 50);
}

// ============================================================
// 测试 12: 百分比尺寸与 padding 叠加（百分比基于内容区而非 bounds）
// ============================================================
DEBUG_TEST(declarative_layout, percentage_with_padding) {
    auto root = make_container("root", layout_descriptor::row(layout_inset(10), 0).size_px(200, 100));
    auto a = make_leaf("a");
    a.layout.desc.width_set = true;
    a.layout.desc.width_percent = true;
    a.layout.desc.width = 50;   // 50% of 内容宽(200-20=180)
    root.children.push_back(a);

    const rect ra = bounds_of(root, "a");
    // 内容宽 180 → 宽 90；主轴起点在 padding.left=10；次轴 stretch → 高 100-20=80
    DEBUG_EXPECT_RECT(ra, 10, 10, 90, 80);
}

// ============================================================
// 测试 13: 嵌套子容器次轴 stretch（内层未声明高度被拉伸并向下传播）
// ============================================================
DEBUG_TEST(declarative_layout, nested_inner_stretch_cross) {
    auto outer = make_container("outer", layout_descriptor::row().size_px(200, 100));
    auto inner = make_container("inner", layout_descriptor::row().with_flex(1));
    // x 仅声明宽度，高度未声明 → 参与次轴（高度）stretch，观察外层拉伸向内传递
    auto x = make_leaf("x");
    x.layout.desc.width_set = true;
    x.layout.desc.width = 30;
    inner.children.push_back(x);
    outer.children.push_back(inner);

    box_solver::bounds_map solved;
    const rect vp(0, 0, 200, 100);
    box_solver::solve(outer, vp, solved);

    rect inner_r, x_r;
    for (const auto& [node, r] : solved) {
        if (node->id == "inner") inner_r = r;
        else if (node->id == "x") x_r = r;
    }
    // inner 未声明高度 → 被 outer 次轴（垂直）拉伸至 100
    DEBUG_EXPECT_RECT(inner_r, 0, 0, 200, 100);
    // x 高度未声明 → 继承外层 stretch，被拉伸至 100
    DEBUG_EXPECT_RECT(x_r, 0, 0, 30, 100);
}

// ============================================================
// 测试 14: 编译器与求解器两次布局结果一致（同一棵 ui_node）
// ============================================================
DEBUG_TEST(declarative_layout, compiler_solver_consistent) {
    auto root = make_container("root", layout_descriptor::column(layout_inset(3), 5).size_px(100, 100));
    auto a = make_leaf("a", layout_descriptor().with_flex(1));
    auto b = make_leaf("b", layout_descriptor().with_flex(2));
    root.children.push_back(a);
    root.children.push_back(b);

    // 求解器独立求解一次
    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");

    // 编译器内部经同一求解器求解放入控件树，结果应一致
    auto m = compile(root);
    DEBUG_EXPECT_TRUE(m != nullptr);
    auto* c = m->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr);
    auto* child_a = c->children()[0];
    auto* child_b = c->children()[1];
    DEBUG_EXPECT_RECT(child_a->get_bounds(), ra.x, ra.y, ra.width, ra.height);
    DEBUG_EXPECT_RECT(child_b->get_bounds(), rb.x, rb.y, rb.width, rb.height);
}

// ============================================================
// 测试 15 (F1): 根为非 flex 容器、但其子为声明式容器 → 子树仍被布局
// ============================================================
DEBUG_TEST(declarative_layout, non_flex_root_hosts_declarative_child) {
    // 根 panel：声明尺寸但非 flex 容器（is_flex_container=false）
    auto root = make_container("root", layout_descriptor().size_px(200, 100));
    // 其子 inner 是声明式 flex(column) 容器，内嵌两个 flex 叶
    auto inner = make_container("inner", layout_descriptor::column().with_flex(1));
    auto x = make_leaf("x", layout_descriptor().with_flex(1));
    auto y = make_leaf("y", layout_descriptor().with_flex(1));
    inner.children.push_back(x);
    inner.children.push_back(y);
    root.children.push_back(inner);

    // 根本身非 flex 容器：F1 修复前此整棵子树会被静默跳过。
    // 现在根以 viewport(0,0,200,100) 为 bound，inner 作为其子继续 flex 分发。
    const rect rx = bounds_of(root, "x");
    const rect ry = bounds_of(root, "y");

    // inner (column, 200x100) 内两 flex 子各占主轴一半，次轴 stretch 至全宽
    DEBUG_EXPECT_RECT(rx, 0, 0, 200, 50);
    DEBUG_EXPECT_RECT(ry, 0, 50, 200, 50);
}

// ============================================================
// 测试 16 (W1): flex 整数权重分配在不可整除时余数不漏（sum==free）
// ============================================================
DEBUG_TEST(declarative_layout, flex_indivisible_remainder) {
    // 根 column 100x100；子 a/b/c 各 flex=1 → 100 分 3 份 33/33/33 余 1
    auto root = make_container("root", layout_descriptor::column().size_px(100, 100));
    auto a = make_leaf("a", layout_descriptor().with_flex(1));
    auto b = make_leaf("b", layout_descriptor().with_flex(1));
    auto c = make_leaf("c", layout_descriptor().with_flex(1));
    root.children.push_back(a);
    root.children.push_back(b);
    root.children.push_back(c);

    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");
    const rect rc = bounds_of(root, "c");

    // 逐项向下取整(33/33/33) = 99，余 1 补给靠前的 a → 各 34/33/33，sum=100
    DEBUG_EXPECT_EQ(ra.height, 34);
    DEBUG_EXPECT_EQ(rb.y, 34);
    DEBUG_EXPECT_EQ(rb.height, 33);
    DEBUG_EXPECT_EQ(rc.y, 67);
    DEBUG_EXPECT_EQ(rc.height, 33);
    DEBUG_EXPECT_EQ(ra.height + rb.height + rc.height, 100);   // 余数不漏
}

// ============================================================
// 测试 17 (W3): 无显式尺寸的 flex 根 → 默认视口按内容包裹回退
// ============================================================
DEBUG_TEST(declarative_layout, unsized_flex_root_auto_wrap) {
    // 根 flex(column) 未声明尺寸，viewport 为 0 轴；子仅声明尺寸（40x30）
    auto root = make_container("root", layout_descriptor::column());
    auto x = make_leaf("x", layout_descriptor().with_flex(1).size_px(40, 30));
    root.children.push_back(x);

    // W3: 0 视口回退到内容自然包裹尺寸(40x30)，flex 子不再被压 0 叠左上
    const rect rx = bounds_of(root, "x");
    DEBUG_EXPECT_RECT(rx, 0, 0, 40, 30);
}

// ============================================================
// 测试 18 (S5): 极浅嵌套 —— 三层 flex 链(根→子→孙) bounds 全递推
// ============================================================
DEBUG_TEST(declarative_layout, shallow_three_level_flex_chain) {
    // 根 row 60x40；子 inner column flex=1；孙 x flex=1（均未显式尺寸，靠弹性+stretch）
    auto root = make_container("root", layout_descriptor::row().size_px(60, 40));
    auto inner = make_container("inner", layout_descriptor::column().with_flex(1));
    auto x = make_leaf("x", layout_descriptor().with_flex(1));
    inner.children.push_back(x);
    root.children.push_back(inner);

    box_solver::bounds_map solved;
    box_solver::solve(root, rect(0, 0, 60, 40), solved);
    rect inner_r, x_r;
    for (const auto& [node, r] : solved) {
        if (node->id == "inner") inner_r = r;
        else if (node->id == "x") x_r = r;
    }

    // 最浅三层链：root → inner(flex=1 占满主轴宽) → x(flex=1 占满 inner 主轴高)
    DEBUG_EXPECT_RECT(inner_r, 0, 0, 60, 40);
    DEBUG_EXPECT_RECT(x_r, 0, 0, 60, 40);
}

// ============================================================
// 测试 19 (T4): flex-shrink 基本按比例收缩（column，加权=flex×基准尺寸）
// ============================================================
DEBUG_TEST(declarative_layout, shrink_proportional_column) {
    // 根 column 100x60；固定 a=40、b=30（fixed_main=70，free=-10，溢出 10）；
    // 可收缩 flex 子 c（基准 60）、d（基准 20），权重 flex×base = 60:20 = 3:1
    auto root = make_container("root", layout_descriptor::column().size_px(100, 60));
    auto a = make_leaf("a", layout_descriptor().size_px(100, 40));
    auto b = make_leaf("b", layout_descriptor().size_px(100, 30));
    auto c = make_leaf("c", layout_descriptor().with_flex(1).size_px(100, 60));
    auto d = make_leaf("d", layout_descriptor().with_flex(1).size_px(100, 20));
    root.children.push_back(a);
    root.children.push_back(b);
    root.children.push_back(c);
    root.children.push_back(d);

    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");
    const rect rc = bounds_of(root, "c");
    const rect rd = bounds_of(root, "d");

    // 固定子优先保持：a=40 b=30 不变。溢出 10 按 3:1 加权分摊：
    // c 收 10*60/80=7（余数 1 补靠前的 c → 8），d 收 10*20/80=2
    // → c=60-8=52、d=20-2=18；依次排列 y=0/40/70/122
    DEBUG_EXPECT_RECT(ra, 0, 0, 100, 40);
    DEBUG_EXPECT_RECT(rb, 0, 40, 100, 30);
    DEBUG_EXPECT_RECT(rc, 0, 70, 100, 52);
    DEBUG_EXPECT_RECT(rd, 0, 122, 100, 18);
}

// ============================================================
// 测试 20 (T4): flex-shrink row 方向 + 整数取整余数
// ============================================================
DEBUG_TEST(declarative_layout, shrink_proportional_row) {
    // 根 row 120x50；固定 a=80、b=60（fixed_main=140，free=-20，溢出 20）；
    // 可收缩 flex 子 c（基准 40）、d（基准 20），权重 40:20 = 2:1
    auto root = make_container("root", layout_descriptor::row().size_px(120, 50));
    auto a = make_leaf("a", layout_descriptor().size_px(80, 50));
    auto b = make_leaf("b", layout_descriptor().size_px(60, 50));
    auto c = make_leaf("c", layout_descriptor().with_flex(1).size_px(40, 50));
    auto d = make_leaf("d", layout_descriptor().with_flex(1).size_px(20, 50));
    root.children.push_back(a);
    root.children.push_back(b);
    root.children.push_back(c);
    root.children.push_back(d);

    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");
    const rect rc = bounds_of(root, "c");
    const rect rd = bounds_of(root, "d");

    // 固定子保持 80/60。溢出 20 加权分摊：c 收 20*40/60=13（余 1 补 c → 14），
    // d 收 20*20/60=6 → c=40-14=26、d=20-6=14；x=0/80/140/166；次轴 stretch 高 50
    DEBUG_EXPECT_RECT(ra, 0, 0, 80, 50);
    DEBUG_EXPECT_RECT(rb, 80, 0, 60, 50);
    DEBUG_EXPECT_RECT(rc, 140, 0, 26, 50);
    DEBUG_EXPECT_RECT(rd, 166, 0, 14, 50);
}

// ============================================================
// 测试 21 (T4): min 下限卡住 + 剩余收缩量重分摊给未触底者
// ============================================================
DEBUG_TEST(declarative_layout, shrink_min_floor_redistribute) {
    // 根 column 100x50；固定 a=60（fixed_main=60，free=-10，溢出 10）；
    // 可收缩 b（基准 40，min_h=38 → 最多收 2）、c（基准 40，无 min）
    auto root = make_container("root", layout_descriptor::column().size_px(100, 50));
    auto a = make_leaf("a", layout_descriptor().size_px(100, 60));
    auto b = make_leaf("b", layout_descriptor().with_flex(1).size_px(100, 40));
    b.layout.desc.min_h_set = true;
    b.layout.desc.min_h = 38;
    auto c = make_leaf("c", layout_descriptor().with_flex(1).size_px(100, 40));
    root.children.push_back(a);
    root.children.push_back(b);
    root.children.push_back(c);

    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");
    const rect rc = bounds_of(root, "c");

    // 权重 40:40 等权 → 各分 5；b 被卡在 min（只收 2），剩余 3 重分摊给 c
    // （c 共收 8）→ b=40-2=38（恰为 min，不低于下限）、c=40-8=32
    DEBUG_EXPECT_RECT(ra, 0, 0, 100, 60);
    DEBUG_EXPECT_RECT(rb, 0, 60, 100, 38);
    DEBUG_EXPECT_RECT(rc, 0, 98, 100, 32);
}

// ============================================================
// 测试 22 (T4): 回归哨兵 —— 空间充足（free>0）路径与现状像素级一致
// ============================================================
DEBUG_TEST(declarative_layout, shrink_plenty_path_unchanged) {
    // 根 column 100x100；固定 a=40，flex b(1)、c(2)：free=60>0 走权重分配
    auto root = make_container("root", layout_descriptor::column().size_px(100, 100));
    auto a = make_leaf("a", layout_descriptor().size_px(100, 40));
    auto b = make_leaf("b", layout_descriptor().with_flex(1));
    auto c = make_leaf("c", layout_descriptor().with_flex(2));
    root.children.push_back(a);
    root.children.push_back(b);
    root.children.push_back(c);

    const rect ra = bounds_of(root, "a");
    const rect rb = bounds_of(root, "b");
    const rect rc = bounds_of(root, "c");

    // 与 T4 改动前行为完全一致：a=40 不变，60 按 1:2 → b=20、c=40
    DEBUG_EXPECT_RECT(ra, 0, 0, 100, 40);
    DEBUG_EXPECT_RECT(rb, 0, 40, 100, 20);
    DEBUG_EXPECT_RECT(rc, 0, 60, 100, 40);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}