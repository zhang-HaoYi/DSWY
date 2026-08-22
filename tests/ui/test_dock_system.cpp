// test_dock_system — Dock 停靠系统单元测试
#include <debug/test.hpp>
#include <UI/Window/control/model/dock_system.h>
#include <UI/Window/control/model/dock_layout.h>
#include <UI/Window/control/model/sidebar.h>
#include <string>

using namespace ui;
using namespace ui::control;

// ===== dock_region 枚举测试 =====
DEBUG_TEST(dock_system, region_enum) {
    DEBUG_EXPECT_EQ(static_cast<int>(dock_region::left), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(dock_region::right), 1);
    DEBUG_EXPECT_EQ(static_cast<int>(dock_region::top), 2);
    DEBUG_EXPECT_EQ(static_cast<int>(dock_region::bottom), 3);
    DEBUG_EXPECT_EQ(static_cast<int>(dock_region::center), 4);
    DEBUG_EXPECT_EQ(static_cast<int>(dock_region::floating), 5);
}

// ===== dock_panel_info 结构测试 =====
DEBUG_TEST(dock_system, panel_info_defaults) {
    dock_panel_info info;
    DEBUG_EXPECT_TRUE(info.closable);
    DEBUG_EXPECT_TRUE(info.floatable);
    DEBUG_EXPECT_EQ(info.min_width, 100);
    DEBUG_EXPECT_EQ(info.min_height, 60);
    DEBUG_EXPECT_EQ(info.default_width, 260);
    DEBUG_EXPECT_EQ(info.default_height, 200);
    DEBUG_EXPECT_EQ(info.default_region, dock_region::left);
    DEBUG_EXPECT_TRUE(info.id.empty());
    DEBUG_EXPECT_TRUE(info.title.empty());
}

// ===== dock_panel 控件测试 =====
DEBUG_TEST(dock_system, dock_panel_basic) {
    dock_panel panel;

    // 默认尺寸
    DEBUG_EXPECT_EQ(panel.get_width(), 260);
    DEBUG_EXPECT_EQ(panel.get_height(), 200);

    // 设置面板信息
    dock_panel_info info;
    info.id = "test.panel";
    info.title = "测试面板";
    panel.set_panel_info(info);

    DEBUG_EXPECT_EQ(panel.get_panel_id(), "test.panel");
    DEBUG_EXPECT_EQ(panel.get_text(), "测试面板");

    // 状态管理
    DEBUG_EXPECT_FALSE(panel.is_active());
    panel.set_active(true);
    DEBUG_EXPECT_TRUE(panel.is_active());

    DEBUG_EXPECT_FALSE(panel.is_floating());
    panel.set_floating(true);
    DEBUG_EXPECT_TRUE(panel.is_floating());

    DEBUG_EXPECT_FALSE(panel.is_collapsed());
    panel.set_collapsed(true);
    DEBUG_EXPECT_TRUE(panel.is_collapsed());
}

// ===== dock_panel 内容区计算测试 =====
DEBUG_TEST(dock_system, dock_panel_content_rect) {
    dock_panel panel;
    panel.set_bounds(rect(10, 20, 300, 200));

    // 默认标题栏高度 28，未折叠
    rect content = panel.get_content_rect();
    DEBUG_EXPECT_EQ(content.x, 11);
    DEBUG_EXPECT_EQ(content.y, 49);  // 20 + 28 + 1
    DEBUG_EXPECT_EQ(content.width, 298);  // 300 - 2
    DEBUG_EXPECT_EQ(content.height, 170); // 200 - 28 - 2

    // 折叠模式
    panel.set_collapsed(true);
    content = panel.get_content_rect();
    DEBUG_EXPECT_EQ(content.x, 11);
    DEBUG_EXPECT_EQ(content.y, 21);  // 20 + 0 + 1
    DEBUG_EXPECT_EQ(content.width, 298);
    DEBUG_EXPECT_EQ(content.height, 198); // 200 - 0 - 2
}

