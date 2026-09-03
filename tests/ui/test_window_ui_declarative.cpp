// ============================================================================
// @file test_window_ui_declarative.cpp
// @brief 声明式可重排视图测试（T1）—— mount + relayout + 标题栏抹除
//
// 覆盖需求缺口：
//   1. 声明式视图挂载后可重排：relayout 用新 viewport 重新求解并回填现有控件
//      bounds（对比重排前后 bounds 不同且正确），复用 box_solver，不加建控件。
//   2. 自绘标题栏抹除：content_viewport 从窗口画布扣除标题栏高度，使顶层声明式
//      内容落在「标题栏之下」（有标题栏下移 height、无标题栏不下移）。
//   3. scene 层 resize → 自动重排链：view 挂载后自动注册钩子，scene::on_resize
//      触发时视图以「标题栏之下」视口重排。
//   4. 与 compiler / layout_solver 字段一致性：relayout 写回的结果与独立求解
//      同一棵 ui_node 的结果一致。
//
// 使用 debug::test 框架，纯逻辑验证，无需图形窗口。
// ============================================================================

#include <debug/test.hpp>

#include <functional>
#include <vector>

#include "UI/declarative/ui_node.h"
#include "UI/declarative/layout.h"
#include "UI/declarative/layout_solver.h"
#include "UI/declarative/view.h"
#include "UI/Window/scene.h"
#include "UI/Window/control/model.h"
#include "UI/Window/control/model/container.h"

using namespace ui;
using ui::declarative::node_type;
using ui::declarative::layout_descriptor;
using ui::declarative::box_solver;
using ui::declarative::view;

// 便捷断言 x/y/w/h 均相等
#define DEBUG_EXPECT_RECT(actual, ex, ey, ew, eh)                              \
    do {                                                                       \
        DEBUG_EXPECT_EQ((actual).x, (ex));                                     \
        DEBUG_EXPECT_EQ((actual).y, (ey));                                     \
        DEBUG_EXPECT_EQ((actual).width, (ew));                                 \
        DEBUG_EXPECT_EQ((actual).height, (eh));                                \
    } while (0)

namespace {

// 构建一个 flex column 根容器（200x200），内含两个 flex=1 的叶子 a/b
ui::declarative::ui_node make_flex_column_root() {
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 200);
    root.layout.stretch = true;

    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    ui::declarative::ui_node b(node_type::label, "b");
    b.layout.desc = layout_descriptor().with_flex(1);
    root.children.push_back(std::move(a));
    root.children.push_back(std::move(b));
    return root;
}

// 以「挂载后的根控件 → 索引 i 的子控件」读取 bounds
rect child_bounds(control::model* root_model, size_t i) {
    if (!root_model) return rect();
    auto* c = root_model->get<control::container>();
    if (!c || i >= c->children().size()) return rect();
    return c->children()[i]->get_bounds();
}

// 就地配置一棵携带自绘标题栏（启用、指定高度）的 scene 并返回其引用
scene& init_scene_with_titlebar(scene& sc, int w, int h, int tb_height) {
    sc.set_size(w, h);
    window_theme wt;
    wt.titlebar.enabled = true;
    wt.titlebar.height  = tb_height;
    sc.init_titlebar(wt, "标题");
    return sc;
}

} // namespace

// ============================================================
// 测试 1: 挂载后的声明式视图可重排 —— relayout 用新 viewport 重算 bounds
// ============================================================
DEBUG_TEST(window_ui_declarative, relayout_recomputes_bounds) {
    scene sc;
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    // 初始（由 mount 内 compile 求解，viewport=声明尺寸 200x200）：
    // a、b 各 flex=1 → 主轴高各 100
    const rect old_a = child_bounds(v.root_model(), 0);
    const rect old_b = child_bounds(v.root_model(), 1);
    DEBUG_EXPECT_EQ(old_a.height, 100);
    DEBUG_EXPECT_EQ(old_b.y, 100);

    // 用新 viewport 重排：200x400 视口 → 主轴 total=400，两 flex 各 200
    v.relayout(rect(0, 0, 200, 400));
    const rect new_a = child_bounds(v.root_model(), 0);
    const rect new_b = child_bounds(v.root_model(), 1);

    // 结果不同（确为重排生效）
    DEBUG_EXPECT_TRUE(new_a.height != old_a.height);
    // 且正确
    DEBUG_EXPECT_RECT(new_a, 0, 0, 200, 200);
    DEBUG_EXPECT_RECT(new_b, 0, 200, 200, 200);
}

