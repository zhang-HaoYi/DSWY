// ============================================================================
// @file test_declarative_basic.cpp
// @brief 声明式地基测试（S1 阶段）—— ui_node IR / DSL / 数据绑定 / 编译器
//
// 测试场景：
//   1. DSL 构建 ui_node 树（type/id/text/attrs/children）断言；
//   2. 编译器：DSL 编译为 label/button/container 控件树，字段映射正确
//      （text / position / size / name）；
//   3. 属性含 ${pal.primary} → 编译后背景色等于当前 palette.primary；
//   4. 属性含 @{state} → 用数据绑定环境求值后回填正确；
//   5. 编译后的根模型挂到 scene（add_control_model_ptr）可查询。
//
// 使用 debug::test 框架，纯逻辑验证，无需图形窗口。
// ============================================================================

#include <debug/test.hpp>

#include "UI/declarative/ui_node.h"
#include "UI/declarative/dsl.h"
#include "UI/declarative/data_binding.h"
#include "UI/declarative/compiler.h"
#include "UI/Window/scene.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/container.h"
#include "UI/Window/control/model/panel.h"
#include "UI/Window/control/text_input.h"

using namespace ui;
using ui::declarative::node_type;
using ui::declarative::state_env;
// dsl 为命名空间，使用「块别名」以便在测试中链式描述节点（dsl::node(...)）
namespace dsl = ui::declarative::dsl;

// ============================================================
// 测试 1: DSL 构建 ui_node 树
// ============================================================
DEBUG_TEST(declarative, dsl_builds_node_tree) {
    auto tree = dsl::node("container")
        .id("root")
        .attr("w", "300").attr("h", "200")
        .child(dsl::node("label").id("title").text("Hello").attr("x", "12").attr("y", "16"))
        .build();

    DEBUG_EXPECT_TRUE(tree.type == node_type::container);
    DEBUG_EXPECT_TRUE(tree.id == "root");
    DEBUG_EXPECT_EQ(tree.attrs.size(), 2u);
    DEBUG_EXPECT_EQ(tree.children.size(), 1u);

    const auto& ch = tree.children.front();
    DEBUG_EXPECT_TRUE(ch.type == node_type::label);
    DEBUG_EXPECT_TRUE(ch.id == "title");
    DEBUG_EXPECT_TRUE(ch.text == "Hello");
    DEBUG_EXPECT_TRUE(ch.attrs.at("x") == "12");

    // 深拷贝：修改副本不影响原树
    auto copy = tree;
    copy.id = "renamed";
    DEBUG_EXPECT_TRUE(tree.id == "root");
    DEBUG_EXPECT_EQ(tree.children.size(), 1u);   // 副本 children 独立
}

// ============================================================
// 测试 2: 编译器把 DSL 编译为控件树（字段映射正确）
// ============================================================
DEBUG_TEST(declarative, compile_maps_fields) {
    
    using ui::declarative::compile;

    // label
    {
        auto tree = dsl::node("label").id("lbl").text("Hello").attr("x","10").attr("y","20").attr("w","120").attr("h","30").build();
        auto m = compile(tree);
        DEBUG_EXPECT_TRUE(m != nullptr);
        auto* c = m->get<control::label>();
        DEBUG_EXPECT_TRUE(c != nullptr);
        DEBUG_EXPECT_TRUE(c->get_text() == "Hello");
        DEBUG_EXPECT_TRUE(c->get_name() == "lbl");
        DEBUG_EXPECT_EQ(c->get_x(), 10);
        DEBUG_EXPECT_EQ(c->get_y(), 20);
        DEBUG_EXPECT_EQ(c->get_width(), 120);
        DEBUG_EXPECT_EQ(c->get_height(), 30);
    }

    // button
    {
        auto tree = dsl::node("button").text("OK").attr("x","5").attr("y","6").attr("w","100").attr("h","40").build();
        auto m = compile(tree);
        auto* c = m->get<control::button>();
        DEBUG_EXPECT_TRUE(c != nullptr);
        DEBUG_EXPECT_TRUE(c->get_text() == "OK");
        DEBUG_EXPECT_EQ(c->get_x(), 5);
        DEBUG_EXPECT_EQ(c->get_y(), 6);
        DEBUG_EXPECT_EQ(c->get_width(), 100);
        DEBUG_EXPECT_EQ(c->get_height(), 40);
    }

    // container 嵌套子节点 → 父子挂载正确
    {
        auto tree = dsl::node("container").attr("w","300").attr("h","200")
                        .child(dsl::node("label").text("child1"))
                        .child(dsl::node("button").text("child2"))
                        .build();
        auto m = compile(tree);
        auto* c = m->get<control::container>();
        DEBUG_EXPECT_TRUE(c != nullptr);
        DEBUG_EXPECT_EQ(c->child_count(), 2u);
        const auto& children = c->children();
        DEBUG_EXPECT_TRUE(children.size() == 2u);
        if (children.size() == 2u) {
            DEBUG_EXPECT_TRUE(children[0]->get_type() == control_type::label);
            DEBUG_EXPECT_TRUE(children[1]->get_type() == control_type::button);
            DEBUG_EXPECT_TRUE(children[0]->get_text() == "child1");
        }
    }
}

