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

// 本测试自带 main，且 include 链经 text_input.h → <SDL2/SDL.h> 会把 main 重命名为
// SDL_main；本目标未链接 SDL2main。沿用 test_property_grid.cpp 的配方，先声明
// SDL_MAIN_HANDLED 抑制该宏，保留原生 main 入口。
#define SDL_MAIN_HANDLED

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
#include "UI/Window/control/model/checkbox.h"
#include "UI/Window/control/model/slider.h"
#include "UI/Window/control/model/progress_bar.h"
#include "UI/Window/control/model/scroll_list.h"
#include "UI/Window/control/model/popup.h"
#include "UI/Window/control/model/toolbar.h"
#include "UI/Window/control/model/context_menu.h"
#include "UI/Window/control/model/image_popup.h"
#include "UI/Window/control/model/text_display.h"
#include "UI/Window/control/model/text_editor.h"
#include "UI/Window/control/model/i18n_label.h"
#include "UI/Window/control/model/markdown_renderer.h"
#include "UI/Window/control/model/code_renderer.h"
#include "UI/Window/control/model/console_output.h"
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
// 测试 10 (T1): 扩展控件类型的编译与类型化属性映射（每类至少 1 条）
// ============================================================
DEBUG_TEST(declarative, t1_extended_types_compile_and_map) {
    using ui::declarative::compile;

    // checkbox：checked=true
    {
        auto m = compile(dsl::node("checkbox").text("启用").attr("checked", "true").build());
        auto* c = m ? m->get<control::checkbox>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) { DEBUG_EXPECT_TRUE(c->is_checked()); DEBUG_EXPECT_TRUE(c->get_text() == "启用"); }
    }
    // slider：min/max/value
    {
        auto m = compile(dsl::node("slider").attr("min", "10").attr("max", "200").attr("value", "120").build());
        auto* c = m ? m->get<control::slider>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) {
            DEBUG_EXPECT_EQ(c->get_min(), 10);
            DEBUG_EXPECT_EQ(c->get_max(), 200);
            DEBUG_EXPECT_EQ(c->value(), 120);
        }
    }
    // progress_bar：value + range
    {
        auto m = compile(dsl::node("progress_bar").attr("min", "0").attr("max", "50").attr("value", "25").build());
        auto* c = m ? m->get<control::progress_bar>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) { DEBUG_EXPECT_EQ(c->value(), 25); DEBUG_EXPECT_EQ(c->get_max(), 50); }
    }
    // scroll_list：items 逗号分隔
    {
        auto m = compile(dsl::node("scroll_list").attr("items", "a,b,c").build());
        auto* c = m ? m->get<control::scroll_list>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_EQ(c->get_item_count(), 3u);
    }
    // popup：text → set_title
    {
        auto m = compile(dsl::node("popup").text("提示").build());
        auto* c = m ? m->get<control::popup>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_TRUE(c->get_title() == "提示");
    }
    // toolbar：items
    {
        auto m = compile(dsl::node("toolbar").attr("items", "one,two").build());
        auto* c = m ? m->get<control::toolbar>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_EQ(c->get_item_count(), 2u);
    }
    // status_bar：sections
    {
        auto m = compile(dsl::node("status_bar").attr("sections", "就绪,150ms").build());
        auto* c = m ? m->get<control::status_bar>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_EQ(c->get_section_count(), 2u);
    }
    // context_menu：items（控件无公开 items 访问器，断言编译成功即可）
    {
        auto m = compile(dsl::node("context_menu").attr("items", "copy,paste").build());
        auto* c = m ? m->get<control::context_menu>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
    }
    // text_display / text_editor：text 经通用 set_text
    {
        auto m1 = compile(dsl::node("text_display").text("展示").build());
        auto* c1 = m1 ? m1->get<control::text_display>() : nullptr;
        DEBUG_EXPECT_TRUE(c1 != nullptr);
        if (c1) DEBUG_EXPECT_TRUE(c1->get_full_text() == "展示");

        auto m2 = compile(dsl::node("text_editor").text("编辑").build());
        auto* c2 = m2 ? m2->get<control::text_editor>() : nullptr;
        DEBUG_EXPECT_TRUE(c2 != nullptr);
        if (c2) DEBUG_EXPECT_TRUE(c2->get_text() == "编辑");
    }
    // i18n_label：text → source_text（翻译后为原文回退，config 未配置时）
    {
        auto m = compile(dsl::node("i18n_label").text("你好").build());
        auto* c = m ? m->get<control::i18n_label>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_TRUE(c->get_source_text() == "你好");
    }
    // i18n_button：text → source_text
    {
        auto m = compile(dsl::node("i18n_button").text("保存").build());
        auto* c = m ? m->get<control::i18n_button>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_TRUE(c->get_source_text() == "保存");
    }
    // markdown_renderer：markdown 属性
    {
        auto m = compile(dsl::node("markdown_renderer").attr("markdown", "# 标题").build());
        auto* c = m ? m->get<control::markdown_renderer>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_TRUE(c->get_markdown() == "# 标题");
    }
    // code_renderer：code + language
    {
        auto m = compile(dsl::node("code_renderer").attr("code", "int x=0;").attr("language", "cpp").build());
        auto* c = m ? m->get<control::code_renderer>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_TRUE(c->get_code() == "int x=0;");
    }
    // console_output：text → append（追加语义；通用 set_text 路径达成，不双写）
    {
        auto m = compile(dsl::node("console_output").text("日志行").build());
        auto* c = m ? m->get<control::console_output>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_EQ(c->get_line_count(), 1u);
    }
    // image_popup：text → set_title
    {
        auto m = compile(dsl::node("image_popup").text("照片").build());
        auto* c = m ? m->get<control::image_popup>() : nullptr;
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) DEBUG_EXPECT_TRUE(c->get_title() == "照片");
    }
    // 复杂控件冒烟：sidebar / tree_view / property_grid / color_picker /
    // split_panel / canvas 仅建类型（编译非空 + name 映射）
    for (const char* tn : {"sidebar", "tree_view", "property_grid",
                           "color_picker", "split_panel", "canvas"}) {
        auto m = compile(dsl::node(tn).id(tn).build());
        DEBUG_EXPECT_TRUE(m != nullptr);
        if (m) DEBUG_EXPECT_TRUE(m->get_name() == tn);
    }
}