// ===== dock_system 基本功能测试 =====
DEBUG_TEST(dock_system, system_basic) {
    dock_system system;
    system.set_bounds(rect(0, 0, 800, 600));

    // 默认尺寸
    DEBUG_EXPECT_EQ(system.get_width(), 800);
    DEBUG_EXPECT_EQ(system.get_height(), 600);

    // 注册面板
    dock_panel_info info;
    info.id = "test.panel1";
    info.title = "面板1";
    info.default_region = dock_region::left;
    info.factory = []() -> control_base* { return nullptr; };

    system.register_panel(info);
    DEBUG_EXPECT_TRUE(system.find_registered_panel("test.panel1") != nullptr);
    DEBUG_EXPECT_TRUE(system.find_registered_panel("nonexistent") == nullptr);

    // 取消注册
    system.unregister_panel("test.panel1");
    DEBUG_EXPECT_TRUE(system.find_registered_panel("test.panel1") == nullptr);
}

// ===== dock_system 显示/隐藏面板测试 =====
DEBUG_TEST(dock_system, show_hide_panel) {
    dock_system system;
    system.set_bounds(rect(0, 0, 800, 600));

    dock_panel_info info;
    info.id = "test.panel1";
    info.title = "面板1";
    info.default_region = dock_region::left;
    info.factory = []() -> control_base* { return nullptr; };

    system.register_panel(info);

    // 显示面板
    system.show_panel("test.panel1");
    auto* panel = system.find_panel("test.panel1");
    DEBUG_EXPECT_NE(panel, nullptr);
    DEBUG_EXPECT_TRUE(panel->is_visible());

    // 隐藏面板
    system.hide_panel("test.panel1");
    DEBUG_EXPECT_FALSE(panel->is_visible());

    // 关闭面板
    system.show_panel("test.panel1");
    DEBUG_EXPECT_TRUE(panel->is_visible());
    system.close_panel("test.panel1");
    DEBUG_EXPECT_TRUE(system.find_panel("test.panel1") == nullptr);
}

// ===== dock_system 区域管理测试 =====
DEBUG_TEST(dock_system, region_management) {
    dock_system system;
    system.set_bounds(rect(0, 0, 800, 600));

    // 默认区域尺寸
    DEBUG_EXPECT_EQ(system.get_region_size(dock_region::left), 260);
    DEBUG_EXPECT_EQ(system.get_region_size(dock_region::right), 260);

    // 设置区域尺寸
    system.set_region_size(dock_region::left, 300);
    DEBUG_EXPECT_EQ(system.get_region_size(dock_region::left), 300);

    // 区域可见性
    DEBUG_EXPECT_FALSE(system.is_region_visible(dock_region::left)); // 无面板
    system.set_region_visible(dock_region::left, true);
    DEBUG_EXPECT_TRUE(system.is_region_visible(dock_region::left));
}

// ===== dock_system 浮动面板测试 =====
DEBUG_TEST(dock_system, float_panel) {
    dock_system system;
    system.set_bounds(rect(0, 0, 800, 600));

    dock_panel_info info;
    info.id = "test.panel1";
    info.title = "面板1";
    info.default_region = dock_region::left;
    system.register_panel(info);

    system.show_panel("test.panel1");
    auto* panel = system.find_panel("test.panel1");
    DEBUG_EXPECT_NE(panel, nullptr);
    DEBUG_EXPECT_FALSE(panel->is_floating());

    // 浮动
    system.float_panel("test.panel1");
    DEBUG_EXPECT_TRUE(panel->is_floating());

    // 停靠回区域
    system.dock_panel_to_region("test.panel1", dock_region::right);
    DEBUG_EXPECT_FALSE(panel->is_floating());
}

// ===== dock_system 分隔条尺寸测试 =====
DEBUG_TEST(dock_system, splitter_width) {
    dock_system system;
    DEBUG_EXPECT_EQ(system.get_splitter_width(), 4);
    system.set_splitter_width(6);
    DEBUG_EXPECT_EQ(system.get_splitter_width(), 6);
}

