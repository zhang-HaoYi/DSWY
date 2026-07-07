/**
 * test_window_ui.cpp — Window UI 引导式验收测试（全阶段）
 * 测试总数: 30 项
 *   阶段 A+B: 10项 | 阶段 C: 6项 | 阶段 D: 3项 | 阶段 E: 3项
 *   阶段 F: 4项 | Sidebar: 2项 | TreeView: 2项
 * 特性: 开屏导航界面，数字键跳转，支持跳过标记
 */

#include "UI/Window/core/ui_types.h"
#include "UI/Window/core/style.h"
#include "UI/Window/core/ui_event.h"
#include "UI/Window/core/font_manager.h"
#include "UI/Window/core/ui_renderer.h"
#include "UI/Window/core/animation.h"
#include "UI/Window/theme.h"
#include "UI/Window/window_id.h"
#include "UI/Window/window_context.h"
#include "UI/Window/window_manager.h"
#include "UI/Window/scene.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/console_output.h"
#include "UI/Window/control/model/markdown_renderer.h"
#include "UI/Window/control/model/sidebar.h"
#include "UI/Window/control/model/tree_view.h"
#include "message/print.hpp"
#include <SDL2/SDL.h>
#include <iostream>
#include <string>
#include <vector>

using namespace ui;

struct TestResult { std::string name; bool passed = false; };
struct TestCase { std::string title; std::string instruction; std::string hint; };

static std::vector<TestResult> g_results;
static std::vector<TestCase> g_tests = {
    // ===== 阶段 A+B =====
    {"窗口创建（默认无边框+自绘标题栏）", "观察窗口是否为无边框模式，且有自绘标题栏", "窗口应无系统边框，顶部显示自绘标题栏"},
    {"标题栏拖拽移动", "用鼠标按住标题栏空白区域并拖动", "窗口应跟随鼠标移动"},
    {"双击标题栏最大化", "双击标题栏空白区域", "窗口应在最大化和还原之间切换"},
    {"最小化按钮", "点击标题栏最左侧的 — 按钮", "窗口应最小化到任务栏"},
    {"最大化按钮", "点击标题栏中间的 □ 按钮", "窗口应最大化（再次点击还原）"},
    {"关闭按钮", "点击标题栏最右侧的 X 按钮", "窗口应关闭（测试结束）"},
    {"右键系统菜单", "在标题栏空白区域点击鼠标右键", "应弹出系统菜单提示"},
    {"标题溢出保护", "拖动窗口左边框缩小窗口宽度至很小", "标题文字应自动截断并显示省略号"},
    {"窗口缩放（resize handle）", "将鼠标移到窗口顶部边缘，按住并拖动", "窗口应可缩放"},
    {"按钮悬停效果", "将鼠标分别移到最小化、最大化、关闭按钮上", "按钮应显示悬停背景色变化"},
    // ===== 阶段 C：动画引擎 =====
    {"Float 补间动画", "观察下方蓝色色块是否从左向右平滑移动", "色块应以 ease_out 曲线从 x=60 移动到 x=600"},
    {"Color 补间动画", "观察下方色块颜色是否从红色渐变到绿色", "色块应以 ease_in_out 曲线从红变绿"},
    {"循环动画（ping-pong）", "观察下方色块是否在左右来回弹跳", "色块应以 bounce 缓动左右循环移动"},
    {"按钮点击动画", "点击下方「触发动画」按钮", "按钮按下时应缩放到 0.95，松开后弹回 1.0"},
    {"延迟动画", "观察下方色块：前 1 秒静止，之后开始移动", "色块应延迟 1 秒后以 linear 曲线移动"},
    {"动画暂停/恢复", "按 [Space] 暂停/恢复动画", "暂停时色块应停止，恢复后继续移动"},
    // ===== 阶段 D：控制台输出控件 =====
    {"控制台输出（日志追加）", "观察控制台是否自动追加多行日志", "应逐行显示日志，新行有淡入动画"},
    {"控制台滚动", "使用鼠标滚轮在控制台上滚动", "日志应可上下滚动，滚动条2秒后自动隐藏"},
    {"控制台搜索高亮", "观察控制台中 'error' 关键字是否高亮", "搜索匹配的文本应有橙色高亮背景"},
    // ===== 阶段 E：Markdown 渲染器 =====
    {"Markdown 基本渲染", "观察下方 Markdown 内容是否正确渲染", "标题、段落、粗体、列表应正确显示"},
    {"Markdown 代码块", "观察代码块是否有阴影和圆角效果", "代码块应有语法高亮、阴影和圆角"},
    {"Markdown 引用块", "观察引用块是否有左竖线装饰", "引用块应有蓝色左竖线"},
    // ===== 阶段 F：控件动画增强 =====
    {"Button 动画", "将鼠标移到按钮上并点击", "按钮应有 hover 背景色过渡和按下缩放效果"},
    {"Checkbox 动画", "点击复选框切换选中状态", "勾号应有旋转出现动画"},
    {"Slider 动画", "拖动滑块", "滑块应有弹性缩放效果"},
    {"ProgressBar 动画", "观察进度条数值变化", "填充色应平滑过渡"},
    // ===== Sidebar 侧边栏 =====
    {"Sidebar 导航", "点击侧边栏中的导航项", "选中项应有左侧指示条和背景高亮"},
    {"Sidebar 折叠/展开", "点击侧边栏分区标题", "分区应可展开/折叠子项"},
    // ===== TreeView 树形控件 =====
    {"TreeView 展开/折叠", "点击树节点前的箭头图标", "子节点应展开/折叠"},
    {"TreeView 键盘导航", "使用方向键在树中移动", "选中节点应随键盘移动，Left/Right 控制折叠/展开"}
};
static int g_current_test = 0;
static bool g_show_nav_screen = true;  // 开屏导航界面

