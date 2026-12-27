/// @file test_parser_entry.cpp
/// @brief parser 模块单元测试
///
/// 使用 debug::test 框架测试 parser 模块的各子功能。

#include <debug/test.hpp>
#include "parser/parser_error.hpp"
#include "parser/core/text_stream.h"
#include "parser/html/dom_node.h"
#include "parser/html/html_parser.h"
#include "parser/html/serializer.h"
#include "parser/html/js_bridge.h"
#include "parser/json/json_value.h"

// ═══════════════════════════════════════════════════
// parser::error 错误类型测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(parser_error, success_value) {
    DEBUG_EXPECT_EQ(static_cast<int>(parser::error::success), 0);
}

DEBUG_TEST(parser_error, error_messages) {
    DEBUG_EXPECT_FALSE(parser::error_message(parser::error::success).empty());
    DEBUG_EXPECT_FALSE(parser::error_message(parser::error::syntax_error).empty());
}

DEBUG_TEST(parser_error, result_type) {
    auto ok = parser::parser_result<int>::success(42);
    DEBUG_EXPECT_TRUE(ok.is_success());
    DEBUG_EXPECT_EQ(ok.value(), 42);

    auto fail = parser::parser_result<int>::failure(parser::error::syntax_error);
    DEBUG_EXPECT_FALSE(fail.is_success());
    DEBUG_EXPECT_EQ(static_cast<int>(fail.error()), static_cast<int>(parser::error::syntax_error));
}

// ═══════════════════════════════════════════════════
// parser::core::text_stream 文本流测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(text_stream, peek_advance) {
    parser::core::text_stream ts("abc");
    DEBUG_EXPECT_EQ(ts.peek(), 'a');
    DEBUG_EXPECT_EQ(ts.advance(), 'a');
    DEBUG_EXPECT_EQ(ts.peek(), 'b');
    DEBUG_EXPECT_TRUE(!ts.eof());
    ts.advance(); ts.advance();
    DEBUG_EXPECT_TRUE(ts.eof());
}

DEBUG_TEST(text_stream, skip_whitespace) {
    parser::core::text_stream ts("  \t\nhello");
    ts.skip_whitespace();
    DEBUG_EXPECT_EQ(ts.peek(), 'h');
}

DEBUG_TEST(text_stream, match_char) {
    parser::core::text_stream ts("<div>");
    DEBUG_EXPECT_TRUE(ts.match('<'));
    DEBUG_EXPECT_FALSE(ts.match('>'));
}

DEBUG_TEST(text_stream, match_string) {
    parser::core::text_stream ts("<!DOCTYPE html>");
    DEBUG_EXPECT_TRUE(ts.match("<!DOCTYPE"));
}

DEBUG_TEST(text_stream, read_until) {
    parser::core::text_stream ts("hello world");
    auto word = ts.read_until(' ');
    DEBUG_EXPECT_STREQ(std::string(word).c_str(), "hello");
}

DEBUG_TEST(text_stream, save_restore) {
    parser::core::text_stream ts("abcdef");
    ts.advance(); ts.advance();
    auto saved = ts.save();
    ts.advance(); ts.advance();
    DEBUG_EXPECT_EQ(ts.peek(), 'e');
    ts.restore(saved);
    DEBUG_EXPECT_EQ(ts.peek(), 'c');
}

// ═══════════════════════════════════════════════════
// parser::html::dom_node DOM 节点测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(dom_node, create_element) {
    auto node = parser::html::dom_node::create_element("div");
    DEBUG_EXPECT_EQ(node->tag_name(), "div");
    DEBUG_EXPECT_EQ(static_cast<int>(node->type()), static_cast<int>(parser::html::node_type::element));
}

DEBUG_TEST(dom_node, create_text) {
    auto node = parser::html::dom_node::create_text("hello");
    DEBUG_EXPECT_EQ(node->text_content(), "hello");
    DEBUG_EXPECT_EQ(static_cast<int>(node->type()), static_cast<int>(parser::html::node_type::text));
}