// ============================================================
// 测试 11 (T1): 扩展类型编译别名走 node_type_from_name 规范化
// ============================================================
DEBUG_TEST(declarative, t1_alias_names_resolve) {
    using ui::declarative::node_type_from_name;
    DEBUG_EXPECT_TRUE(node_type_from_name("check")          == node_type::checkbox);
    DEBUG_EXPECT_TRUE(node_type_from_name("progress")       == node_type::progress_bar);
    DEBUG_EXPECT_TRUE(node_type_from_name("list")           == node_type::scroll_list);
    DEBUG_EXPECT_TRUE(node_type_from_name("menu")           == node_type::context_menu);
    DEBUG_EXPECT_TRUE(node_type_from_name("statusbar")      == node_type::status_bar);
    DEBUG_EXPECT_TRUE(node_type_from_name("editor")         == node_type::text_editor);
    DEBUG_EXPECT_TRUE(node_type_from_name("markdown")       == node_type::markdown_renderer);
    DEBUG_EXPECT_TRUE(node_type_from_name("code")           == node_type::code_renderer);
    DEBUG_EXPECT_TRUE(node_type_from_name("colorpicker")    == node_type::color_picker);
    // 排除项：无别名、无注册 → undefined
    DEBUG_EXPECT_TRUE(node_type_from_name("image")          == node_type::undefined);
    DEBUG_EXPECT_TRUE(node_type_from_name("dropdown")       == node_type::undefined);
    DEBUG_EXPECT_TRUE(node_type_from_name("dock_system")    == node_type::undefined);
    DEBUG_EXPECT_TRUE(node_type_from_name("custom")         == node_type::undefined);
    DEBUG_EXPECT_TRUE(node_type_from_name("scroll_view")    == node_type::undefined);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}