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
#include "UI/declarative/data_binding.h"      // T3：token_binding_index 纯函数
#include "UI/declarative/theme_tokens.h"      // T3：令牌解析对照
#include "UI/Window/theme.h"                  // T3：theme_manager::palette()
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
// 测试 17: T2 响应式 —— set_state 后绑定 text 的控件文本变化
// ============================================================
DEBUG_TEST(window_ui_declarative, set_state_updates_bound_text) {
    scene sc;
    // 构造带绑定的树：a 的 attrs["text"]="@{title}"、b 的结构化 text="@{greeting}"
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 200);
    root.layout.stretch = true;

    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["text"] = "@{title}";
    ui::declarative::ui_node b(node_type::label, "b");
    b.layout.desc = layout_descriptor().with_flex(1);
    b.text = "@{greeting}";
    root.children.push_back(std::move(a));
    root.children.push_back(std::move(b));

    ui::declarative::state_env env;
    env["title"]    = "初始标题";
    env["greeting"] = "你好";
    auto v = view::mount(sc, root, env);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    auto* c = v.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr && c->children().size() == 2);
    // 挂载时同步求值：绑定已按 env 回填
    DEBUG_EXPECT_EQ(c->children()[0]->get_text(), std::string("初始标题"));
    DEBUG_EXPECT_EQ(c->children()[1]->get_text(), std::string("你好"));

    // set_state：绑定 title 的 a 文本变化
    v.set_state("title", "更新标题");
    DEBUG_EXPECT_EQ(c->children()[0]->get_text(), std::string("更新标题"));
    // 绑定 greeting 的 b 不受影响（不同 key 的局部性）
    DEBUG_EXPECT_EQ(c->children()[1]->get_text(), std::string("你好"));

    // 结构化 text 通道同样响应
    v.set_state("greeting", " hello");
    DEBUG_EXPECT_EQ(c->children()[1]->get_text(), std::string(" hello"));
}

// ============================================================
// 测试 18: T2 响应式局部性 —— 未受影响控件不被重写（text/bounds 不变）
// ============================================================
DEBUG_TEST(window_ui_declarative, set_state_locality_unaffected) {
    scene sc;
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(300, 200);
    root.layout.stretch = true;

    // bound：绑定 @{title}；static_label：纯静态 text；abs：绝对坐标静态节点
    ui::declarative::ui_node bound(node_type::label, "bound");
    bound.layout.desc = layout_descriptor().with_flex(1);
    bound.attrs["text"] = "@{title}";
    ui::declarative::ui_node static_label(node_type::label, "static_label");
    static_label.layout.desc = layout_descriptor().with_flex(1);
    static_label.text = "静态文本";
    ui::declarative::ui_node abs(node_type::label, "abs");
    abs.attrs["x"] = "11"; abs.attrs["y"] = "22";
    abs.attrs["w"] = "33"; abs.attrs["h"] = "44";
    abs.text = "绝对节点";
    root.children.push_back(std::move(bound));
    root.children.push_back(std::move(static_label));
    root.children.push_back(std::move(abs));

    ui::declarative::state_env env;
    env["title"] = "旧值";
    auto v = view::mount(sc, root, env);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    auto* c = v.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr && c->children().size() == 3);
    const std::string static_before = c->children()[1]->get_text();
    const rect abs_before = c->children()[2]->get_bounds();

    v.set_state("title", "新值");
    // 绑定控件已更新
    DEBUG_EXPECT_EQ(c->children()[0]->get_text(), std::string("新值"));
    // 静态控件 text 不被重写
    DEBUG_EXPECT_EQ(c->children()[1]->get_text(), static_before);
    DEBUG_EXPECT_EQ(c->children()[1]->get_text(), std::string("静态文本"));
    // 绝对坐标静态控件 bounds 不被 set_state 触碰（局部性：不绕过布局通道）
    const rect abs_after = c->children()[2]->get_bounds();
    DEBUG_EXPECT_RECT(abs_after, abs_before.x, abs_before.y, abs_before.width, abs_before.height);
}

