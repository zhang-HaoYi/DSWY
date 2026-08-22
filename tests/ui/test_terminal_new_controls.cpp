// tests/ui/test_terminal_new_controls.cpp
#include "UI/Terminal/control/control.h"
#include <cassert>
#include <iostream>

using namespace ui::terminal;

void test_container() {
    std::cout << "Testing terminal_container..." << std::endl;
    terminal_container container;
    container.set_bounds({0, 0, 80, 24});
    container.set_visible(true);
    container.set_enabled(true);
    container.set_content_height(100);
    container.scroll_down(10);
    assert(container.scroll_offset() == 10);
    container.scroll_up(5);
    assert(container.scroll_offset() == 5);
    container.scroll_to_top();
    assert(container.scroll_offset() == 0);
    std::cout << "  [PASS] terminal_container" << std::endl;
}

void test_split_panel() {
    std::cout << "Testing terminal_split_panel..." << std::endl;
    terminal_split_panel panel;
    panel.set_bounds({0, 0, 80, 24});
    panel.set_direction(terminal_split_panel::split_direction::vertical);
    panel.set_split_ratio(0.3f);
    assert(panel.split_ratio() == 0.3f);
    panel.set_split_ratio(0.5f);
    assert(panel.split_ratio() == 0.5f);
    std::cout << "  [PASS] terminal_split_panel" << std::endl;
}

void test_scroll_view() {
    std::cout << "Testing terminal_scroll_view..." << std::endl;
    terminal_scroll_view scroll;
    scroll.set_bounds({0, 0, 80, 24});
    scroll.set_content_height(100);
    scroll.scroll_down(10);
    assert(scroll.scroll_y() == 10);
    scroll.scroll_to_top();
    assert(scroll.scroll_y() == 0);
    std::cout << "  [PASS] terminal_scroll_view" << std::endl;
}

void test_popup_menu() {
    std::cout << "Testing terminal_popup_menu..." << std::endl;
    terminal_popup_menu menu;
    menu.add_item("Open", [](){});
    menu.add_separator();
    menu.add_item("Save", [](){}, "Ctrl+S");
    assert(menu.item_count() == 3);
    assert(!menu.is_showing());
    menu.show(10, 10);
    assert(menu.is_showing());
    menu.hide();
    assert(!menu.is_showing());
    std::cout << "  [PASS] terminal_popup_menu" << std::endl;
}

void test_text_editor() {
    std::cout << "Testing terminal_text_editor..." << std::endl;
    terminal_text_editor editor;
    editor.set_bounds({0, 0, 80, 24});
    editor.set_text("Hello\nWorld");
    assert(editor.lines().size() == 2);
    assert(editor.lines()[0] == "Hello");
    editor.set_highlight_language(highlight_language::cpp);
    std::cout << "  [PASS] terminal_text_editor" << std::endl;
}

void test_code_renderer() {
    std::cout << "Testing terminal_code_renderer..." << std::endl;
    terminal_code_renderer renderer;
    renderer.set_bounds({0, 0, 80, 24});
    renderer.set_code("#include <iostream>\nint main() {}", code_language::cpp);
    assert(renderer.language() == code_language::cpp);
    std::cout << "  [PASS] terminal_code_renderer" << std::endl;
}

void test_markdown_renderer() {
    std::cout << "Testing terminal_markdown_renderer..." << std::endl;
    terminal_markdown_renderer renderer;
    renderer.set_bounds({0, 0, 80, 24});
    renderer.set_markdown("# Title\n\n**Bold** text");
    assert(!renderer.markdown().empty());
    std::cout << "  [PASS] terminal_markdown_renderer" << std::endl;
}

void test_console_output() {
    std::cout << "Testing terminal_console_output..." << std::endl;
    terminal_console_output console;
    console.set_bounds({0, 0, 80, 24});
    console.append("Info message", log_level::info);
    console.append("Error message", log_level::error);
    console.clear();
    std::cout << "  [PASS] terminal_console_output" << std::endl;
}

void test_i18n_label() {
    std::cout << "Testing terminal_i18n_label..." << std::endl;
    terminal_i18n_label label;
    label.set_bounds({0, 0, 20, 3});
    label.set_text("Direct text");
    assert(label.get_text() == "Direct text");
    std::cout << "  [PASS] terminal_i18n_label" << std::endl;
}

int main() {
    std::cout << "=== Terminal UI New Controls Tests ===" << std::endl;
    test_container();
    test_split_panel();
    test_scroll_view();
    test_popup_menu();
    test_text_editor();
    test_code_renderer();
    test_markdown_renderer();
    test_console_output();
    test_i18n_label();
    std::cout << "\n=== All tests passed! ===" << std::endl;
    return 0;
}