// ============================================================
// 测试 2: relayout 不复编译、不改树结构（控件与根模型地址不变）
// ============================================================
DEBUG_TEST(window_ui_declarative, relayout_keeps_controls) {
    scene sc;
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    auto* root_before = v.root_model();
    auto* a_before = root_before->get<control::container>()->children()[0];

    v.relayout(rect(0, 0, 300, 300));

    // 根模型地址与控件地址均不变（未重建控件树）
    DEBUG_EXPECT_TRUE(v.root_model() == root_before);
    DEBUG_EXPECT_TRUE(root_before->get<control::container>()->children()[0] == a_before);
    // 但 bounds 已按新视口更新
    DEBUG_EXPECT_EQ(child_bounds(v.root_model(), 0).height, 150);
}

// ============================================================
// 测试 3: 标题栏抹除 —— 无标题栏不下移，有标题栏视口自动下移 height
// ============================================================
DEBUG_TEST(window_ui_declarative, titlebar_viewport_deduction) {
    // 无标题栏：从 (0,0) 开始，视为填充整个画布
    {
        scene sc;
        sc.set_size(200, 100);
        const rect vp = view::content_viewport(sc, 200, 100);
        DEBUG_EXPECT_RECT(vp, 0, 0, 200, 100);
    }

    // 有标题栏：顶部向下偏移 height（40），可用高度 = h - 40
    {
        scene sc;
        init_scene_with_titlebar(sc, 200, 100, 40);
        const rect vp = view::content_viewport(sc, 200, 100);
        DEBUG_EXPECT_RECT(vp, 0, 40, 200, 60);
    }
}

// ============================================================
// 测试 4a: 有标题栏 —— 顶层声明式内容不落入标题栏区
// ============================================================
DEBUG_TEST(window_ui_declarative, titlebar_content_below) {
    scene sc;
    init_scene_with_titlebar(sc, 200, 120, 32);
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    // 以「标题栏之下」的窗口内容区重排：视口 = (0,32,200,88)
    v.relayout_in_window(sc, 200, 120);
    const rect a = child_bounds(v.root_model(), 0);
    // 顶层叶子起始 y 恰好等于标题栏高度（即不落在 0..32 的标题栏区）
    DEBUG_EXPECT_EQ(a.y, 32);
    DEBUG_EXPECT_TRUE(a.y >= 32);
    // 总可用高度扣除标题栏：88 ÷ 2 = 44
    DEBUG_EXPECT_EQ(a.height, 44);
}

// ============================================================
// 测试 4b: 无标题栏 —— relayout_in_window 从画布顶部开始（不下移）
// ============================================================
DEBUG_TEST(window_ui_declarative, no_titlebar_content_from_top) {
    scene sc;
    sc.set_size(200, 120);
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    v.relayout_in_window(sc, 200, 120);
    const rect a = child_bounds(v.root_model(), 0);
    DEBUG_EXPECT_EQ(a.y, 0);          // 无标题栏 → 不下移
    DEBUG_EXPECT_EQ(a.height, 60);    // 120 ÷ 2
}

