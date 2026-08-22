/// @file test_js_engine.cpp
/// @brief JS 引擎单元测试

#include <debug/test.hpp>
#include <parser/html/js_bridge.h>

using namespace parser::html;

DEBUG_TEST(js_engine, create_context) {
    auto ctx = create_js_context();
    DEBUG_EXPECT_TRUE(ctx != nullptr);
}

DEBUG_TEST(js_engine, evaluate_script) {
    auto ctx = create_js_context();
    DEBUG_EXPECT_TRUE(ctx->evaluate_script("var x = 42;"));
}

DEBUG_TEST(js_engine, get_global_string) {
    auto ctx = create_js_context();
    ctx->evaluate_script("var name = 'test';");
    auto result = ctx->get_global_string("name");
    DEBUG_EXPECT_TRUE(result.has_value());
    DEBUG_EXPECT_STREQ(result.value().c_str(), "test");
}

DEBUG_TEST(js_engine, bind_function) {
    auto ctx = create_js_context();
    bool called = false;
    ctx->bind_function("test_func", [&called]() { called = true; });
    ctx->evaluate_script("test_func();");
    DEBUG_EXPECT_TRUE(called);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}