// ===== dock_layout 布局数据测试 =====
DEBUG_TEST(dock_layout, panel_layout_data_serialization) {
    dock_panel_layout_data data;
    data.id = "test.panel";
    data.title = "测试面板";
    data.region = dock_region::left;
    data.panel_rect = rect(10, 20, 300, 200);
    data.visible = true;
    data.floating = false;
    data.collapsed = false;
    data.order = 0;

    // 序列化
    std::string json = data.to_json();
    DEBUG_EXPECT_TRUE(json.find("\"id\":\"test.panel\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"title\":\"测试面板\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"region\":0") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"x\":10") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"y\":20") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"w\":300") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"h\":200") != std::string::npos);

    // 反序列化
    auto restored = dock_panel_layout_data::from_json(json);
    DEBUG_EXPECT_EQ(restored.id, "test.panel");
    DEBUG_EXPECT_EQ(restored.title, "测试面板");
    DEBUG_EXPECT_EQ(restored.region, dock_region::left);
    DEBUG_EXPECT_EQ(restored.panel_rect.x, 10);
    DEBUG_EXPECT_EQ(restored.panel_rect.y, 20);
    DEBUG_EXPECT_EQ(restored.panel_rect.width, 300);
    DEBUG_EXPECT_EQ(restored.panel_rect.height, 200);
    DEBUG_EXPECT_TRUE(restored.visible);
    DEBUG_EXPECT_FALSE(restored.floating);
    DEBUG_EXPECT_FALSE(restored.collapsed);
    DEBUG_EXPECT_EQ(restored.order, 0);
}

// ===== dock_layout 布局方案序列化测试 =====
DEBUG_TEST(dock_layout, layout_scheme_serialization) {
    dock_layout_scheme scheme;
    scheme.name = "默认布局";
    scheme.description = "默认工作区布局";
    scheme.splitter_width = 4;

    // 添加区域数据
    dock_region_layout_data left_region;
    left_region.region = dock_region::left;
    left_region.size = 260;
    left_region.visible = true;

    dock_panel_layout_data panel;
    panel.id = "explorer";
    panel.title = "资源管理器";
    panel.region = dock_region::left;
    panel.panel_rect = rect(0, 0, 260, 400);
    panel.visible = true;
    panel.order = 0;
    left_region.panels.push_back(panel);
    scheme.regions.push_back(left_region);

    // 序列化
    std::string json = scheme.to_json();
    DEBUG_EXPECT_TRUE(json.find("\"name\":\"默认布局\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"splitter_width\":4") != std::string::npos);

    // 反序列化
    auto restored = dock_layout_scheme::from_json(json);
    DEBUG_EXPECT_EQ(restored.name, "默认布局");
    DEBUG_EXPECT_EQ(restored.description, "默认工作区布局");
    DEBUG_EXPECT_EQ(restored.splitter_width, 4);
    DEBUG_EXPECT_GE(restored.regions.size(), 1);
    if (!restored.regions.empty()) {
        DEBUG_EXPECT_EQ(restored.regions[0].region, dock_region::left);
        DEBUG_EXPECT_EQ(restored.regions[0].size, 260);
        DEBUG_EXPECT_TRUE(restored.regions[0].visible);
        DEBUG_EXPECT_GE(restored.regions[0].panels.size(), 1);
        if (!restored.regions[0].panels.empty()) {
            DEBUG_EXPECT_EQ(restored.regions[0].panels[0].id, "explorer");
        }
    }
}

// ===== dock_layout_manager 测试 =====
DEBUG_TEST(dock_layout, layout_manager_basic) {
    dock_layout_manager manager;

    // 创建方案
    dock_layout_scheme scheme;
    scheme.name = "测试方案";
    scheme.description = "测试用布局";

    manager.add_scheme(scheme);
    DEBUG_EXPECT_EQ(manager.get_scheme_count(), 1);

    // 查找方案
    auto* found = manager.find_scheme("测试方案");
    DEBUG_EXPECT_TRUE(found != nullptr);
    DEBUG_EXPECT_EQ(found->name, "测试方案");

    // 查找不存在的方案
    DEBUG_EXPECT_TRUE(manager.find_scheme("不存在") == nullptr);

    // 移除方案
    DEBUG_EXPECT_TRUE(manager.remove_scheme("测试方案"));
    DEBUG_EXPECT_EQ(manager.get_scheme_count(), 0);
    DEBUG_EXPECT_FALSE(manager.remove_scheme("不存在"));
}