// ============================================================
// 测试 5: scene resize → 声明式视图自动重排（自动挂接链）
// ============================================================
DEBUG_TEST(window_ui_declarative, scene_resize_auto_relayout) {
    scene sc;
    init_scene_with_titlebar(sc, 200, 120, 32);
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);   // 挂载时自动注册 scene resize 钩子
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    // 初始：画布 200x120，标题栏 32 → 可用 88，子高 44
    //（mount 已按声明尺寸 200x200 求解，随后由 resize 覆盖）→ 先手动触发一次基线
    v.relayout_in_window(sc, 200, 120);
    DEBUG_EXPECT_EQ(child_bounds(v.root_model(), 0).height, 44);

    // 改变窗口尺寸（无需显式调用 relayout）：sc.on_resize 应自动触发视图重排
    sc.on_resize(200, 200);           // 可用高 = 200-32=168 → 子高 84
    const rect a = child_bounds(v.root_model(), 0);
    DEBUG_EXPECT_EQ(a.y, 32);         // 仍在标题栏之下
    DEBUG_EXPECT_EQ(a.height, 84);    // 168 ÷ 2

    sc.on_resize(400, 120);           // 可用宽 400、高 88 → 子高 44，宽 400
    const rect a2 = child_bounds(v.root_model(), 0);
    DEBUG_EXPECT_EQ(a2.height, 44);
    DEBUG_EXPECT_EQ(a2.width, 400);
}

// ============================================================
// 测试 6: 与 layout_solver 一致性 —— relayout 写回结果 == 独立求解结果
// ============================================================
DEBUG_TEST(window_ui_declarative, relayout_matches_solver) {
    scene sc;
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    const rect vp(0, 0, 320, 260);
    v.relayout(vp);

    // 独立求解同一棵 ui_node 树（view 持有树）得到基准
    box_solver::bounds_map solved;
    box_solver::solve(*v.root_node(), vp, solved);

    // 遍历 view 持有的树，按 id 与控件对照写回结果是否一致（std::function 支持递归）
    const auto* root_node = v.root_node();
    std::function<void(const ui::declarative::ui_node&, control::control_base*)> walk;
    walk = [&](const ui::declarative::ui_node& n, control::control_base* ctrl) {
        const auto it = solved.find(&n);
        if (it != solved.end()) {
            const rect r = ctrl->get_bounds();
            DEBUG_EXPECT_EQ(r.x, it->second.x);
            DEBUG_EXPECT_EQ(r.y, it->second.y);
            DEBUG_EXPECT_EQ(r.width, it->second.width);
            DEBUG_EXPECT_EQ(r.height, it->second.height);
        }
        // 子控件（root 为 container）
        const auto* c = v.root_model()->get<control::container>();
        auto children = c ? c->children() : std::vector<control::control_base*>{};
        size_t idx = 0;
        for (const auto& child : n.children) {
            if (idx < children.size()) {
                walk(child, children[idx]);
                ++idx;
            }
        }
    };
    walk(*root_node, v.root_model()->get_control());
}

// ============================================================
// 测试 7: 绝对坐标（未声明布局）节点不被重排覆盖（向后兼容）
// ============================================================
DEBUG_TEST(window_ui_declarative, absolute_node_untouched_by_relayout) {
    scene sc;
    // 根声明布局（flex column）；但子 abs 仅用 attr x/y/w/h（无布局声明）
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(300, 200);
    root.layout.stretch = true;

    ui::declarative::ui_node abs(node_type::label, "abs");
    abs.attrs["x"] = "50";
    abs.attrs["y"] = "60";
    abs.attrs["w"] = "70";
    abs.attrs["h"] = "80";
    root.children.push_back(std::move(abs));

    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    // 重排到另一视口：未声明布局的控件保持绝对坐标
    v.relayout(rect(0, 0, 500, 400));
    const rect r = child_bounds(v.root_model(), 0);
    DEBUG_EXPECT_RECT(r, 50, 60, 70, 80);
}