// 场景控件指针
static control::label* g_title_label = nullptr;
static control::label* g_progress_label = nullptr;
static control::label* g_test_title_label = nullptr;
static control::label* g_instruction_label = nullptr;
static control::label* g_hint_label = nullptr;
static control::label* g_status_label = nullptr;
// 导航界面控件（多行用多个 label）
static control::label* g_nav_title = nullptr;
static control::label* g_nav_line1 = nullptr;
static control::label* g_nav_line2 = nullptr;
static control::label* g_nav_line3 = nullptr;
static control::label* g_nav_line4 = nullptr;
static control::label* g_nav_line5 = nullptr;
static control::label* g_nav_line6 = nullptr;
static control::label* g_nav_line7 = nullptr;
static control::label* g_nav_line8 = nullptr;

// ===== 阶段 C：动画测试状态 =====
static animation::animation_manager g_anim_mgr;
static float g_float_tween_x = 60.0f;          // Float 补间 X 坐标
static color g_color_tween_color = color::red(); // Color 补间颜色
static float g_bounce_x = 60.0f;               // 循环弹跳 X 坐标
static float g_delay_x = 60.0f;                // 延迟动画 X 坐标
static float g_pause_resume_x = 60.0f;         // 暂停/恢复 X 坐标
static animation::tween* g_pause_tween = nullptr; // 暂停控制用
static bool g_anim_paused = false;
static float g_button_scale = 1.0f;            // 按钮缩放动画
static int g_last_phase_c_test = -1;           // 上一次阶段C测试索引

// ===== 阶段 D：控制台输出测试状态 =====
static control::console_output* g_console = nullptr;

// ===== 阶段 E：Markdown 渲染器测试状态 =====
static control::markdown_renderer* g_markdown = nullptr;

// ===== Sidebar 测试状态 =====
static control::sidebar* g_sidebar = nullptr;

// ===== TreeView 测试状态 =====
static control::tree_view* g_treeview = nullptr;