DEBUG_TEST(dom_node, attributes) {
    auto node = parser::html::dom_node::create_element("div");
    node->set_attribute("id", "main");
    node->set_attribute("class", "container");

    DEBUG_EXPECT_TRUE(node->has_attribute("id"));
    DEBUG_EXPECT_FALSE(node->has_attribute("style"));

    auto id = node->get_attribute("id");
    DEBUG_EXPECT_TRUE(id.has_value());
    DEBUG_EXPECT_EQ(id.value(), "main");

    node->remove_attribute("id");
    DEBUG_EXPECT_FALSE(node->has_attribute("id"));
}

DEBUG_TEST(dom_node, children) {
    auto root = parser::html::dom_node::create_document();
    auto child1 = parser::html::dom_node::create_element("div");
    auto child2 = parser::html::dom_node::create_element("span");

    root->append_child(std::move(child1));
    root->append_child(std::move(child2));

    DEBUG_EXPECT_EQ(root->child_count(), 2u);
    DEBUG_EXPECT_EQ(static_cast<int>(root->first_child()->type()), static_cast<int>(parser::html::node_type::element));
}

DEBUG_TEST(dom_node, find_by_tag) {
    auto root = parser::html::dom_node::create_document();
    auto div = parser::html::dom_node::create_element("div");
    auto span = parser::html::dom_node::create_element("span");

    div->append_child(std::move(span));
    root->append_child(std::move(div));

    auto found = root->find_by_tag("span");
    DEBUG_EXPECT_TRUE(found != nullptr);
    DEBUG_EXPECT_EQ(found->tag_name(), "span");
}

DEBUG_TEST(dom_node, find_by_id) {
    auto root = parser::html::dom_node::create_document();
    auto div = parser::html::dom_node::create_element("div");
    div->set_attribute("id", "app");
    root->append_child(std::move(div));

    auto found = root->find_by_id("app");
    DEBUG_EXPECT_TRUE(found != nullptr);
}

// ═══════════════════════════════════════════════════
// parser::html::html_parser HTML 解析测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(html_parser, parse_simple) {
    parser::html::html_parser p;
    auto result = p.parse("<div></div>");
    DEBUG_EXPECT_TRUE(result.is_success());
    DEBUG_EXPECT_EQ(result.value()->child_count(), 1u);
}

DEBUG_TEST(html_parser, parse_with_attributes) {
    parser::html::html_parser p;
    auto result = p.parse(R"(<div id="app" class="main">content</div>)");
    DEBUG_EXPECT_TRUE(result.is_success());

    auto doc = result.value();
    DEBUG_EXPECT_EQ(doc->child_count(), 1u);
    auto div = doc->first_child();
    DEBUG_EXPECT_TRUE(div != nullptr);
    DEBUG_EXPECT_TRUE(div->has_attribute("id"));
    DEBUG_EXPECT_STREQ(div->get_attribute("id").value().c_str(), "app");
}

DEBUG_TEST(html_parser, parse_nested) {
    parser::html::html_parser p;
    auto result = p.parse(R"(
        <html>
            <body>
                <div id="root">
                    <span>hello</span>
                </div>
            </body>
        </html>
    )");
    DEBUG_EXPECT_TRUE(result.is_success());

    auto span = result.value()->find_by_tag("span");
    DEBUG_EXPECT_TRUE(span != nullptr);
}

DEBUG_TEST(html_parser, parse_self_closing) {
    parser::html::html_parser p;
    auto result = p.parse(R"(<br><img src="test.png"><input type="text">)");
    DEBUG_EXPECT_TRUE(result.is_success());
    DEBUG_EXPECT_EQ(result.value()->child_count(), 3u);
}

DEBUG_TEST(html_parser, parse_comment) {
    parser::html::html_parser p;
    auto result = p.parse("<!-- comment --><div></div>");
    DEBUG_EXPECT_TRUE(result.is_success());
    DEBUG_EXPECT_EQ(result.value()->child_count(), 2u);
}