// ============================================================
// 测试 8: relayout 幂等 —— 同一视口重复重排结果一致、不复编译
// ============================================================
DEBUG_TEST(window_ui_declarative, relayout_idempotent) {
    scene sc;
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    const rect vp(0, 0, 250, 150);
    v.relayout(vp);
    const rect r1 = child_bounds(v.root_model(), 0);
    const rect r2 = child_bounds(v.root_model(), 1);
    auto* a_before = v.root_model()->get<control::container>()->children()[0];

    // 再次以同一视口重排：bounds 不变（幂等），控件地址不变（不重建）
    v.relayout(vp);
    v.relayout(vp);
    DEBUG_EXPECT_RECT(child_bounds(v.root_model(), 0), r1.x, r1.y, r1.width, r1.height);
    DEBUG_EXPECT_RECT(child_bounds(v.root_model(), 1), r2.x, r2.y, r2.width, r2.height);
    DEBUG_EXPECT_TRUE(v.root_model()->get<control::container>()->children()[0] == a_before);

    // 具体正确值：250 宽 / 150 高 ÷ 2 flex → 各 75
    DEBUG_EXPECT_RECT(child_bounds(v.root_model(), 0), 0, 0, 250, 75);
}

// ============================================================
// 测试 9: resize/重排视口为 0 或负 —— 不崩溃、链正常、可恢复正常
// ============================================================
DEBUG_TEST(window_ui_declarative, resize_zero_negative_safe) {
    scene sc;
    init_scene_with_titlebar(sc, 200, 120, 32);
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    // 缩小到 0 / 负尺寸：真实 resize 链与直接 relayout 均不应崩溃
    sc.on_resize(0, 0);
    sc.on_resize(-100, -100);
    v.relayout(rect(0, 0, -50, -20));
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);   // 对象仍有效

    // 恢复到正常尺寸后重排仍正确（可用高 = 300-32=268 → 各 134）
    sc.on_resize(400, 300);
    DEBUG_EXPECT_RECT(child_bounds(v.root_model(), 0), 0, 32, 400, 134);
}

// ============================================================
// 测试 10: 自绘标题栏高度大于窗口高度 —— 可用高钳为 0、内容仍在标题栏下
// ============================================================
DEBUG_TEST(window_ui_declarative, titlebar_gt_window_height) {
    scene sc;
    init_scene_with_titlebar(sc, 100, 50, 120);   // 标题栏 120 > 窗口高 50
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    // 可用视口高度被钳为 0（不出现负高）
    const rect vp = view::content_viewport(sc, 100, 50);
    DEBUG_EXPECT_RECT(vp, 0, 120, 100, 0);

    // 重排不崩溃，顶层内容仍从标题栏高度之下（y>=120）开始，不进标题栏区
    v.relayout_in_window(sc, 100, 50);
    const rect a = child_bounds(v.root_model(), 0);
    DEBUG_EXPECT_TRUE(a.y >= 120);
}

// ============================================================
// 测试 11: 多个声明式视图挂到同一 scene —— 各自重排、互不干扰
// ============================================================
DEBUG_TEST(window_ui_declarative, multi_view_same_scene) {
    scene sc;
    init_scene_with_titlebar(sc, 300, 200, 20);
    auto root1 = make_flex_column_root();
    auto root2 = make_flex_column_root();
    auto v1 = view::mount(sc, root1);
    auto v2 = view::mount(sc, root2);
    DEBUG_EXPECT_TRUE(v1.root_model() != nullptr && v2.root_model() != nullptr);

    // scene resize → 两视图都被自动重排（各独立求解）
    sc.on_resize(400, 260);   // 可用高 = 260-20=240 → 各 120
    DEBUG_EXPECT_EQ(child_bounds(v1.root_model(), 0).height, 120);
    DEBUG_EXPECT_EQ(child_bounds(v2.root_model(), 0).height, 120);
    DEBUG_EXPECT_EQ(child_bounds(v1.root_model(), 0).y, 20);
    DEBUG_EXPECT_EQ(child_bounds(v2.root_model(), 0).y, 20);

    // v1 独立重排不影响 v2
    v1.relayout(rect(0, 0, 200, 100));
    DEBUG_EXPECT_EQ(child_bounds(v1.root_model(), 0).height, 50);
    DEBUG_EXPECT_EQ(child_bounds(v2.root_model(), 0).height, 120);
}