// ============================================================
// 测试 19: T2 —— 未注册 key 无副作用（所有控件保持不变）
// ============================================================
DEBUG_TEST(window_ui_declarative, set_state_unknown_key_no_side_effect) {
    scene sc;
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 100);
    root.layout.stretch = true;

    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["text"] = "@{known}";
    ui::declarative::ui_node b(node_type::label, "b");
    b.layout.desc = layout_descriptor().with_flex(1);
    b.text = "固定";
    root.children.push_back(std::move(a));
    root.children.push_back(std::move(b));

    ui::declarative::state_env env;
    env["known"] = "原值";
    auto v = view::mount(sc, root, env);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    auto* c = v.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr && c->children().size() == 2);
    const rect a_before = c->children()[0]->get_bounds();

    // 未注册 key：无任何回填副作用
    v.set_state("unknown_key", "任意值");
    DEBUG_EXPECT_EQ(c->children()[0]->get_text(), std::string("原值"));
    DEBUG_EXPECT_EQ(c->children()[1]->get_text(), std::string("固定"));
    const rect a_after = c->children()[0]->get_bounds();
    DEBUG_EXPECT_RECT(a_after, a_before.x, a_before.y, a_before.width, a_before.height);

    // 未注册后再注册同名 key 的合法更新仍正常（env 已被更新，绑定求值不受污染）
    v.set_state("known", "新值");
    DEBUG_EXPECT_EQ(c->children()[0]->get_text(), std::string("新值"));
}

// ============================================================
// 测试 20: T2 —— set_state 与 relayout 共存（状态回填不因重排丢失）
// ============================================================
DEBUG_TEST(window_ui_declarative, set_state_then_relayout_coexist) {
    scene sc;
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 200);
    root.layout.stretch = true;

    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["text"] = "@{title}";
    ui::declarative::ui_node b(node_type::label, "b");
    b.layout.desc = layout_descriptor().with_flex(1);
    b.text = "固定";
    root.children.push_back(std::move(a));
    root.children.push_back(std::move(b));

    ui::declarative::state_env env;
    env["title"] = "挂载时";
    auto v = view::mount(sc, root, env);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);
    auto* c = v.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr);

    // 先 set_state 再 relayout：文本回填不被重排覆盖
    v.set_state("title", "响应式值");
    DEBUG_EXPECT_EQ(c->children()[0]->get_text(), std::string("响应式值"));
    v.relayout(rect(0, 0, 200, 400));
    DEBUG_EXPECT_EQ(c->children()[0]->get_text(), std::string("响应式值"));
    DEBUG_EXPECT_EQ(c->children()[1]->get_text(), std::string("固定"));
    // 且 relayout 确实生效（bounds 已按新视口更新：400÷2=200）
    DEBUG_EXPECT_EQ(c->children()[0]->get_bounds().height, 200);

    // 反向顺序：先 relayout 再 set_state，回填同样正常
    v.relayout(rect(0, 0, 100, 100));
    v.set_state("title", "再次更新");
    DEBUG_EXPECT_EQ(c->children()[0]->get_text(), std::string("再次更新"));
    DEBUG_EXPECT_EQ(c->children()[0]->get_bounds().height, 50);   // 100÷2
}

// ============================================================
// 测试 21: T2 —— mount 失败（空视图）时 set_state 静默无操作
// ============================================================
DEBUG_TEST(window_ui_declarative, set_state_on_failed_mount_no_op) {
    scene sc;
    // 未识别类型 → compile 失败 → 空视图（root_model()==nullptr）
    ui::declarative::ui_node bad(node_type::undefined, "bad");
    bad.type_name = "no_such_control_type";
    auto v = view::mount(sc, bad);
    DEBUG_EXPECT_TRUE(v.root_model() == nullptr);

    // 契约：静默无操作，不崩溃、不产生副作用
    v.set_state("any_key", "any_value");
    DEBUG_EXPECT_TRUE(v.root_model() == nullptr);

    // 未挂载视图（默认构造）同样安全
    view empty;
    empty.set_state("any_key", "any_value");
}

