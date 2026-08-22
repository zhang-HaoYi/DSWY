/// @file test_ui_html_layout.cpp
/// @brief Window UI HTML 文本化布局保存/加载器测试
///
/// 使用 debug::test 框架验证 ui::html 桥接模块的序列化与反序列化能力。

#include <debug/test.hpp>
#include <UI/Window/html/ui_html_serializer.h>
#include <UI/Window/html/ui_html_loader.h>
#include <UI/Window/html/ui_html_mapping.h>
#include <UI/Window/scene.h>
#include <UI/Window/control/model/container.h>
#include <UI/Window/control/model/panel.h>
#include <UI/Window/control/model/button.h>
#include <UI/Window/control/model/label.h>
#include <UI/Window/control/model/text_editor.h>
#include <parser/html/html_parser.h>

#include <filesystem>
#include <sstream>

using namespace ui;
using namespace ui::control;
using namespace ui::html;

// =============================================================================
// 基础类型转换测试
// =============================================================================

DEBUG_TEST(ui_html_mapping, color_roundtrip) {
    color c(255, 128, 64, 255);
    std::string hex = color_to_hex(c);
    DEBUG_EXPECT_STREQ(hex.c_str(), "#FF8040");

    auto r = color_from_hex_string("#FF8040");
    DEBUG_ASSERT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(r.value().r), 255);
    DEBUG_EXPECT_EQ(static_cast<int>(r.value().g), 128);
    DEBUG_EXPECT_EQ(static_cast<int>(r.value().b), 64);
    DEBUG_EXPECT_EQ(static_cast<int>(r.value().a), 255);
}

DEBUG_TEST(ui_html_mapping, color_short_hex) {
    auto r = color_from_hex_string("#F80");
    DEBUG_ASSERT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(r.value().r), 255);
    DEBUG_EXPECT_EQ(static_cast<int>(r.value().g), 136);
    DEBUG_EXPECT_EQ(static_cast<int>(r.value().b), 0);
}

DEBUG_TEST(ui_html_mapping, color_invalid) {
    auto r = color_from_hex_string("not-a-color");
    DEBUG_EXPECT_FALSE(r.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(r.error()), static_cast<int>(error::invalid_attribute));
}

DEBUG_TEST(ui_html_mapping, bool_and_stretch) {
    auto b = bool_from_string("true");
    DEBUG_ASSERT_TRUE(b.ok());
    DEBUG_EXPECT_TRUE(b.value());

    auto s = stretch_mode_from_string("fill-h");
    DEBUG_ASSERT_TRUE(s.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(s.value()), static_cast<int>(stretch_mode::fill_h));

    auto bad = stretch_mode_from_string("stretch-everywhere");
    DEBUG_EXPECT_FALSE(bad.ok());
}

// =============================================================================
// 保存与加载单个控件
// =============================================================================

DEBUG_TEST(ui_html_serializer, save_simple_button) {
    scene sc;
    sc.set_size(800, 600);

    button* btn = sc.add_control_model<button>();
    DEBUG_ASSERT_NE(btn, nullptr);
    btn->set_name("ok_btn");
    btn->set_text("确定");
    btn->set_position(10, 20);
    btn->set_size(120, 40);
    btn->set_background_color(color::from_hex(0xFF8040));

    auto result = save_scene(sc);
    DEBUG_ASSERT_TRUE(result.ok());
    std::string html = result.value();
    std::cout << "[save_simple_button] html:\n" << html << "\n";

    DEBUG_EXPECT_TRUE(html.find("<window") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("<button") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("id=\"ok_btn\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("text=\"确定\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("bg-color=\"#FF8040\"") != std::string::npos);
}

DEBUG_TEST(ui_html_loader, load_simple_button) {
    const char* html = R"(
        <window width="800" height="600">
            <button id="cancel_btn" text="取消" x="30" y="50" width="100" height="35"
                    bg-color="#4080FF" text-color="#FFFFFF" visible="false" enabled="false"/>
        </window>
    )";

    scene sc;
    auto result = load_scene(sc, html);
    DEBUG_ASSERT_TRUE(result.ok());

    DEBUG_EXPECT_EQ(sc.width(), 800);
    DEBUG_EXPECT_EQ(sc.height(), 600);
    DEBUG_EXPECT_EQ(sc.get_controls().size(), 1u);

    auto* btn_model = sc.get_control("cancel_btn");
    DEBUG_ASSERT_NE(btn_model, nullptr);
    auto* btn = btn_model->get<button>();
    DEBUG_ASSERT_NE(btn, nullptr);
    DEBUG_EXPECT_STREQ(btn->get_text().c_str(), "取消");
    DEBUG_EXPECT_EQ(btn->get_x(), 30);
    DEBUG_EXPECT_EQ(btn->get_y(), 50);
    DEBUG_EXPECT_EQ(btn->get_width(), 100);
    DEBUG_EXPECT_EQ(btn->get_height(), 35);
    DEBUG_EXPECT_FALSE(btn->is_visible());
    DEBUG_EXPECT_FALSE(btn->is_enabled());
}