DEBUG_TEST(html_parser, parse_malformed) {
    parser::html::html_parser p;
    auto result = p.parse("<div><span>unclosed");
    DEBUG_EXPECT_TRUE(result.is_success());

    auto div = result.value()->find_by_tag("div");
    DEBUG_EXPECT_TRUE(div != nullptr);
}

// ═══════════════════════════════════════════════════
// parser::html::serializer 序列化测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(serializer, roundtrip) {
    parser::html::html_parser p;
    auto result = p.parse("<div>hello</div>");
    DEBUG_EXPECT_TRUE(result.is_success());

    parser::html::serializer ser;
    std::string html = ser.serialize(result.value());
    DEBUG_EXPECT_TRUE(html.find("<div>") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("hello") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("</div>") != std::string::npos);
}

DEBUG_TEST(serializer, escape_html) {
    auto text_node = parser::html::dom_node::create_text("<script>alert('xss')</script>");

    parser::html::serializer ser;
    std::string output = ser.serialize_node(text_node);
    DEBUG_EXPECT_TRUE(output.find("<script>") == std::string::npos);
}

// ═══════════════════════════════════════════════════
// parser::html::js_bridge JS 桥接测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(js_bridge, create_context) {
    auto ctx = parser::html::create_js_context();
    DEBUG_EXPECT_TRUE(ctx != nullptr);
}

#if defined(DSWY_PARSER_JS_ENABLED) && DSWY_PARSER_JS_ENABLED
DEBUG_TEST(js_bridge, enabled_context_evaluates_script) {
    auto ctx = parser::html::create_js_context();
    DEBUG_EXPECT_TRUE(ctx->evaluate_script("var dswy_probe = 'ok';"));
    auto probe = ctx->get_global_string("dswy_probe");
    DEBUG_EXPECT_TRUE(probe.has_value());
    if (probe) {
        DEBUG_EXPECT_EQ(*probe, std::string("ok"));
    }
}
#else
DEBUG_TEST(js_bridge, null_context_returns_false) {
    auto ctx = parser::html::create_js_context();
    DEBUG_EXPECT_FALSE(ctx->evaluate_script("1+1"));
    DEBUG_EXPECT_FALSE(ctx->get_global_string("test").has_value());
}
#endif

// ═══════════════════════════════════════════════════
// parser::json::json_value JSON 值测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(json_value, null_value) {
    parser::json::json_value val;
    DEBUG_EXPECT_TRUE(val.is_null());
    DEBUG_EXPECT_EQ(val.size(), 0u);
}

DEBUG_TEST(json_value, bool_value) {
    parser::json::json_value val(true);
    DEBUG_EXPECT_TRUE(val.is_boolean());
    DEBUG_EXPECT_TRUE(val.as_bool());
}

DEBUG_TEST(json_value, number_value) {
    parser::json::json_value val(3.14);
    DEBUG_EXPECT_TRUE(val.is_number());
    DEBUG_EXPECT_FLOAT_EQ(val.as_number(), 3.14, 1e-9);
}

DEBUG_TEST(json_value, string_value) {
    parser::json::json_value val(std::string("hello"));
    DEBUG_EXPECT_TRUE(val.is_string());
    DEBUG_EXPECT_STREQ(val.as_string().c_str(), "hello");
}

DEBUG_TEST(json_value, array_value) {
    parser::json::json_value arr(parser::json::json_value::array_type{});
    arr[0] = parser::json::json_value(1);
    arr[1] = parser::json::json_value(2);
    DEBUG_EXPECT_TRUE(arr.is_array());
    DEBUG_EXPECT_EQ(arr.size(), 2u);
}

DEBUG_TEST(json_value, object_value) {
    parser::json::json_value obj(parser::json::json_value::object_type{});
    obj["name"] = parser::json::json_value(std::string("test"));
    DEBUG_EXPECT_TRUE(obj.is_object());
    DEBUG_EXPECT_EQ(obj["name"].as_string(), "test");
}

// ═══════════════════════════════════════════════════
// 入口
// ═══════════════════════════════════════════════════

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
