/// @file test_ui_widget_tree.cpp
/// @brief 统一控件树（控件文本）模块测试
///
/// 验证 ui::widget 模块：节点属性解析、HTML 文本往返、目标路由推断、查找等。

#include <debug/test.hpp>
#include <UI/Widget/widget_tree.h>
#include <UI/Widget/widget_factory.h>
#include <parser/html/html_parser.h>

#include <string>

using namespace ui::widget;

// =============================================================================
// 节点属性解析
// =============================================================================

DEBUG_TEST(widget_node, attr_helpers) {
    widget_node n("button");
    n.set_attr("id", "ok");
    n.set_attr("width", "120");
    n.set_attr("ratio", "0.35");
    n.set_attr("visible", "true");
    n.set_attr("bg-color", "#FF8040");

    auto id_val = n.attr("id");
    DEBUG_ASSERT_TRUE(id_val.has_value());
    DEBUG_EXPECT_EQ(id_val.value(), std::string("ok"));
    DEBUG_EXPECT_EQ(n.attr_int("width").value_or(0), 120);
    DEBUG_EXPECT_EQ(static_cast<int>(n.attr_float("ratio").value_or(0.0f) * 100 + 0.5f), 35);
    DEBUG_EXPECT_TRUE(n.attr_bool("visible").value_or(false));
    auto c = n.attr_color("bg-color");
    DEBUG_ASSERT_TRUE(c.has_value());
    // 0xRRGGBBAA
    DEBUG_EXPECT_EQ(static_cast<int>((c.value() >> 24) & 0xFF), 0xFF);
    DEBUG_EXPECT_EQ(static_cast<int>((c.value() >> 16) & 0xFF), 0x80);
    DEBUG_EXPECT_EQ(static_cast<int>((c.value() >> 8) & 0xFF), 0x40);
    DEBUG_EXPECT_EQ(static_cast<int>(c.value() & 0xFF), 0xFF);
}

DEBUG_TEST(widget_node, short_color) {
    widget_node n("label");
    n.set_attr("text-color", "#F80");
    auto c = n.attr_color("text-color");
    DEBUG_ASSERT_TRUE(c.has_value());
    DEBUG_EXPECT_EQ(static_cast<int>((c.value() >> 24) & 0xFF), 0xFF);
    DEBUG_EXPECT_EQ(static_cast<int>((c.value() >> 16) & 0xFF), 0x88);
    DEBUG_EXPECT_EQ(static_cast<int>((c.value() >> 8) & 0xFF), 0x00);
}

// =============================================================================
// HTML 序列化与解析往返
// =============================================================================

DEBUG_TEST(widget_tree, to_html_roundtrip) {
    // 手工构建控件树
    widget_tree tree;
    auto root = std::make_shared<widget_node>("window");
    root->set_attr("width", "800");
    root->set_attr("height", "600");
    auto container = root->add_child("container");
    container->set_attr("id", "root");
    auto btn = container->add_child("button");
    btn->set_attr("id", "ok");
    btn->set_attr("text", "确定");
    btn->set_attr("bg-color", "#4080FF");
    auto lbl = container->add_child("label");
    lbl->set_attr("text", "提示 & 说明<符号>");
    tree.roots.push_back(root);

    std::string html = tree.to_html();
    DEBUG_EXPECT_TRUE(html.find("<window") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("id=\"ok\"") != std::string::npos);
    // 转义验证
    DEBUG_EXPECT_TRUE(html.find("提示 &amp; 说明&lt;符号&gt;") != std::string::npos);

    // 解析回来
    auto parsed = parse_html(html);
    DEBUG_ASSERT_TRUE(parsed.ok());
    const widget_tree& rt = parsed.value();
    DEBUG_EXPECT_EQ(rt.node_count(), 4u);

    auto r = rt.root();
    DEBUG_ASSERT_NE(r, nullptr);
    DEBUG_EXPECT_STREQ(r->tag.c_str(), "window");
    DEBUG_EXPECT_EQ(static_cast<int>(rt.infer_target()), static_cast<int>(ui_target::window));
    DEBUG_EXPECT_EQ(r->children.size(), 1u);

    auto found = rt.root()->find_by_id("ok");
    DEBUG_ASSERT_NE(found, nullptr);
    auto text_val = found->attr("text");
    DEBUG_ASSERT_TRUE(text_val.has_value());
    DEBUG_EXPECT_STREQ(text_val.value().c_str(), "确定");
}

DEBUG_TEST(widget_tree, parse_terminal_root) {
    const char* html = R"(
        <terminal width="100" height="30">
            <panel id="main" title="主面板">
                <button id="b1" text="开始"/>
            </panel>
        </terminal>
    )";
    auto parsed = parse_html(html);
    DEBUG_ASSERT_TRUE(parsed.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(parsed.value().infer_target()), static_cast<int>(ui_target::terminal));
    auto r = parsed.value().root();
    DEBUG_ASSERT_NE(r, nullptr);
    DEBUG_EXPECT_EQ(r->attr_int("width").value_or(0), 100);
}

DEBUG_TEST(widget_tree, target_attribute_overrides) {
    const char* html = R"(<window target="terminal" width="80" height="24"/>)";
    auto parsed = parse_html(html);
    DEBUG_ASSERT_TRUE(parsed.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(parsed.value().infer_target()), static_cast<int>(ui_target::terminal));

    // resolve_target 显式覆盖
    DEBUG_EXPECT_EQ(static_cast<int>(resolve_target(parsed.value(), ui_target::window)), static_cast<int>(ui_target::window));
    DEBUG_EXPECT_EQ(static_cast<int>(resolve_target(parsed.value(), ui_target::auto_)), static_cast<int>(ui_target::terminal));
}

// =============================================================================
// 错误处理
// =============================================================================

DEBUG_TEST(widget_tree, no_root_failure) {
    // 仅有注释文本，无任何控件根节点 -> invalid_hierarchy
    auto parsed = parse_html("<!-- 仅注释，无控件根 -->");
    DEBUG_EXPECT_FALSE(parsed.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(parsed.error()), static_cast<int>(widget_error::invalid_hierarchy));
}

// =============================================================================
// 入口
// =============================================================================

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