// =============================================================================
// 容器与子控件层级往返测试
// =============================================================================

DEBUG_TEST(ui_html_roundtrip, container_with_children) {
    scene src_sc;
    src_sc.set_size(1024, 768);

    container* root = src_sc.add_control_model<container>();
    DEBUG_ASSERT_NE(root, nullptr);
    root->set_name("root_container");
    root->set_position(0, 0);
    root->set_size(1024, 768);
    root->set_stretch_mode(stretch_mode::fill);

    button* btn = src_sc.add_control_model<button>();
    btn->set_name("submit");
    btn->set_text("提交");
    btn->set_position(20, 20);
    btn->set_size(100, 36);
    root->add_child(btn);

    label* lbl = src_sc.add_control_model<label>();
    lbl->set_name("hint");
    lbl->set_text("提示信息");
    lbl->set_position(20, 70);
    lbl->set_size(200, 24);
    root->add_child(lbl);

    // 保存
    auto save_result = save_scene(src_sc);
    DEBUG_ASSERT_TRUE(save_result.ok());
    std::string html = save_result.value();

    // 加载到新场景
    scene dst_sc;
    auto load_result = load_scene(dst_sc, html);
    DEBUG_ASSERT_TRUE(load_result.ok());

    DEBUG_EXPECT_EQ(dst_sc.width(), 1024);
    DEBUG_EXPECT_EQ(dst_sc.height(), 768);
    // 加载后场景只持有顶层控件，子控件由容器持有
    DEBUG_EXPECT_EQ(dst_sc.get_controls().size(), 1u);

    auto* root_model = dst_sc.get_control("root_container");
    DEBUG_ASSERT_NE(root_model, nullptr);
    auto* loaded_root = root_model->get<container>();
    DEBUG_ASSERT_NE(loaded_root, nullptr);
    DEBUG_EXPECT_EQ(static_cast<int>(loaded_root->get_stretch_mode()), static_cast<int>(stretch_mode::fill));
    DEBUG_EXPECT_EQ(loaded_root->child_count(), 2u);

    auto* loaded_btn = loaded_root->children()[0];
    DEBUG_ASSERT_NE(loaded_btn, nullptr);
    DEBUG_EXPECT_STREQ(loaded_btn->get_text().c_str(), "提交");
    DEBUG_EXPECT_EQ(static_cast<int>(loaded_btn->get_type()), static_cast<int>(control_type::button));

    auto* loaded_lbl = loaded_root->children()[1];
    DEBUG_ASSERT_NE(loaded_lbl, nullptr);
    DEBUG_EXPECT_STREQ(loaded_lbl->get_text().c_str(), "提示信息");
}

// =============================================================================
// 布局引擎联动测试
// =============================================================================

DEBUG_TEST(ui_html_layout, stretch_on_resize) {
    const char* html = R"(
        <window width="800" height="600">
            <container id="fill_container" stretch="fill" x="0" y="0" width="100" height="100">
                <label id="child" text="拉伸测试" x="10" y="10" width="80" height="20"/>
            </container>
        </window>
    )";

    scene sc;
    auto result = load_scene(sc, html);
    DEBUG_ASSERT_TRUE(result.ok());

    auto* container_model = sc.get_control("fill_container");
    DEBUG_ASSERT_NE(container_model, nullptr);
    auto* ctrl = container_model->get_control();
    DEBUG_ASSERT_NE(ctrl, nullptr);

    // 加载后 layout_all_controls 已触发，容器应被拉伸到窗口尺寸
    DEBUG_EXPECT_EQ(ctrl->get_bounds().width, 800);
    DEBUG_EXPECT_EQ(ctrl->get_bounds().height, 600);

    // resize 场景后应继续保持 fill
    sc.on_resize(1920, 1080);
    DEBUG_EXPECT_EQ(ctrl->get_bounds().width, 1920);
    DEBUG_EXPECT_EQ(ctrl->get_bounds().height, 1080);
}