// ===== dock_layout 自动保存配置测试 =====
DEBUG_TEST(dock_layout, auto_save_config) {
    dock_layout_manager manager;

    DEBUG_EXPECT_FALSE(manager.is_auto_save_enabled());
    DEBUG_EXPECT_EQ(manager.get_auto_save_interval(), 30000);

    manager.set_auto_save_interval(5000);
    DEBUG_EXPECT_EQ(manager.get_auto_save_interval(), 5000);

    // 最小值限制
    manager.set_auto_save_interval(100);
    DEBUG_EXPECT_EQ(manager.get_auto_save_interval(), 1000);
}

// ===== sidebar dock 集成测试 =====
DEBUG_TEST(dock_system, sidebar_dock_integration) {
    // 验证 sidebar 的 dock_config 结构
    sidebar::dock_config config;
    DEBUG_EXPECT_EQ(config.id, "sidebar");
    DEBUG_EXPECT_EQ(config.title, "侧边栏");
    DEBUG_EXPECT_TRUE(config.closable);
    DEBUG_EXPECT_TRUE(config.floatable);
    DEBUG_EXPECT_EQ(config.default_width, 260);
    DEBUG_EXPECT_EQ(config.default_height, 400);
}

// ===== dock_system 完整布局计算测试 =====
DEBUG_TEST(dock_system, layout_calculation) {
    dock_system system;
    system.set_bounds(rect(0, 0, 800, 600));

    // 显示左区域和右区域
    system.set_region_visible(dock_region::left, true);
    system.set_region_visible(dock_region::right, true);
    system.set_region_size(dock_region::left, 200);
    system.set_region_size(dock_region::right, 200);

    system.recalc_layout();

    // 验证区域矩形
    rect left_rect = system.get_region_rect(dock_region::left);
    DEBUG_EXPECT_EQ(left_rect.x, 0);
    DEBUG_EXPECT_EQ(left_rect.y, 0);
    DEBUG_EXPECT_EQ(left_rect.width, 200);
    DEBUG_EXPECT_EQ(left_rect.height, 600);

    rect right_rect = system.get_region_rect(dock_region::right);
    DEBUG_EXPECT_EQ(right_rect.x, 600);  // 204 + 596 - 200
    DEBUG_EXPECT_EQ(right_rect.y, 0);
    DEBUG_EXPECT_EQ(right_rect.width, 200);
    DEBUG_EXPECT_EQ(right_rect.height, 600);

    // 中心区域
    rect center = system.get_center_rect();
    DEBUG_EXPECT_EQ(center.x, 204);  // 200 + 4
    DEBUG_EXPECT_EQ(center.y, 0);
    DEBUG_EXPECT_EQ(center.width, 392);  // 800 - 200 - 4 - 200 - 4
    DEBUG_EXPECT_EQ(center.height, 600);
}

// ===== dock_system 多面板注册测试 =====
DEBUG_TEST(dock_system, multiple_panels) {
    dock_system system;

    dock_panel_info info1, info2, info3;
    info1.id = "panel1";
    info2.id = "panel2";
    info3.id = "panel3";

    system.register_panel(info1);
    system.register_panel(info2);
    system.register_panel(info3);

    DEBUG_EXPECT_EQ(system.get_registered_panels().size(), 3);

    // 重复注册不增加
    system.register_panel(info1);
    DEBUG_EXPECT_EQ(system.get_registered_panels().size(), 3);
}

// ===== dock_layout JSON 特殊字符转义测试 =====
DEBUG_TEST(dock_layout, json_escape) {
    dock_panel_layout_data data;
    data.id = "test\"panel";
    data.title = "测试\n面板";

    std::string json = data.to_json();
    DEBUG_EXPECT_TRUE(json.find("\\\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\\n") != std::string::npos);

    auto restored = dock_panel_layout_data::from_json(json);
    DEBUG_EXPECT_EQ(restored.id, "test\"panel");
    DEBUG_EXPECT_EQ(restored.title, "测试\n面板");
}

// ===== 主函数 =====
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}