// ============================================================
// 测试 22: T3 令牌反向索引 —— 仅登记颜色属性中的令牌分支
// ============================================================
DEBUG_TEST(window_ui_declarative, token_index_registers_tokens_only) {
    ui::declarative::ui_node root(node_type::container, "root");
    // 令牌：${pal.xxx} 形态
    root.attrs["bg"] = "${pal.surface}";
    // 令牌：裸令牌名
    root.attrs["color"] = "on_surface";
    // 硬编码 hex：不登记
    root.attrs["background_color"] = "#FF0000";
    // 非法值：不登记
    root.attrs["text_color"] = "not_a_color";
    // 非颜色属性即便值是令牌名也不登记
    root.attrs["x"] = "primary";

    ui::declarative::ui_node child(node_type::label, "child");
    child.attrs["fg"] = "${pal.on_surface}";
    child.attrs["bg"] = "#00FF0080";     // 8 位 hex 同样不登记
    root.children.push_back(std::move(child));

    ui::declarative::token_binding_index index;
    ui::declarative::build_token_binding_index(root, index);

    // ${pal.surface} → 键 "surface"；裸 "on_surface" → 键 "on_surface"；
    // child 的 ${pal.on_surface} 追加到同一键
    DEBUG_EXPECT_EQ(index.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(index["surface"].size(), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(index["surface"][0].property, std::string("bg"));
    DEBUG_EXPECT_EQ(index["surface"][0].raw_value, std::string("${pal.surface}"));
    DEBUG_EXPECT_TRUE(index["surface"][0].node == &root);

    DEBUG_EXPECT_EQ(index["on_surface"].size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(index["on_surface"][0].property, std::string("color"));
    DEBUG_EXPECT_EQ(index["on_surface"][0].raw_value, std::string("on_surface"));
    DEBUG_EXPECT_EQ(index["on_surface"][1].property, std::string("fg"));
    DEBUG_EXPECT_TRUE(index["on_surface"][1].node == &root.children[0]);

    // hex / 非法值 / 非颜色属性均未登记
    for (const auto& [token, entries] : index) {
        (void)token;
        for (const auto& e : entries) {
            DEBUG_EXPECT_TRUE(e.property == "bg" || e.property == "color" || e.property == "fg");
            DEBUG_EXPECT_FALSE(e.raw_value.rfind('#', 0) == 0);
        }
    }
}

// ============================================================
// 测试 23: T3 —— set_state 颜色通道（${pal.xxx} 令牌值）
// ============================================================
DEBUG_TEST(window_ui_declarative, set_state_color_token_channel) {
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    scene sc;
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 100);
    root.layout.stretch = true;
    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["bg"] = "@{surface_token}";
    root.children.push_back(std::move(a));

    ui::declarative::state_env env;
    env["surface_token"] = "${pal.surface}";
    auto v = view::mount(sc, root, env);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    auto* c = v.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr && c->children().size() == 1);
    // 挂载时求值 + 令牌解析：bg == 当前 palette.surface
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == tm.palette().surface);

    // set_state 换令牌 → 颜色跟随新令牌
    v.set_state("surface_token", "${pal.primary}");
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == tm.palette().primary);

    // 换回裸令牌名（同样走令牌分支）
    v.set_state("surface_token", "on_primary_container");
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == tm.palette().on_primary_container);
}

// ============================================================
// 测试 24: T3 —— set_state 颜色通道（#RRGGBB 字面量兜底）
// ============================================================
DEBUG_TEST(window_ui_declarative, set_state_color_hex_literal) {
    scene sc;
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 100);
    root.layout.stretch = true;
    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["color"] = "@{fg_color}";
    root.children.push_back(std::move(a));

    ui::declarative::state_env env;
    env["fg_color"] = "#12AB34";
    auto v = view::mount(sc, root, env);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);
    auto* c = v.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr && c->children().size() == 1);

    // 6 位 hex → 对应 RGB + 不透明
    DEBUG_EXPECT_TRUE(c->children()[0]->get_text_color() == color::from_hex(0x12AB34));

    // 8 位 hex → 带 alpha
    v.set_state("fg_color", "#FF000080");
    DEBUG_EXPECT_TRUE(c->children()[0]->get_text_color() == color::from_hex(0xFF000080));
}