// ============================================================
// 测试 12: view 析构后 scene.on_resize 不崩溃（钩子随析构移除、无悬垂）
// ============================================================
DEBUG_TEST(window_ui_declarative, view_destroyed_on_resize_safe) {
    scene sc;   // scene 先声明 → 后于 view 析构，全程存活
    init_scene_with_titlebar(sc, 200, 120, 32);

    {
        auto root = make_flex_column_root();
        auto v = view::mount(sc, root);
        DEBUG_EXPECT_TRUE(v.root_model() != nullptr);
        sc.on_resize(300, 300);   // 挂载期间正常触达
        DEBUG_EXPECT_EQ(child_bounds(v.root_model(), 0).height, (300 - 32) / 2);
    }   // v 析构 → 应移除其 resize 钩子

    // 视图销毁后再 resize：不崩溃、无悬垂回调
    sc.on_resize(400, 400);
    sc.on_resize(-10, -10);
}

// ============================================================
// 测试 13: view 移动后 resize 钩子仍正确重定向（移动语义 + 稳定挂接控制块）
// ============================================================
DEBUG_TEST(window_ui_declarative, view_move_keeps_resize_hook) {
    scene sc;
    init_scene_with_titlebar(sc, 200, 120, 32);
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    auto v2 = std::move(v);           // 移动：钩子控制块随 v2 存活并重定向到 v2
    DEBUG_EXPECT_TRUE(v2.root_model() != nullptr);
    DEBUG_EXPECT_TRUE(v.root_model() == nullptr);   // 移动后旧对象为空

    // 移动后 scene resize 仍能正确重排到新地址 v2
    sc.on_resize(400, 260);           // 可用高 = 260-32=228 → 各 114
    DEBUG_EXPECT_RECT(child_bounds(v2.root_model(), 0), 0, 32, 400, 114);
}

// ============================================================
// 测试 14: W2 首帧布局 —— mount 时 scene 已有尺寸，首帧即按「标题栏之下」重排
// ============================================================
DEBUG_TEST(window_ui_declarative, mount_first_frame_layout_below_titlebar) {
    scene sc;
    init_scene_with_titlebar(sc, 200, 120, 32);   // 挂载前已设尺寸 + 自绘标题栏
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);   // 注册钩子后应立刻按内容视口布局，无需首个 on_resize
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);
    // 顶层叶子起始 y 恰好为标题栏高度、可用高 88÷2=44，即首帧即落在标题栏之下
    DEBUG_EXPECT_RECT(child_bounds(v.root_model(), 0), 0, 32, 200, 44);
}

// ============================================================
// 测试 15: 显式 unmount —— 移除钩子并摘除根模型，幂等、后续 resize 安全
// ============================================================
DEBUG_TEST(window_ui_declarative, unmount_decouples_scene) {
    scene sc;
    init_scene_with_titlebar(sc, 200, 120, 32);
    auto root = make_flex_column_root();
    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    v.unmount();
    DEBUG_EXPECT_TRUE(v.root_model() == nullptr);   // 根模型已摘除（引用清空）
    v.unmount();                                    // 幂等：二次卸载安全
    DEBUG_EXPECT_TRUE(sc.get_controls().empty());   // 根模型已从 scene 移除
    sc.on_resize(400, 300);                         // 卸载后 resize 不触达已移除视图
    sc.on_resize(-10, -10);
}

// ============================================================
// 测试 16: scene 先于 view 析构（多窗口）—— 不悬垂、析构安全
// ============================================================
DEBUG_TEST(window_ui_declarative, scene_destroyed_before_view_safe) {
    // 多窗口场景：scene 由 unique_ptr 持有，可在 view 之前析构
    std::unique_ptr<scene> sp = std::make_unique<scene>();
    init_scene_with_titlebar(*sp, 200, 120, 32);
    auto root = make_flex_column_root();
    auto v = view::mount(*sp, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    sp.reset();                 // scene 先析构 → 钩子表/根模型随之销毁
    // scene 失效后 view 的 unmount / ~view 都须经存续令牌跳过悬垂解引用
    v.unmount();
    // v 持续存活至作用域末，由 ~view 再做一次安全清理（不得崩溃/UB）
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}