static void init_scene_controls(ui::scene& s) {
    g_title_label = s.add_control<control::label>("Window UI 验收测试");
    g_title_label->set_bounds(rect(250, 20, 400, 40));

    g_progress_label = s.add_control<control::label>("测试 1 / 30");
    g_progress_label->set_bounds(rect(350, 70, 200, 30));

    g_test_title_label = s.add_control<control::label>("当前测试: 窗口创建");
    g_test_title_label->set_bounds(rect(60, 130, 680, 40));

    g_instruction_label = s.add_control<control::label>("请执行以下操作:");
    g_instruction_label->set_bounds(rect(60, 200, 680, 30));

    g_hint_label = s.add_control<control::label>("预期结果: 窗口应无系统边框");
    g_hint_label->set_bounds(rect(60, 260, 680, 30));

    g_status_label = s.add_control<control::label>("按 [P] 通过 | [F] 失败 | [ESC] 退出");
    g_status_label->set_bounds(rect(60, 320, 680, 30));

    // 导航界面控件（开屏显示）
    g_nav_title = s.add_control<control::label>("按数字键跳转到对应阶段:");
    g_nav_title->set_bounds(rect(60, 130, 680, 30));
    g_nav_title->set_font_bold(true);

    g_nav_line1 = s.add_control<control::label>("[1] 阶段 A+B: 窗口基础 (测试 1-10)");
    g_nav_line1->set_bounds(rect(80, 170, 640, 26));

    g_nav_line2 = s.add_control<control::label>("[2] 阶段 C: 动画引擎 (测试 11-16)");
    g_nav_line2->set_bounds(rect(80, 200, 640, 26));

    g_nav_line3 = s.add_control<control::label>("[3] 阶段 D: 控制台输出 (测试 17-19)");
    g_nav_line3->set_bounds(rect(80, 230, 640, 26));

    g_nav_line4 = s.add_control<control::label>("[4] 阶段 E: Markdown 渲染 (测试 20-22)");
    g_nav_line4->set_bounds(rect(80, 260, 640, 26));

    g_nav_line5 = s.add_control<control::label>("[5] 阶段 F: 控件动画增强 (测试 23-26)");
    g_nav_line5->set_bounds(rect(80, 290, 640, 26));

    g_nav_line6 = s.add_control<control::label>("[6] Sidebar 侧边栏 (测试 27-28)");
    g_nav_line6->set_bounds(rect(80, 320, 640, 26));

    g_nav_line7 = s.add_control<control::label>("[7] TreeView 树形控件 (测试 29-30)");
    g_nav_line7->set_bounds(rect(80, 350, 640, 26));

    g_nav_line8 = s.add_control<control::label>("[0] 从头开始全部测试");
    g_nav_line8->set_bounds(rect(80, 380, 640, 26));

    // 阶段 D：控制台输出控件
    g_console = s.add_control<control::console_output>("");
    g_console->set_bounds(rect(60, 370, 680, 200));
    g_console->set_show_line_numbers(true);
    g_console->set_auto_scroll(true);
    g_console->set_search_query("error");

    // 阶段 E：Markdown 渲染器控件（初始隐藏）
    g_markdown = s.add_control<control::markdown_renderer>("");
    g_markdown->set_bounds(rect(60, 370, 680, 200));
    g_markdown->set_visible(false);
    g_markdown->set_markdown("# 标题测试\n\n这是一个 **粗体** 示例。\n\n- 列表项 1\n- 列表项 2\n\n> 这是一个引用块\n\n```cpp\nint main() {\n    return 0;\n}\n```");

    // Sidebar 控件（初始隐藏）
    g_sidebar = s.add_control<control::sidebar>("");
    g_sidebar->set_bounds(rect(60, 370, 220, 200));
    g_sidebar->set_visible(false);
    g_sidebar->set_show_tabs(false);
    g_sidebar->set_show_search(false);
    // 添加测试数据
    control::sidebar_section sec1;
    sec1.title = "文件";
    sec1.id = 1;
    sec1.expanded = true;
    sec1.items.push_back({"main.cpp", "", 101});
    sec1.items.push_back({"header.h", "", 102});
    sec1.items.push_back({"utils.cpp", "", 103});
    g_sidebar->add_section(sec1);
    control::sidebar_section sec2;
    sec2.title = "编辑";
    sec2.id = 2;
    sec2.expanded = true;
    sec2.items.push_back({"撤销", "", 201});
    sec2.items.push_back({"重做", "", 202});
    sec2.items.push_back({"查找", "", 203});
    g_sidebar->add_section(sec2);
    control::sidebar_section sec3;
    sec3.title = "视图";
    sec3.id = 3;
    sec3.expanded = false;
    sec3.items.push_back({"放大", "", 301});
    sec3.items.push_back({"缩小", "", 302});
    g_sidebar->add_section(sec3);

    // TreeView 控件（初始隐藏）
    g_treeview = s.add_control<control::tree_view>("");
    g_treeview->set_bounds(rect(300, 370, 440, 200));
    g_treeview->set_visible(false);
    g_treeview->set_show_search(false);
    g_treeview->set_show_icons(true);
    g_treeview->set_show_lines(true);
    // 添加测试数据
    control::tree_node n;
    n = {"项目根目录", "[D]", 1, -1, true, true, false, nullptr, 0, 0};
    g_treeview->add_node(n);
    n = {"src", "[D]", 2, 1, true, false, false, nullptr, 1, 0};
    g_treeview->add_node(n);
    n = {"main.cpp", "[f]", 3, 2, true, false, false, nullptr, 2, 0};
    g_treeview->add_node(n);
    n = {"utils.cpp", "[f]", 4, 2, true, false, false, nullptr, 2, 1};
    g_treeview->add_node(n);
    n = {"include", "[D]", 5, 1, true, false, false, nullptr, 1, 1};
    g_treeview->add_node(n);
    n = {"header.h", "[f]", 6, 5, true, false, false, nullptr, 2, 0};
    g_treeview->add_node(n);
    n = {"config.json", "[f]", 7, 1, true, false, false, nullptr, 1, 2};
    g_treeview->add_node(n);
    n = {"docs", "[D]", 8, 1, true, false, false, nullptr, 1, 3};
    g_treeview->add_node(n);
    n = {"readme.md", "[f]", 9, 8, true, false, false, nullptr, 2, 0};
    g_treeview->add_node(n);
    g_treeview->expand_node(1);
    g_treeview->expand_node(2);
    g_treeview->expand_node(5);
}