// =============================================================================
// 文件 IO 测试
// =============================================================================

DEBUG_TEST(ui_html_file, save_and_load_file) {
    scene src_sc;
    src_sc.set_size(640, 480);

    std::cout << "[save_and_load_file] 创建 panel\n";
    panel* p = src_sc.add_control_model<panel>();
    p->set_name("main_panel");
    p->set_text("主面板");
    p->set_position(0, 0);
    p->set_size(640, 480);

    std::cout << "[save_and_load_file] 创建 button\n";
    button* btn = src_sc.add_control_model<button>();
    btn->set_name("file_btn");
    btn->set_text("文件");
    btn->set_position(10, 10);
    btn->set_size(80, 30);
    p->add_child(btn);

    std::filesystem::path tmp_path = std::filesystem::temp_directory_path() / "mylib_ui_html_test.html";
    std::cout << "[save_and_load_file] 保存到 " << tmp_path << "\n";
    auto save_result = save_to_file(src_sc, tmp_path);
    DEBUG_ASSERT_TRUE(save_result.ok());

    std::cout << "[save_and_load_file] 读取文件内容\n";
    {
        std::ifstream in(tmp_path);
        std::stringstream ss;
        ss << in.rdbuf();
        std::cout << "[save_and_load_file] 文件内容:\n" << ss.str() << "\n";
    }

    std::cout << "[save_and_load_file] 加载到 dst_sc\n";
    scene dst_sc;
    auto load_result = load_from_file(dst_sc, tmp_path);
    DEBUG_ASSERT_TRUE(load_result.ok());

    std::cout << "[save_and_load_file] 验证结果\n";
    // 加载后只保留顶层 panel，button 作为 panel 子控件
    DEBUG_EXPECT_EQ(dst_sc.get_controls().size(), 1u);
    auto* panel_model = dst_sc.get_control("main_panel");
    DEBUG_ASSERT_NE(panel_model, nullptr);
    auto* loaded_panel = panel_model->get<panel>();
    DEBUG_ASSERT_NE(loaded_panel, nullptr);
    DEBUG_EXPECT_EQ(loaded_panel->child_count(), 1u);

    std::filesystem::remove(tmp_path);
}

// =============================================================================
// 错误处理测试
// =============================================================================

DEBUG_TEST(ui_html_error, unknown_tag) {
    const char* html = R"(<window><unknown-widget id="x"/></window>)";
    scene sc;
    auto result = load_scene(sc, html);
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(result.error()), static_cast<int>(error::unknown_tag));
}

DEBUG_TEST(ui_html_error, invalid_color) {
    const char* html = R"(<window><button id="b" bg-color="rainbow"/></window>)";
    scene sc;
    auto result = load_scene(sc, html);
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(result.error()), static_cast<int>(error::invalid_attribute));
}

DEBUG_TEST(ui_html_error, invalid_root) {
    const char* html = R"(<panel id="root"><button id="b"/></panel>)";
    scene sc;
    auto result = load_scene(sc, html);
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(result.error()), static_cast<int>(error::invalid_hierarchy));
}

// =============================================================================
// split_panel 特定属性测试
// =============================================================================

DEBUG_TEST(ui_html_split_panel, ratio_roundtrip) {
    scene src_sc;
    src_sc.set_size(800, 600);

    split_panel* sp = src_sc.add_control_model<split_panel>();
    sp->set_name("sp");
    sp->set_size(800, 600);
    sp->set_split_ratio(0.35f);

    auto result = save_scene(src_sc);
    DEBUG_ASSERT_TRUE(result.ok());

    scene dst_sc;
    auto load_result = load_scene(dst_sc, result.value());
    DEBUG_ASSERT_TRUE(load_result.ok());

    auto* sp_model = dst_sc.get_control("sp");
    DEBUG_ASSERT_NE(sp_model, nullptr);
    auto* loaded = sp_model->get<split_panel>();
    DEBUG_ASSERT_NE(loaded, nullptr);
    DEBUG_EXPECT_FLOAT_EQ(loaded->get_split_ratio(), 0.35f, 1e-4);
}

// =============================================================================
// 入口
// =============================================================================

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