// ============================================================
// 测试 3: 属性含 ${pal.primary} → 编译后背景色等于当前 palette.primary
// ============================================================
DEBUG_TEST(declarative, theme_token_background_resolved) {
    
    using ui::declarative::compile;

    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();
    const auto primary = tm.palette().primary;

    auto tree = dsl::node("panel").attr("bg", "${pal.primary}").build();
    auto m = compile(tree);
    auto* p = m->get<control::panel>();
    DEBUG_EXPECT_TRUE(p != nullptr);
    DEBUG_EXPECT_TRUE(p->get_background_color() == primary);

    // label 文字色令牌
    auto tree2 = dsl::node("label").text("T").attr("color", "primary").build();
    auto m2 = compile(tree2);
    auto* lb = m2->get<control::label>();
    DEBUG_EXPECT_TRUE(lb != nullptr);
    DEBUG_EXPECT_TRUE(lb->get_text_color() == primary);
}

// ============================================================
// 测试 4: 属性含 @{state} → 用数据绑定环境求值回填
// ============================================================
DEBUG_TEST(declarative, binding_evaluated_from_env) {
    
    using ui::declarative::compile;

    state_env env;
    env["user_name"] = "李雷";
    env["left_pos"]  = "42";

    auto tree = dsl::node("label")
        .text("@{user_name}")
        .attr("x", "@{left_pos}")
        .attr("y", "7")
        .build();

    auto m = compile(tree, env);
    auto* lb = m->get<control::label>();
    DEBUG_EXPECT_TRUE(lb != nullptr);
    DEBUG_EXPECT_TRUE(lb->get_text() == "李雷");
    DEBUG_EXPECT_EQ(lb->get_x(), 42);
    DEBUG_EXPECT_EQ(lb->get_y(), 7);

    // 未命中的绑定保留原值（原样文本）
    state_env empty;
    auto tree2 = dsl::node("label").text("@{missing}").build();
    auto m2 = compile(tree2, empty);
    auto* lb2 = m2->get<control::label>();
    DEBUG_EXPECT_TRUE(lb2 != nullptr);
    DEBUG_EXPECT_TRUE(lb2->get_text() == "@{missing}");

    // evaluate_value 便捷求值：命中回填 / 未命中回原值
    using ui::declarative::evaluate_value;
    DEBUG_EXPECT_TRUE(evaluate_value("@{user_name}", env) == "李雷");
    DEBUG_EXPECT_TRUE(evaluate_value("@{missing}", env) == "@{missing}");
    DEBUG_EXPECT_TRUE(evaluate_value("plain", env) == "plain");
}

// ============================================================
// 测试 5: 编译后的根模型挂到 scene 可查询
// ============================================================
DEBUG_TEST(declarative, materialize_into_scene) {
    
    using ui::declarative::materialize;

    scene sc;
    auto tree = dsl::node("container").attr("w", "320").attr("h", "240")
                    .child(dsl::node("label").text("in-container"))
                    .build();

    auto* root = materialize(sc, tree);
    DEBUG_EXPECT_TRUE(root != nullptr);
    DEBUG_EXPECT_TRUE(root->get_type() == control_type::container);
    DEBUG_EXPECT_EQ(sc.get_controls().size(), 1u);
    DEBUG_EXPECT_TRUE(sc.get_controls().front().get() == root);

    // 子控件也已挂载到容器
    auto* c = root->get<control::container>();
    DEBUG_EXPECT_TRUE(c != nullptr);
    DEBUG_EXPECT_EQ(c->child_count(), 1u);
    auto* child_ctrl = c->children().front();
    DEBUG_EXPECT_TRUE(child_ctrl->get_type() == control_type::label);
    DEBUG_EXPECT_TRUE(child_ctrl->get_text() == "in-container");
}

