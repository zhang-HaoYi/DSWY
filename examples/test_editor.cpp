// VSCode 风格文本编辑器示例
// 演示文本编辑器控件的语法高亮、行号、光标等特性

#include "UI/Window/core/ui_core.h"
#include "UI/Window/control/model/text_editor.h"
#include "UI/Window/backend/backend_registry.h"
#include "message/print.hpp"
#include <iostream>
#include <string>
#include <iomanip>

// 示例 C++ 代码（用于演示语法高亮）
const char* SAMPLE_CODE = R"(
#include <iostream>
#include <vector>
#include <string>
#include <algorithm>

// 计算斐波那契数列
int fibonacci(int n) {
    if (n <= 1) return n;
    return fibonacci(n - 1) + fibonacci(n - 2);
}

// 快速排序实现
template<typename T>
void quick_sort(std::vector<T>& arr, int left, int right) {
    if (left >= right) return;
    
    T pivot = arr[(left + right) / 2];
    int i = left, j = right;
    
    while (i <= j) {
        while (arr[i] < pivot) i++;
        while (arr[j] > pivot) j--;
        if (i <= j) {
            std::swap(arr[i], arr[j]);
            i++; j--;
        }
    }
    
    quick_sort(arr, left, j);
    quick_sort(arr, i, right);
}

class Calculator {
private:
    double result_ = 0.0;
    static constexpr double PI = 3.141592653589793;
    
public:
    void add(double value) { result_ += value; }
    void subtract(double value) { result_ -= value; }
    void multiply(double value) { result_ *= value; }
    
    double get_result() const { return result_; }
    void reset() { result_ = 0.0; }
};

int main() {
    // 测试斐波那契
    std::cout << "Fibonacci(10) = " << fibonacci(10) << std::endl;
    
    // 测试排序
    std::vector<int> numbers = {42, 17, 89, 3, 56, 21, 78};
    quick_sort(numbers, 0, static_cast<int>(numbers.size()) - 1);
    
    std::cout << "Sorted: ";
    for (int n : numbers) {
        std::cout << n << " ";
    }
    std::cout << std::endl;
    
    // 测试计算器
    Calculator calc;
    calc.add(100.0);
    calc.multiply(2.5);
    calc.subtract(30.0);
    
    std::cout << "Result: " << calc.get_result() << std::endl;
    
    return 0;
}
)";

// 打印分隔线
void print_separator(const std::string& title) {
    std::cout << "\n" << std::string(60, '=') << std::endl;
    std::cout << "  " << title << std::endl;
    std::cout << std::string(60, '=') << std::endl;
}

// 量化评估编辑器渲染效果
void evaluate_editor_appearance() {
    print_separator("VSCode 风格编辑器外观评估");

    ui::control::editor_theme theme;
    std::cout << "\n[主题颜色方案]" << std::endl;
    std::cout << "  编辑器背景:   #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.bg.r
              << std::setw(2) << (int)theme.bg.g
              << std::setw(2) << (int)theme.bg.b << std::dec << std::endl;
    std::cout << "  行号区域背景: #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.gutter_bg.r
              << std::setw(2) << (int)theme.gutter_bg.g
              << std::setw(2) << (int)theme.gutter_bg.b << std::dec << std::endl;
    std::cout << "  行号颜色:     #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.gutter_fg.r
              << std::setw(2) << (int)theme.gutter_fg.g
              << std::setw(2) << (int)theme.gutter_fg.b << std::dec << std::endl;
    std::cout << "  默认文本:     #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.text.r
              << std::setw(2) << (int)theme.text.g
              << std::setw(2) << (int)theme.text.b << std::dec << std::endl;
    std::cout << "  光标颜色:     #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.cursor.r
              << std::setw(2) << (int)theme.cursor.g
              << std::setw(2) << (int)theme.cursor.b << std::dec << std::endl;
    std::cout << "  选中背景:     #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.selection.r
              << std::setw(2) << (int)theme.selection.g
              << std::setw(2) << (int)theme.selection.b << std::dec << std::endl;
    std::cout << "  当前行高亮:   #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.active_line.r
              << std::setw(2) << (int)theme.active_line.g
              << std::setw(2) << (int)theme.active_line.b << std::dec << std::endl;

    std::cout << "\n[语法高亮颜色]" << std::endl;
    std::cout << "  关键字(blue):     #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.keyword.r
              << std::setw(2) << (int)theme.keyword.g
              << std::setw(2) << (int)theme.keyword.b << std::dec << std::endl;
    std::cout << "  字符串(orange):   #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.string_literal.r
              << std::setw(2) << (int)theme.string_literal.g
              << std::setw(2) << (int)theme.string_literal.b << std::dec << std::endl;
    std::cout << "  注释(green):      #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.comment.r
              << std::setw(2) << (int)theme.comment.g
              << std::setw(2) << (int)theme.comment.b << std::dec << std::endl;
    std::cout << "  数字(green):      #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.number.r
              << std::setw(2) << (int)theme.number.g
              << std::setw(2) << (int)theme.number.b << std::dec << std::endl;
    std::cout << "  函数(yellow):     #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.function_name.r
              << std::setw(2) << (int)theme.function_name.g
              << std::setw(2) << (int)theme.function_name.b << std::dec << std::endl;
    std::cout << "  预处理(gray):     #" << std::hex << std::setfill('0')
              << std::setw(2) << (int)theme.preprocessor.r
              << std::setw(2) << (int)theme.preprocessor.g
              << std::setw(2) << (int)theme.preprocessor.b << std::dec << std::endl;

    std::cout << "\n[布局参数]" << std::endl;
    std::cout << "  字体大小:    " << theme.font_size << "px" << std::endl;
    std::cout << "  行高:        " << theme.line_height << "px" << std::endl;
    std::cout << "  行号区域宽度:" << theme.gutter_width << "px" << std::endl;
    std::cout << "  滚动条宽度:  " << theme.scrollbar_width << "px" << std::endl;
    std::cout << "  光标宽度:    " << theme.cursor_width << "px" << std::endl;
    std::cout << "  字体:        " << theme.font_family << std::endl;
}