// ===== 阶段 C：初始化动画 =====
static void init_phase_c_animations() {
    g_anim_mgr.clear();

    // 测试 11: Float 补间（ease_out, 2秒）
    g_float_tween_x = 60.0f;
    g_anim_mgr.add_tween(
        animation::tween::create_float(60.0f, 600.0f, 2.0f, animation::easing::ease_out)
            .set_ping_pong(true)
            .set_loop(-1)
            .set_update_callback([](float t) {
                g_float_tween_x = 60.0f + 540.0f * t;
            })
    );

    // 测试 12: Color 补间（ease_in_out, 3秒）
    g_color_tween_color = color::red();
    g_anim_mgr.add_tween(
        animation::tween::create_color(color::red(), color::green(), 3.0f, animation::easing::ease_in_out)
            .set_ping_pong(true)
            .set_loop(-1)
            .set_update_callback([](float) {
                // 通过管理器获取 tween 的当前颜色
                for (auto& tw : g_anim_mgr.get_tweens()) {
                    if (tw.get_type() == animation::tween_type::color_value) {
                        g_color_tween_color = tw.get_color();
                        break;
                    }
                }
            })
    );

    // 测试 13: 循环弹跳（bounce, 1.5秒）
    g_bounce_x = 60.0f;
    g_anim_mgr.add_tween(
        animation::tween::create_float(60.0f, 600.0f, 1.5f, animation::easing::bounce)
            .set_loop(-1)
            .set_update_callback([](float t) {
                g_bounce_x = 60.0f + 540.0f * t;
            })
    );

    // 测试 15: 延迟动画（延迟1秒，linear，2秒，循环）
    g_delay_x = 60.0f;
    g_anim_mgr.add_tween(
        animation::tween::create_float(60.0f, 600.0f, 2.0f, animation::easing::linear)
            .set_delay(1.0f)
            .set_loop(-1)
            .set_update_callback([](float t) {
                g_delay_x = 60.0f + 540.0f * t;
            })
    );

    // 测试 16: 暂停/恢复动画（ease_in_out，2秒）
    g_pause_resume_x = 60.0f;
    g_pause_tween = g_anim_mgr.add_tween(
        animation::tween::create_float(60.0f, 600.0f, 2.0f, animation::easing::ease_in_out)
            .set_ping_pong(true)
            .set_loop(-1)
            .set_update_callback([](float t) {
                g_pause_resume_x = 60.0f + 540.0f * t;
            })
    );
    g_anim_paused = false;
}

// ===== 阶段 D：填充控制台测试数据 =====
static bool g_console_populated = false;
static int g_console_append_idx = 0;