// ============================================================
// 测试 6: 编译器覆盖 panel / text_input 控件类型映射
// ============================================================
DEBUG_TEST(declarative, compile_panel_and_text_input) {
    using ui::declarative::compile;

    // panel：几何 / name 映射正确
    {
        auto tree = dsl::node("panel").id("pc").attr("x","1").attr("y","2")
                    .attr("w","300").attr("h","200").build();
        auto m = compile(tree);
        DEBUG_EXPECT_TRUE(m != nullptr);
        auto* c = m->get<control::panel>();
        DEBUG_EXPECT_TRUE(c != nullptr);
        DEBUG_EXPECT_TRUE(c->get_type() == control::panel::get_static_type());
        DEBUG_EXPECT_TRUE(c->get_name() == "pc");
        DEBUG_EXPECT_EQ(c->get_x(), 1);
        DEBUG_EXPECT_EQ(c->get_y(), 2);
        DEBUG_EXPECT_EQ(c->get_width(), 300);
        DEBUG_EXPECT_EQ(c->get_height(), 200);
    }

    // text_input：类型与 name 映射正确
    {
        auto tree = dsl::node("text_input").id("inp").attr("w","160").attr("h","26").build();
        auto m = compile(tree);
        DEBUG_EXPECT_TRUE(m != nullptr);
        auto* c = m->get<control::text_input>();
        DEBUG_EXPECT_TRUE(c != nullptr);
        DEBUG_EXPECT_TRUE(c->get_type() == control::text_input::get_static_type());
        DEBUG_EXPECT_TRUE(c->get_name() == "inp");
    }

    // 文本输入别名 "textbox" 也能解析为 text_input 类型
    {
        auto tree = dsl::node("textbox").build();
        DEBUG_EXPECT_TRUE(tree.type == node_type::text_input);
    }
}

// ============================================================
// 测试 7: 主题令牌未命中 → 背景色为透明（bg 未填充惯例）
// ============================================================
DEBUG_TEST(declarative, theme_token_miss_background_transparent) {
    using ui::declarative::compile;

    // ${pal.xxx} 未命中的令牌 → 背景色 alpha=0（透明）
    {
        auto tree = dsl::node("panel").attr("bg", "${pal.no_such_token}").build();
        auto m = compile(tree);
        DEBUG_EXPECT_TRUE(m != nullptr);
        auto* p = m->get<control::panel>();
        DEBUG_EXPECT_TRUE(p != nullptr);
        // 未命中令牌 → resolve 回退为透明（a==0）；显式转 int 规避 uint8_t 宏误报
        DEBUG_EXPECT_EQ(static_cast<int>(p->get_background_color().a), 0);
    }
    // 裸令牌名未命中 → 同样透明
    {
        auto tree = dsl::node("panel").attr("bg", "no_such_token").build();
        auto m = compile(tree);
        auto* p = m->get<control::panel>();
        DEBUG_EXPECT_TRUE(p != nullptr);
        DEBUG_EXPECT_EQ(static_cast<int>(p->get_background_color().a), 0);
    }
}

// ============================================================
// 测试 8: 非容器带子节点安全性（不崩溃、子节点不悬挂）
// ============================================================
DEBUG_TEST(declarative, non_container_child_is_safe) {
    using ui::declarative::materialize;
    using ui::declarative::compile;

    // label 非容器，却声明带子节点：编译挂载不崩溃，孤儿节点不会作为独立
    // 控件出现在 scene 顶层（仅 root 被挂载）。
    {
        scene sc;
        auto tree = dsl::node("label").text("parent")
                        .child(dsl::node("label").text("orphan"))
                        .build();
        auto* root = materialize(sc, tree);
        DEBUG_EXPECT_TRUE(root != nullptr);
        DEBUG_EXPECT_TRUE(root->get_type() == control_type::label);
        DEBUG_EXPECT_TRUE(root->get<control::label>()->get_text() == "parent");
        DEBUG_EXPECT_EQ(sc.get_controls().size(), 1u);
    }
    // button 亦为非容器：直接编译带子节点不崩溃
    {
        auto m = compile(dsl::node("button").text("b").attr("x","0").attr("y","0")
                            .attr("w","10").attr("h","10")
                            .child(dsl::node("label").text("x")).build());
        DEBUG_EXPECT_TRUE(m != nullptr);
        DEBUG_EXPECT_TRUE(m->get<control::button>() != nullptr);
    }
}

// ============================================================
// 测试 9: 未识别节点类型 → 编译返回 nullptr
// ============================================================
DEBUG_TEST(declarative, unknown_type_compile_returns_null) {
    using ui::declarative::compile;
    auto m = compile(dsl::node("gadget").build());   // undefined 类型
    DEBUG_EXPECT_TRUE(m == nullptr);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}