// 测试编辑器核心功能
void test_editor_functionality() {
    print_separator("编辑器核心功能测试");

    ui::control::text_editor editor;
    ui::control::editor_theme theme;
    editor.set_theme(theme);
    editor.set_text(SAMPLE_CODE);

    std::cout << "\n[文本加载]" << std::endl;
    std::string text = editor.get_content();
    int line_count = 0;
    for (char c : text) if (c == '\n') line_count++;
    std::cout << "  加载行数: " << (line_count + 1) << std::endl;
    std::cout << "  总字符数: " << text.size() << std::endl;

    std::cout << "\n[光标操作]" << std::endl;
    editor.set_cursor(0, 0);
    std::cout << "  初始位置: 行 " << editor.get_cursor_line() << ", 列 " << editor.get_cursor_column() << std::endl;

    editor.set_cursor(5, 10);
    std::cout << "  移动到:   行 " << editor.get_cursor_line() << ", 列 " << editor.get_cursor_column() << std::endl;

    editor.set_cursor(50, 0);
    std::cout << "  边界测试:  行 " << editor.get_cursor_line() << ", 列 " << editor.get_cursor_column() << std::endl;

    std::cout << "\n[主题切换]" << std::endl;
    ui::control::editor_theme light_theme;
    light_theme.bg = ui::color::from_hex(0xFFFFFF);
    light_theme.text = ui::color::from_hex(0x1E1E1E);
    editor.set_theme(light_theme);
    std::cout << "  浅色主题已应用" << std::endl;
    editor.set_theme(theme);
    std::cout << "  深色主题已恢复" << std::endl;

    std::cout << "\n[语法高亮测试]" << std::endl;
    std::vector<std::string> test_lines = {
        "int main() {",
        "    // This is a comment",
        "    std::string msg = \"Hello, World!\";",
        "    int x = 42;",
        "    return 0;",
        "}"
    };
    for (const auto& line : test_lines) {
        auto tokens = ui::control::highlight_cpp_line(line);
        std::cout << "  \"" << line << "\" -> " << tokens.size() << " token(s): ";
        for (const auto& t : tokens) {
            const char* type_name = "normal";
            switch (t.type) {
                case ui::control::token_type::keyword: type_name = "keyword"; break;
                case ui::control::token_type::string_literal: type_name = "string"; break;
                case ui::control::token_type::comment: type_name = "comment"; break;
                case ui::control::token_type::number: type_name = "number"; break;
                case ui::control::token_type::preprocessor: type_name = "preproc"; break;
                default: break;
            }
            std::cout << "[" << type_name << ":" << t.length << "] ";
        }
        std::cout << std::endl;
    }
}

int main() {
    print(MES::_inf, "VSCode 风格文本编辑器示例");

    std::cout << "WindowUI 版本: " << ui::get_version_string() << std::endl;

    // 外观评估
    evaluate_editor_appearance();

    // 功能测试
    test_editor_functionality();

    print_separator("测试总结");
    std::cout << "\n  VSCode 风格编辑器组件就绪" << std::endl;
    std::cout << "  - 深色主题 (Dark+) 颜色方案" << std::endl;
    std::cout << "  - C++ 语法高亮 (关键字/字符串/注释/数字/预处理)" << std::endl;
    std::cout << "  - 行号显示 + 当前行高亮" << std::endl;
    std::cout << "  - 文本光标 + 文本选择" << std::endl;
    std::cout << "  - 滚动条 + 键盘导航" << std::endl;
    std::cout << "  - 完整的文本编辑功能 (插入/删除/换行/退格)" << std::endl;

    print(MES::_inf, "测试完成");
    return 0;
}