static void populate_console() {
    if (!g_console || g_console_populated) return;

    g_console->clear();
    g_console->append("[INFO]  System initialized successfully", control::log_level::info);
    g_console->append("[DEBUG] Loading configuration from config.json", control::log_level::debug);
    g_console->append("[INFO]  Database connection pool: 10 connections ready", control::log_level::info);
    g_console->append("[WARN]  Deprecated API call detected in module X", control::log_level::warning);
    g_console->append("[ERROR] Connection timeout after 30s - retrying...", control::log_level::error);
    g_console->append("[INFO]  Retry successful, connection established", control::log_level::info);
    g_console->append("[DEBUG] Cache hit ratio: 87.3%", control::log_level::debug);
    g_console->append("[FATAL] Out of memory - heap allocation failed", control::log_level::fatal);
    g_console->append("[ERROR] Failed to write log file: disk full", control::log_level::error);
    g_console->append("[INFO]  Service listening on port 8080", control::log_level::info);
    g_console->append("[INFO]  \x1b[32mANSI green text test\x1b[0m", control::log_level::info);
    g_console->append("[INFO]  \x1b[31mANSI red text test\x1b[0m", control::log_level::info);
    g_console->append("[WARN]  Memory usage at 92%", control::log_level::warning);
    g_console->append("[DEBUG] Thread pool: 4/8 active workers", control::log_level::debug);
    g_console->append("[ERROR] Request failed: HTTP 503 Service Unavailable", control::log_level::error);

    g_console_populated = true;
    g_console_append_idx = 15;
}

// 隐藏导航菜单标签
static void hide_nav_labels() {
    if (g_nav_title) g_nav_title->set_visible(false);
    if (g_nav_line1) g_nav_line1->set_visible(false);
    if (g_nav_line2) g_nav_line2->set_visible(false);
    if (g_nav_line3) g_nav_line3->set_visible(false);
    if (g_nav_line4) g_nav_line4->set_visible(false);
    if (g_nav_line5) g_nav_line5->set_visible(false);
    if (g_nav_line6) g_nav_line6->set_visible(false);
    if (g_nav_line7) g_nav_line7->set_visible(false);
    if (g_nav_line8) g_nav_line8->set_visible(false);
}

static void update_scene_controls() {
    // 导航界面模式
    if (g_show_nav_screen) {
        if (g_title_label) g_title_label->set_text("Window UI 验收测试");
        if (g_progress_label) g_progress_label->set_text("导航界面");
        if (g_test_title_label) g_test_title_label->set_text("");
        if (g_instruction_label) g_instruction_label->set_text("");
        if (g_hint_label) g_hint_label->set_text("");
        if (g_status_label) g_status_label->set_text("按 [数字键] 跳转 | [ESC] 退出");

        // 显示导航菜单
        if (g_nav_title) g_nav_title->set_visible(true);
        if (g_nav_line1) g_nav_line1->set_visible(true);
        if (g_nav_line2) g_nav_line2->set_visible(true);
        if (g_nav_line3) g_nav_line3->set_visible(true);
        if (g_nav_line4) g_nav_line4->set_visible(true);
        if (g_nav_line5) g_nav_line5->set_visible(true);
        if (g_nav_line6) g_nav_line6->set_visible(true);
        if (g_nav_line7) g_nav_line7->set_visible(true);
        if (g_nav_line8) g_nav_line8->set_visible(true);

        // 隐藏所有测试控件
        if (g_console) g_console->set_visible(false);
        if (g_markdown) g_markdown->set_visible(false);
        if (g_sidebar) g_sidebar->set_visible(false);
        if (g_treeview) g_treeview->set_visible(false);
        return;
    }

    // 测试完成界面
    if (g_current_test >= (int)g_tests.size()) {
        if (g_title_label) g_title_label->set_text("验收测试完成");
        if (g_progress_label) {
            int pass = 0;
            for (auto& r : g_results) if (r.passed) pass++;
            g_progress_label->set_text("通过: " + std::to_string(pass) + " / " + std::to_string(g_results.size()));
        }
        if (g_test_title_label) g_test_title_label->set_text("");
        if (g_instruction_label) g_instruction_label->set_text("");
        if (g_hint_label) g_hint_label->set_text("");
        // 隐藏导航菜单
        hide_nav_labels();
        if (g_status_label) {
            std::string result;
            for (size_t i = 0; i < g_results.size(); i++) {
                result += (g_results[i].passed ? "[PASS] " : "[FAIL] ") + g_results[i].name + "\n";
            }
            g_status_label->set_text(result);
        }
        return;
    }

    // 正常测试界面
    hide_nav_labels();
    auto& tc = g_tests[g_current_test];
    if (g_title_label) g_title_label->set_text("Window UI 验收测试");
    if (g_progress_label) g_progress_label->set_text("测试 " + std::to_string(g_current_test + 1) + " / " + std::to_string(g_tests.size()));
    if (g_test_title_label) g_test_title_label->set_text("当前测试: " + tc.title);
    if (g_instruction_label) g_instruction_label->set_text(tc.instruction);
    if (g_hint_label) g_hint_label->set_text("预期结果: " + tc.hint);
    if (g_status_label) g_status_label->set_text("按 [P] 通过 | [F] 失败 | [N] 下一个 | [ESC] 退出");

    // 进入阶段 C 测试时初始化动画
    if (g_current_test >= 10 && g_current_test < 16) {
        int phase_c_idx = g_current_test - 10;
        if (phase_c_idx != g_last_phase_c_test) {
            g_last_phase_c_test = phase_c_idx;
            init_phase_c_animations();
        }
    } else {
        g_last_phase_c_test = -1;
    }

    // 控件可见性控制
    bool is_console_test = (g_current_test >= 16 && g_current_test < 19);
    bool is_markdown_test = (g_current_test >= 19 && g_current_test < 22);
    bool is_sidebar_test = (g_current_test >= 26 && g_current_test < 28);
    bool is_treeview_test = (g_current_test >= 28);

    if (g_console) g_console->set_visible(is_console_test);
    if (g_markdown) g_markdown->set_visible(is_markdown_test);
    if (g_sidebar) g_sidebar->set_visible(is_sidebar_test);
    if (g_treeview) g_treeview->set_visible(is_treeview_test);
}

