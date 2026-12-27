// ==============================================================================
// test_resource_manager.cpp
// WebUI 资源生命周期管理器单元测试（debug::test 框架）
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/webui/core/resource_manager.h"

DEBUG_TEST(webui_resource_manager, register_resource) {
    rhi::webui::resource_manager mgr;
    const uint32_t id1 = mgr.register_resource(rhi::webui::resource_type::buffer, "test buffer");
    DEBUG_EXPECT_EQ(id1, 1u);
    DEBUG_EXPECT_EQ(mgr.get_resource_count(), static_cast<size_t>(1));

    const uint32_t id2 = mgr.register_resource(rhi::webui::resource_type::texture, "test texture");
    DEBUG_EXPECT_EQ(id2, 2u);
    DEBUG_EXPECT_EQ(mgr.get_resource_count(), static_cast<size_t>(2));
}

DEBUG_TEST(webui_resource_manager, unregister_resource) {
    rhi::webui::resource_manager mgr;
    const uint32_t id = mgr.register_resource(rhi::webui::resource_type::buffer);
    DEBUG_EXPECT_TRUE(mgr.is_resource_valid(id));
    mgr.unregister_resource(id);
    DEBUG_EXPECT_FALSE(mgr.is_resource_valid(id));
    DEBUG_EXPECT_EQ(mgr.get_resource_count(), static_cast<size_t>(0));
}

DEBUG_TEST(webui_resource_manager, get_resource) {
    rhi::webui::resource_manager mgr;
    const uint32_t id = mgr.register_resource(rhi::webui::resource_type::shader, "vertex shader");
    const auto info = mgr.get_resource(id);
    DEBUG_EXPECT_EQ(info.id, id);
    DEBUG_EXPECT_TRUE(info.type == rhi::webui::resource_type::shader);
    DEBUG_EXPECT_TRUE(info.description == "vertex shader");
}

DEBUG_TEST(webui_resource_manager, clear) {
    rhi::webui::resource_manager mgr;
    mgr.register_resource(rhi::webui::resource_type::buffer);
    mgr.register_resource(rhi::webui::resource_type::texture);
    DEBUG_EXPECT_EQ(mgr.get_resource_count(), static_cast<size_t>(2));
    mgr.clear();
    DEBUG_EXPECT_EQ(mgr.get_resource_count(), static_cast<size_t>(0));
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
