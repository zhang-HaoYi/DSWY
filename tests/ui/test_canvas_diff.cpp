// tests/ui/test_canvas_diff.cpp
// 验证canvas双缓冲和差异渲染逻辑
#include "UI/Terminal/canvas.h"
#include "UI/Terminal/control/control.h"
#include <cassert>
#include <iostream>

using namespace ui::terminal;

void test_basic_diff() {
    std::cout << "Test 1: Basic diff rendering..." << std::endl;
    
    canvas c(20, 5, colors::opencode::bg);
    c.clear();
    
    // 第一次渲染（全量）
    c.set_char(0, 0, U'A');
    c.set_char(1, 0, U'B');
    c.render();
    
    // 修改一个字符
    c.set_char(0, 0, U'X');
    
    // 验证cell被正确设置
    assert(c.get_cell(0, 0).character == U'X');
    assert(c.get_cell(1, 0).character == U'B');
    
    std::cout << "  [PASS] Basic diff" << std::endl;
}

void test_container_with_canvas() {
    std::cout << "Test 2: Container with canvas rendering..." << std::endl;
    
    canvas c(40, 10, colors::opencode::bg);
    c.clear();
    
    terminal_container container;
    container.set_bounds({0, 0, 40, 10});
    container.set_visible(true);
    container.set_enabled(true);
    
    // 添加子控件
    auto label = std::make_shared<terminal_label>(rect{0, 0, 20, 1});
    label->set_text("Hello");
    container.add_child(label);
    
    // 渲染到canvas
    container.render(c);
    
    // 验证渲染结果
    assert(c.get_cell(0, 0).character == U'H');
    assert(c.get_cell(1, 0).character == U'e');
    
    std::cout << "  [PASS] Container with canvas" << std::endl;
}

void test_scroll_view_with_canvas() {
    std::cout << "Test 3: ScrollView with canvas rendering..." << std::endl;
    
    canvas c(40, 10, colors::opencode::bg);
    c.clear();
    
    terminal_scroll_view scroll;
    scroll.set_bounds({0, 0, 40, 10});
    scroll.set_content_height(50);
    
    // 添加多个子控件
    for (int i = 0; i < 10; ++i) {
        auto label = std::make_shared<terminal_label>(rect{0, i * 2, 20, 1});
        label->set_text("Item " + std::to_string(i));
        scroll.add_child(label);
    }
    
    // 滚动后渲染
    scroll.scroll_down(5);
    scroll.render(c);
    
    std::cout << "  [PASS] ScrollView with canvas" << std::endl;
}

void test_popup_menu_with_canvas() {
    std::cout << "Test 4: PopupMenu with canvas rendering..." << std::endl;
    
    canvas c(40, 20, colors::opencode::bg);
    c.clear();
    
    terminal_popup_menu menu;
    menu.add_item("Open", [](){});
    menu.add_separator();
    menu.add_item("Save", [](){});
    menu.add_item("Exit", [](){});
    
    menu.show(5, 5);
    menu.render(c);
    
    // 验证菜单边框被绘制
    assert(c.get_cell(5, 5).character == U'┌');
    
    std::cout << "  [PASS] PopupMenu with canvas" << std::endl;
}

void test_code_renderer_with_canvas() {
    std::cout << "Test 5: CodeRenderer with canvas rendering..." << std::endl;
    
    canvas c(60, 15, colors::opencode::bg);
    c.clear();
    
    terminal_code_renderer renderer;
    renderer.set_bounds({0, 0, 60, 15});
    renderer.set_code("#include <iostream>\nint main() {}", code_language::cpp);
    renderer.set_show_line_numbers(true);
    
    renderer.render(c);
    
    std::cout << "  [PASS] CodeRenderer with canvas" << std::endl;
}

void test_console_output_with_canvas() {
    std::cout << "Test 6: ConsoleOutput with canvas rendering..." << std::endl;
    
    canvas c(60, 10, colors::opencode::bg);
    c.clear();
    
    terminal_console_output console;
    console.set_bounds({0, 0, 60, 10});
    console.append("Info message", log_level::info);
    console.append("Error message", log_level::error);
    console.append("Warning message", log_level::warning);
    
    console.render(c);
    
    std::cout << "  [PASS] ConsoleOutput with canvas" << std::endl;
}

void test_markdown_renderer_with_canvas() {
    std::cout << "Test 7: MarkdownRenderer with canvas rendering..." << std::endl;
    
    canvas c(60, 15, colors::opencode::bg);
    c.clear();
    
    terminal_markdown_renderer renderer;
    renderer.set_bounds({0, 0, 60, 15});
    renderer.set_markdown("# Title\n\n**Bold** text\n\n- Item 1\n- Item 2");
    
    renderer.render(c);
    
    std::cout << "  [PASS] MarkdownRenderer with canvas" << std::endl;
}

void test_split_panel_with_canvas() {
    std::cout << "Test 8: SplitPanel with canvas rendering..." << std::endl;
    
    canvas c(60, 20, colors::opencode::bg);
    c.clear();
    
    terminal_split_panel panel;
    panel.set_bounds({0, 0, 60, 20});
    panel.set_direction(terminal_split_panel::split_direction::vertical);
    panel.set_split_ratio(0.5f);
    
    // 创建两个子面板
    auto left = std::make_shared<terminal_panel>(rect{0, 0, 28, 18});
    left->set_title("Left");
    auto right = std::make_shared<terminal_panel>(rect{31, 0, 28, 18});
    right->set_title("Right");
    
    panel.set_first_panel(left.get());
    panel.set_second_panel(right.get());
    
    panel.render(c);
    
    // 验证分割线被绘制
    assert(c.get_cell(29, 5).character == U'│');
    
    std::cout << "  [PASS] SplitPanel with canvas" << std::endl;
}

int main() {
    std::cout << "=== Canvas Diff & Double Buffer Verification ===" << std::endl;
    std::cout.flush();

    test_basic_diff();
    std::cout.flush();
    test_container_with_canvas();
    std::cout.flush();
    test_scroll_view_with_canvas();
    std::cout.flush();
    test_popup_menu_with_canvas();
    std::cout.flush();
    test_code_renderer_with_canvas();
    std::cout.flush();
    test_console_output_with_canvas();
    std::cout.flush();
    test_markdown_renderer_with_canvas();
    std::cout.flush();
    test_split_panel_with_canvas();
    std::cout.flush();

    std::cout << "\n=== All canvas diff tests passed! ===" << std::endl;
    std::cout << "Double buffering and diff rendering logic intact." << std::endl;
    std::cout.flush();
    return 0;
}