// ===== 阶段 C/F：渲染动画测试元素 =====
static void render_phase_animations(ui_renderer* r) {
    if (!r) return;

    auto* font = font_manager::instance().get_default_font();

    // 阶段 C 动画测试 (索引 10-15)
    if (g_current_test >= 10 && g_current_test < 16) {
        int test_idx = g_current_test - 10;
        switch (test_idx) {
            case 0: { // Float 补间：蓝色色块从左到右
                r->draw_rounded_rect(
                    rect(static_cast<int>(g_float_tween_x), 380, 60, 40),
                    4, color::from_hex(0x3399FF));
                if (font) r->draw_text("ease_out", point(60, 430), font, color::white());
                break;
            }
            case 1: { // Color 补间：色块从红变绿
                r->draw_rounded_rect(
                    rect(60, 380, 120, 40),
                    4, g_color_tween_color);
                if (font) r->draw_text("red -> green", point(60, 430), font, color::white());
                break;
            }
            case 2: { // 循环弹跳
                r->draw_rounded_rect(
                    rect(static_cast<int>(g_bounce_x), 380, 60, 40),
                    4, color::from_hex(0xFF6633));
                if (font) r->draw_text("bounce loop", point(60, 430), font, color::white());
                break;
            }
            case 3: { // 按钮点击动画
                int bw = static_cast<int>(60 * g_button_scale);
                int bh = static_cast<int>(30 * g_button_scale);
                int bx = 60 + (60 - bw) / 2;
                int by = 380 + (40 - bh) / 2;
                r->draw_rounded_rect(
                    rect(bx, by, bw, bh),
                    4, color::from_hex(0x44AA44));
                if (font) r->draw_text("Click me", point(60, 430), font, color::white());
                break;
            }
            case 4: { // 延迟动画
                r->draw_rounded_rect(
                    rect(static_cast<int>(g_delay_x), 380, 60, 40),
                    4, color::from_hex(0xAA44AA));
                if (font) r->draw_text("delay 1s", point(60, 430), font, color::white());
                break;
            }
            case 5: { // 暂停/恢复
                color block_color = g_anim_paused ? color::from_hex(0xFF4444) : color::from_hex(0x44AAAA);
                r->draw_rounded_rect(
                    rect(static_cast<int>(g_pause_resume_x), 380, 60, 40),
                    4, block_color);
                if (font) r->draw_text(g_anim_paused ? "[PAUSED] 按Space恢复" : "[RUNNING] 按Space暂停", point(60, 430), font, color::white());
                break;
            }
        }
    }

    // 阶段 D 控制台测试 (索引 16-18)
    if (g_current_test >= 16 && g_current_test < 19) {
        populate_console();
        int test_idx = g_current_test - 16;
        switch (test_idx) {
            case 0:
                if (font) r->draw_text("Console: auto-append logs with fade-in animation", point(60, 580), font, color::from_hex(0x888888));
                break;
            case 1:
                if (font) r->draw_text("Console: scroll with mouse wheel, scrollbar auto-hide", point(60, 580), font, color::from_hex(0x888888));
                break;
            case 2:
                if (font) r->draw_text("Console: 'error' keywords highlighted in orange", point(60, 580), font, color::from_hex(0x888888));
                break;
        }
    }

    // 阶段 F 控件动画测试 (索引 22-25)
    if (g_current_test >= 22 && g_current_test < 26) {
        int test_idx = g_current_test - 22;
        switch (test_idx) {
            case 0: // Button 动画
                if (font) r->draw_text("Button: hover color transition + press scale 0.97", point(60, 580), font, color::from_hex(0x888888));
                break;
            case 1: // Checkbox 动画
                if (font) r->draw_text("Checkbox: check rotation 0->90 animation", point(60, 580), font, color::from_hex(0x888888));
                break;
            case 2: // Slider 动画
                if (font) r->draw_text("Slider: thumb elastic scale 1.0->1.2->1.0", point(60, 580), font, color::from_hex(0x888888));
                break;
            case 3: // ProgressBar 动画
                if (font) r->draw_text("ProgressBar: smooth fill color transition", point(60, 580), font, color::from_hex(0x888888));
                break;
        }
    }
}

