// ==============================================================================
// test_webui_types.cpp
// WebUI 句柄类型单元测试（debug::test 框架）
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/webui/core/webui_types.h"

DEBUG_TEST(webui_types, handle_creation) {
    const rhi::webui::buffer_handle h1;
    DEBUG_EXPECT_FALSE(h1.is_valid());
    DEBUG_EXPECT_EQ(h1.id(), 0u);

    const rhi::webui::buffer_handle h2(42);
    DEBUG_EXPECT_TRUE(h2.is_valid());
    DEBUG_EXPECT_EQ(h2.id(), 42u);

    const rhi::webui::buffer_handle h3(42);
    DEBUG_EXPECT_TRUE(h2 == h3);

    const rhi::webui::texture_handle h4(42);
    DEBUG_EXPECT_TRUE(h4.is_valid());
    DEBUG_EXPECT_EQ(h4.id(), 42u);
}

DEBUG_TEST(webui_types, handle_comparison) {
    const rhi::webui::buffer_handle h1(1);
    const rhi::webui::buffer_handle h2(2);
    DEBUG_EXPECT_TRUE(h1 < h2);
    DEBUG_EXPECT_TRUE(h2 != h1);
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