// ============================================================
// 测试 25: T3 —— set_state 颜色通道（非法值 → transparent 兜底）
// ============================================================
DEBUG_TEST(window_ui_declarative, set_state_color_invalid_transparent) {
    scene sc;
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 100);
    root.layout.stretch = true;
    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["bg"] = "@{maybe_color}";
    root.children.push_back(std::move(a));

    ui::declarative::state_env env;
    env["maybe_color"] = "#00FF00";
    auto v = view::mount(sc, root, env);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);
    auto* c = v.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr && c->children().size() == 1);
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == color::from_hex(0x00FF00));

    // 非法值：既非令牌也非 hex → 透明兜底（与 compiler 同语义）
    v.set_state("maybe_color", "not_a_color");
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == color::transparent());
}

// ============================================================
// 测试 26: T3 —— 主题切换自动刷新 ${pal} 令牌颜色（硬编码不受影响）
// ============================================================
DEBUG_TEST(window_ui_declarative, theme_switch_refreshes_token_colors) {
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    scene sc;
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(300, 200);
    root.layout.stretch = true;

    // tokened：bg 与 color 均走 ${pal} 令牌
    ui::declarative::ui_node tokened(node_type::label, "tokened");
    tokened.layout.desc = layout_descriptor().with_flex(1);
    tokened.attrs["bg"] = "${pal.surface}";
    tokened.attrs["color"] = "${pal.on_surface}";
    // hardcoded：bg 为 hex 字面量（不登记令牌索引）
    ui::declarative::ui_node hardcoded(node_type::label, "hardcoded");
    hardcoded.layout.desc = layout_descriptor().with_flex(1);
    hardcoded.attrs["bg"] = "#FF0000";
    root.children.push_back(std::move(tokened));
    root.children.push_back(std::move(hardcoded));

    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);
    auto* c = v.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr && c->children().size() == 2);

    const color light_surface    = tm.palette().surface;
    const color light_on_surface = tm.palette().on_surface;
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == light_surface);
    DEBUG_EXPECT_TRUE(c->children()[0]->get_text_color() == light_on_surface);
    DEBUG_EXPECT_TRUE(c->children()[1]->get_background_color() == color::from_hex(0xFF0000));

    // 切换到暗色：令牌颜色应自动跟随新 palette（无需手动 refresh_theme）
    tm.set_fluent_dark();
    const color dark_surface    = tm.palette().surface;
    const color dark_on_surface = tm.palette().on_surface;
    DEBUG_EXPECT_TRUE(dark_surface != light_surface);            // 主题确实不同
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == dark_surface);
    DEBUG_EXPECT_TRUE(c->children()[0]->get_text_color() == dark_on_surface);
    // 硬编码 hex 颜色不受主题切换影响
    DEBUG_EXPECT_TRUE(c->children()[1]->get_background_color() == color::from_hex(0xFF0000));

    // 切回浅色：颜色回到浅色 palette（双向可逆）
    tm.set_fluent_light();
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == light_surface);
    DEBUG_EXPECT_TRUE(c->children()[0]->get_text_color() == light_on_surface);
    DEBUG_EXPECT_TRUE(c->children()[1]->get_background_color() == color::from_hex(0xFF0000));
}

// ============================================================
// 测试 27: T3 —— view 析构后切换主题不崩溃（监听器已退订、无悬垂回调）
// ============================================================
DEBUG_TEST(window_ui_declarative, theme_switch_after_view_destroyed_safe) {
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    {
        scene sc;   // scene 先声明 → 后于 view 析构
        sc.set_size(200, 120);
        ui::declarative::ui_node root(node_type::container, "root");
        root.layout.desc = layout_descriptor::column().size_px(200, 100);
        root.layout.stretch = true;
        ui::declarative::ui_node a(node_type::label, "a");
        a.layout.desc = layout_descriptor().with_flex(1);
        a.attrs["bg"] = "${pal.surface}";
        root.children.push_back(std::move(a));

        auto v = view::mount(sc, root);
        DEBUG_EXPECT_TRUE(v.root_model() != nullptr);
        tm.set_fluent_dark();   // 挂载期间正常触达
        DEBUG_EXPECT_TRUE(v.root_model()->get<control::container>()->children()[0]
                              ->get_background_color() == tm.palette().surface);
    }   // v 析构 → 应退订主题监听器

    // 视图销毁后再切换主题：不崩溃、无悬垂回调
    tm.set_fluent_light();
    tm.set_material_dark();
    tm.set_fluent_light();
}