int main(int argc, char* argv[]) {
    std::cout << "Window UI 验收测试 - 全阶段\n";
    std::cout << "================================\n";
    std::cout << "测试总数: 30 项\n";
    std::cout << "  阶段 A+B: 10项 | 阶段 C: 6项 | 阶段 D: 3项\n";
    std::cout << "  阶段 E: 3项 | 阶段 F: 4项 | Sidebar: 2项 | TreeView: 2项\n";
    std::cout << "================================\n\n";

    ui_config cfg;
    cfg.title = "Window UI 验收测试";
    cfg.width = 800;
    cfg.height = 600;
    cfg.vsync = true;
    cfg.custom_titlebar = true;
    cfg.borderless = true;
    std::cout << "cfg.custom_titlebar=" << cfg.custom_titlebar << std::endl;

    auto& wm = window_manager::get();
    window_id wid = wm.create_window(cfg);
    if (!wid.is_valid()) {
        std::cout << "窗口创建失败\n";
        return 1;
    }

    theme_manager::get().init();
    // 确保使用浅色主题
    theme_manager::get().set_fluent_light();

    auto& ctx = wm.get_window(wid);
    auto& scene = ctx.get_scene();
    scene.on_enter();  // 激活场景（必须！否则 render 不工作）
    init_scene_controls(scene);
    update_scene_controls();

    g_results.resize(g_tests.size());
    for (size_t i = 0; i < g_tests.size(); i++) {
        g_results[i].name = g_tests[i].title;
    }

    std::cout << "开始验收测试...\n";
    std::cout << "  按 [P] 标记通过  |  按 [F] 标记失败  |  按 [ESC] 退出\n";
    std::cout << "  阶段C: [Space] 暂停/恢复动画\n\n";

    bool running = true;

    // 拦截全局事件，处理键盘输入
    wm.add_global_event_listener([&](window_id source, const ui_event& e) -> bool {
        if (e.type == ui_event_type::key_down) {
            if (auto* kd = e.key()) {
                if (kd->key_code == static_cast<int>(ui_key_code::escape)) {
                    running = false;
                    return true;
                }

                // 导航界面跳转
                if (g_show_nav_screen) {
                    int jump_to = -1;
                    if (kd->key_code == static_cast<int>(ui_key_code::num1)) jump_to = 0;   // 阶段 A+B
                    if (kd->key_code == static_cast<int>(ui_key_code::num2)) jump_to = 10;  // 阶段 C
                    if (kd->key_code == static_cast<int>(ui_key_code::num3)) jump_to = 16;  // 阶段 D
                    if (kd->key_code == static_cast<int>(ui_key_code::num4)) jump_to = 19;  // 阶段 E
                    if (kd->key_code == static_cast<int>(ui_key_code::num5)) jump_to = 22;  // 阶段 F
                    if (kd->key_code == static_cast<int>(ui_key_code::num6)) jump_to = 26;  // Sidebar
                    if (kd->key_code == static_cast<int>(ui_key_code::num7)) jump_to = 28;  // TreeView
                    if (kd->key_code == static_cast<int>(ui_key_code::num0)) jump_to = 0;   // 从头开始

                    if (jump_to >= 0) {
                        g_current_test = jump_to;
                        g_show_nav_screen = false;
                        update_scene_controls();
                        std::cout << "  跳转到测试 " << (jump_to + 1) << "\n";
                        return true;
                    }
                }

                // 测试界面：P/F/N 按键
                if (!g_show_nav_screen) {
                    if (kd->key_code == static_cast<int>(ui_key_code::p)) {
                        if (g_current_test < (int)g_tests.size()) {
                            g_results[g_current_test].passed = true;
                            std::cout << "  [" << (g_current_test+1) << "] " << g_tests[g_current_test].title << " - PASS\n";
                            g_current_test++;
                            update_scene_controls();
                        }
                        return true;
                    }
                    if (kd->key_code == static_cast<int>(ui_key_code::f)) {
                        if (g_current_test < (int)g_tests.size()) {
                            g_results[g_current_test].passed = false;
                            std::cout << "  [" << (g_current_test+1) << "] " << g_tests[g_current_test].title << " - FAIL\n";
                            g_current_test++;
                            update_scene_controls();
                        }
                        return true;
                    }
                    if (kd->key_code == static_cast<int>(ui_key_code::n)) {
                        // 跳过当前测试
                        if (g_current_test < (int)g_tests.size()) {
                            g_results[g_current_test].passed = false;
                            std::cout << "  [" << (g_current_test+1) << "] " << g_tests[g_current_test].title << " - SKIP\n";
                            g_current_test++;
                            update_scene_controls();
                        }
                        return true;
                    }
                    // 阶段 C: Space 暂停/恢复
                    if (kd->key_code == static_cast<int>(ui_key_code::space) && g_current_test >= 10 && g_current_test < 16) {
                        g_anim_paused = !g_anim_paused;
                        if (g_pause_tween) {
                            if (g_anim_paused) g_pause_tween->pause();
                            else g_pause_tween->resume();
                        }
                        std::cout << "  动画: " << (g_anim_paused ? "暂停" : "恢复") << "\n";
                        return true;
                    }
                }
            }
        }
        // 阶段 F 测试 22: 按钮点击动画
        if (e.type == ui_event_type::mouse_button_down && g_current_test == 22) {
            if (auto* m = e.mouse()) {
                if (m->button == 1) {
                    // 按下缩放
                    g_button_scale = 0.95f;
                    return true;
                }
            }
        }
        if (e.type == ui_event_type::mouse_button_up && g_current_test == 22) {
            if (auto* m = e.mouse()) {
                if (m->button == 1) {
                    // 松开弹回
                    g_button_scale = 1.0f;
                    return true;
                }
            }
        }
        return false;
    });

    std::cout << "进入主循环..." << std::endl;

    while (running) {
        wm.process_events();
        if (wm.window_count() == 0) break;

        // 更新动画管理器
        if (!g_show_nav_screen && g_current_test >= 10) {
            g_anim_mgr.update(0.016f);
        }

        wm.update(0.016f);

        // 手动渲染管线：在 scene.render() 之后、end_frame() 之前插入动画绘制
        auto* adapter = ctx.adapter();
        if (adapter && adapter->get_ui_context()) {
            auto* renderer = adapter->get_ui_context()->get_renderer();
            adapter->begin_frame();
            ctx.get_scene().render(renderer);
            if (!g_show_nav_screen && renderer) {
                render_phase_animations(renderer);
            }
            adapter->end_frame();
            adapter->render_ui();
        } else {
            wm.render_all();
        }

        SDL_Delay(16);
    }

    std::cout << "\n================================\n";
    std::cout << "验收测试结果:\n";
    int pass_count = 0;
    int fail_count = 0;
    int skip_count = 0;
    for (size_t i = 0; i < g_results.size(); i++) {
        std::cout << "  " << (g_results[i].passed ? "[PASS]" : "[FAIL]") << " " << g_results[i].name << "\n";
        if (g_results[i].passed) pass_count++;
        else fail_count++;
    }
    std::cout << "\n通过: " << pass_count << " / " << g_results.size() << "\n";
    std::cout << "失败: " << fail_count << "\n";

    return 0;
}