// ============================================================
// 测试 28: T3 —— view 移动后主题切换仍正确刷新（对齐测试 13 移动语义）
// ============================================================
DEBUG_TEST(window_ui_declarative, theme_switch_after_view_moved_refreshes) {
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    scene sc;
    sc.set_size(200, 120);
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 100);
    root.layout.stretch = true;
    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["bg"] = "${pal.surface}";
    root.children.push_back(std::move(a));

    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);
    auto* c = v.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr);

    auto v2 = std::move(v);              // 移动：监听器应定向到 v2
    DEBUG_EXPECT_TRUE(v2.root_model() != nullptr);
    DEBUG_EXPECT_TRUE(v.root_model() == nullptr);

    // 移动后切换主题：新地址 v2 的控件被刷新
    tm.set_fluent_dark();
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == tm.palette().surface);
    tm.set_fluent_light();
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == tm.palette().surface);

    // 旧对象（已空）析构不应重复退订导致新订阅失效：再次切换仍生效
    {
        view discarded = std::move(v);   // v 已为空视图，移动仅搬运空状态
        (void)discarded;
    }
    tm.set_material_dark();
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == tm.palette().surface);
}

// ============================================================
// 测试 29: T3 —— refresh_theme 幂等与未挂载静默无操作
// ============================================================
DEBUG_TEST(window_ui_declarative, refresh_theme_idempotent_and_unmounted_noop) {
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    // 未挂载（默认构造）视图：静默无操作
    view empty;
    empty.refresh_theme();

    scene sc;
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 100);
    root.layout.stretch = true;
    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["bg"] = "${pal.surface}";
    root.children.push_back(std::move(a));

    auto v = view::mount(sc, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);
    auto* c = v.root_model()->get<control::container>();

    // 同一主题下重复手动刷新：颜色不变（幂等，无多余写）
    v.refresh_theme();
    v.refresh_theme();
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == tm.palette().surface);

    // 手动切主题后不依赖监听器、直接 refresh_theme 也能刷新（公开方法契约）
    tm.set_fluent_dark();
    v.refresh_theme();
    DEBUG_EXPECT_TRUE(c->children()[0]->get_background_color() == tm.palette().surface);

    // 卸载后 refresh_theme 静默无操作（root_model()==nullptr）
    v.unmount();
    v.refresh_theme();
    tm.set_fluent_light();   // 卸载后主题切换也不应触达该视图
    DEBUG_EXPECT_TRUE(v.root_model() == nullptr);
}


// ============================================================
// 测试 30: T3 —— scene 先于 view 析构（多窗口）后切主题不崩溃
// ============================================================
DEBUG_TEST(window_ui_declarative, theme_switch_after_scene_destroyed_safe) {
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    std::unique_ptr<scene> sp = std::make_unique<scene>();
    sp->set_size(200, 120);
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(200, 100);
    root.layout.stretch = true;
    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["bg"] = "${pal.surface}";
    root.children.push_back(std::move(a));

    auto v = view::mount(*sp, root);
    DEBUG_EXPECT_TRUE(v.root_model() != nullptr);

    sp.reset();   // scene 先析构 → 根模型随之销毁，m_root_model 悬垂

    // 主题切换会触达该 view 的监听器：必须经 scene 存续令牌跳过控件访问（不崩溃）
    tm.set_fluent_dark();
    tm.set_material_dark();
    // 显式手动刷新同样安全
    v.refresh_theme();
    tm.set_fluent_light();
}

// ============================================================
// 测试 31: T3 —— view::operator=(view&&) 移动赋值后的主题订阅归属
//           （两个已挂载对象，各自持有不同令牌的控件树）
// ============================================================
DEBUG_TEST(window_ui_declarative, theme_switch_after_view_move_assigned) {
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    scene sc;
    sc.set_size(200, 240);

    // 两棵不同令牌的树：A 用 ${pal.surface}，B 用 ${pal.primary}。
    // 两棵树各自独立（不同 ui_node 深拷贝、不同控件），故「刷新错对象」会
    // 产生可观测的颜色错位（surface 与 primary 在任一主题下都不相等）。
    ui::declarative::ui_node root_a(node_type::container, "root_a");
    root_a.layout.desc = layout_descriptor::column().size_px(200, 100);
    root_a.layout.stretch = true;
    ui::declarative::ui_node a(node_type::label, "a");
    a.layout.desc = layout_descriptor().with_flex(1);
    a.attrs["bg"] = "${pal.surface}";
    root_a.children.push_back(std::move(a));

    ui::declarative::ui_node root_b(node_type::container, "root_b");
    root_b.layout.desc = layout_descriptor::column().size_px(200, 100);
    root_b.layout.stretch = true;
    ui::declarative::ui_node b(node_type::label, "b");
    b.layout.desc = layout_descriptor().with_flex(1);
    b.attrs["bg"] = "${pal.primary}";
    root_b.children.push_back(std::move(b));

    auto va = view::mount(sc, root_a);   // 将被 operator= 覆盖的对象
    auto vb = view::mount(sc, root_b);   // 赋值来源对象
    DEBUG_EXPECT_TRUE(va.root_model() != nullptr);
    DEBUG_EXPECT_TRUE(vb.root_model() != nullptr);

    auto* ca = va.root_model()->get<control::container>();
    auto* cb = vb.root_model()->get<control::container>();
    DEBUG_EXPECT_TRUE(ca != nullptr && ca->children().size() == 1);
    DEBUG_EXPECT_TRUE(cb != nullptr && cb->children().size() == 1);
    DEBUG_EXPECT_TRUE(ca != cb);                      // 两棵树确实是不同控件树
    control::model* root_model_a = va.root_model();
    control::model* root_model_b = vb.root_model();

    const color light_surface = tm.palette().surface;
    const color light_primary = tm.palette().primary;
    DEBUG_EXPECT_TRUE(light_surface != light_primary);   // 两令牌颜色可区分
    DEBUG_EXPECT_TRUE(ca->children()[0]->get_background_color() == light_surface);
    DEBUG_EXPECT_TRUE(cb->children()[0]->get_background_color() == light_primary);

    // 对【已挂载】对象做移动赋值：va 接管 vb 的整棵树/索引/订阅，vb 变空视图。
    // 覆盖范围：operator=(view&&) 先 detach() 旧对象（退订旧订阅 + 摘 resize 钩子），
    // 再搬迁 m_token_bindings / m_theme_listener 并把 m_reg->live 重定向到 va。
    va = std::move(vb);
    DEBUG_EXPECT_TRUE(va.root_model() == root_model_b);   // va 现在持有 B 的根模型
    DEBUG_EXPECT_TRUE(vb.root_model() == nullptr);        // vb 已空（订阅 id 已转移）
    DEBUG_EXPECT_TRUE(va.root_model() != root_model_a);

    // 切换主题：只有【赋值后】的 va 所持树（B 的树）被刷新为 dark primary；
    // 被覆盖的旧树（A 的树，scene 仍托管其所有权故控件仍存活）必须保持浅色
    // ——证明 va 原先的订阅已随 detach() 退订、没有被重复刷新。
    tm.set_fluent_dark();
    const color dark_primary = tm.palette().primary;
    DEBUG_EXPECT_TRUE(dark_primary != light_primary);
    DEBUG_EXPECT_TRUE(cb->children()[0]->get_background_color() == dark_primary);
    DEBUG_EXPECT_TRUE(ca->children()[0]->get_background_color() == light_surface);

    // 再切一次（不同品牌主题）：新对象继续跟随，旧树仍不动、无崩溃。
    tm.set_material_dark();
    DEBUG_EXPECT_TRUE(cb->children()[0]->get_background_color() == tm.palette().primary);
    DEBUG_EXPECT_TRUE(ca->children()[0]->get_background_color() == light_surface);

    // 切回浅色：新对象回到浅色 primary（双向可逆），旧树全程未被触碰。
    tm.set_fluent_light();
    DEBUG_EXPECT_TRUE(cb->children()[0]->get_background_color() == light_primary);
    DEBUG_EXPECT_TRUE(ca->children()[0]->get_background_color() == light_surface);
}


// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}