# Terminal UI 组件库

一个以画布为核心的终端UI库，提供双缓冲渲染、丰富的颜色系统、多种UI组件和交互式控件。支持完整的中文文本处理和国际化功能。

## 特点

- **画布核心**: 以 `canvas` 为核心的渲染架构，支持双缓冲机制，避免闪烁
- **颜色系统**: 支持16色、256色、RGB真彩色，提供丰富的预定义颜色
- **绘图原语**: 点、线、矩形、圆形、边框等基本图形绘制
- **UI组件**: 按钮、复选框、单选按钮、进度条、表格、阴影等
- **交互式控件**: 交互式菜单、文本输入框（支持密码模式）
- **中文支持**: 完整的中文文本显示支持，中英文混合排版适配，自动宽度计算
- **边界限制**: 所有视觉组件支持边界限制，防止内容溢出
- **文本渲染**: 支持多种对齐方式和样式，自动换行
- **国际化**: 支持多语言翻译，通过配置文件实现界面本地化
- **Header-only**: 无需编译，直接包含头文件即可使用
- **不支持鼠标输入**: 仅支持键盘交互

## 文件结构

```
UI/Terminal/
├── types.h                      # 基础类型定义（点、矩形、颜色枚举、文本宽度计算）
├── color.h                      # 颜色系统（terminal_color、style_escape）
├── canvas.h                     # 画布核心实现（双缓冲、绘制操作、边界限制）
├── primitives.h                 # 图形绘制原语（高级绘图功能、中文支持）
├── i18n.h                       # 国际化支持（多语言翻译）
├── terminal_ui.h                # 标准入口（初始化、工具函数、便捷接口）
└── control/                     # 交互式控件目录
    ├── control.h                # 控件聚合头文件
    ├── interactive_menu.h       # 交互式菜单控件（方向键导航、Enter选择）
    └── text_input.h             # 文本输入框控件（支持密码模式、光标闪烁）
```

## 快速开始

### 基本使用

```cpp
#include "UI/Terminal/terminal_ui.h"

using namespace ui::terminal;

int main() {
    // 初始化终端UI库
    initialize();

    // 创建画布
    canvas cvs(80, 24);

    // 绘制边框
    cvs.draw_border(0, 0, 80, 24, border_style::rounded, colors::cyan);

    // 绘制标题
    cvs.draw_text(30, 2, "Hello, Terminal UI!", colors::green, 
                  colors::default_color, cell_flags::bold);

    // 绘制进度条
    primitives::draw_progress_bar(cvs, rect{10, 10, 60, 2}, 0.75f,
                                  colors::green, colors::green,
                                  colors::bright_black, colors::bright_black);

    // 渲染到终端
    cvs.render();

    // 关闭
    shutdown();
    return 0;
}
```

### 颜色使用

```cpp
// 使用预定义颜色
cvs.draw_text(0, 0, "Red text", colors::red);
cvs.draw_text(0, 1, "Green text", colors::green);

// 使用256色
auto color256 = terminal_color::from_256(196);  // 红色
cvs.draw_text(0, 2, "256 color", color256);

// 使用RGB真彩色
auto rgb = terminal_color::from_rgb(255, 128, 0);  // 橙色
cvs.draw_text(0, 3, "RGB color", rgb);

// 使用十六进制
auto hex_color = terminal_color::from_hex(0xFF6600);
cvs.draw_text(0, 4, "Hex color", hex_color);
```

### 文本样式

```cpp
// 粗体
cvs.draw_text(0, 0, "Bold", colors::white, colors::default_color, cell_flags::bold);

// 斜体
cvs.draw_text(0, 1, "Italic", colors::white, colors::default_color, cell_flags::italic);

// 下划线
cvs.draw_text(0, 2, "Underline", colors::white, colors::default_color, cell_flags::underline);

// 组合样式
cvs.draw_text(0, 3, "Bold+Underline", colors::white, colors::default_color, 
              cell_flags::bold | cell_flags::underline);
```

### 中文文本支持

```cpp
// 纯中文文本
cvs.draw_text(0, 0, "你好，世界！", colors::green);

// 中英文混合
cvs.draw_text(0, 1, "Hello 世界！This is 测试。", colors::white);

// 文本对齐（正确处理中文宽度）
primitives::draw_aligned_text(cvs, rect{0, 2, 40, 1}, "居中对齐Center", 
                             horizontal_align::center, vertical_align::top, colors::yellow);

// 多行文本自动换行
std::string multiline = "这是第一行。\n第二行包含English和中文混合。\n第三行测试自动换行。";
primitives::draw_multiline_text(cvs, rect{0, 4, 30, 5}, multiline, colors::white);

// 边界限制（自动截断）
cvs.draw_text_in_rect(rect{0, 10, 20, 1}, "这是一段很长的中文文本会被截断", colors::cyan);
```

### 边界限制功能

```cpp
// 在指定宽度内绘制文本（自动截断）
cvs.draw_text_bounded(0, 0, 20, "这是一段很长的文本会被截断到20个字符宽度", colors::white);

// 在矩形区域内绘制文本
cvs.draw_text_in_rect(rect{0, 1, 30, 1}, "文本会被限制在矩形区域内", colors::green);

// 带边界限制的矩形绘制
cvs.draw_rect_bounded(rect{0, 0, 50, 20}, 5, 5, 30, 10, U'█', colors::blue, colors::default_color);

// 带边界限制的线条绘制
cvs.draw_line_bounded(rect{0, 0, 50, 20}, 0, 0, 60, 15, U'─', colors::red);
```

### 边框样式

```cpp
cvs.draw_border(0, 0, 20, 10, border_style::single);      // 单线
cvs.draw_border(25, 0, 20, 10, border_style::double_line); // 双线
cvs.draw_border(50, 0, 20, 10, border_style::rounded);     // 圆角
cvs.draw_border(75, 0, 20, 10, border_style::thick);       // 粗线
cvs.draw_border(100, 0, 20, 10, border_style::ascii);      // ASCII
```

### UI组件

```cpp
// 按钮
primitives::draw_button(cvs, rect{0, 0, 12, 3}, "Click Me", colors::white, colors::blue);

// 复选框
primitives::draw_checkbox(cvs, 0, 5, true, false, colors::green);

// 单选按钮
primitives::draw_radio(cvs, 0, 7, true, false, colors::cyan);

// 进度条
primitives::draw_progress_bar(cvs, rect{0, 10, 30, 1}, 0.6f,
                              colors::green, colors::green,
                              colors::bright_black, colors::bright_black);

// 带文本的进度条
primitives::draw_progress_bar_with_text(cvs, rect{0, 12, 30, 1}, 0.85f, "85%",
                                        colors::white, colors::blue,
                                        colors::white, colors::bright_black);
```

### 高级功能

```cpp
// 绘制圆形
primitives::draw_circle(cvs, 20, 10, 5, U'●', colors::red, 
                        colors::default_color, fill_mode::filled);

// 绘制表格
std::vector<int> col_widths = {10, 15, 10};
primitives::draw_table(cvs, point{0, 0}, col_widths, 5, colors::cyan);

// 绘制带标题的边框
primitives::draw_titled_border(cvs, rect{0, 0, 40, 10}, "Window Title",
                               border_style::rounded, colors::cyan);

// 绘制阴影效果
primitives::draw_shadow(cvs, rect{5, 5, 30, 10}, 2, colors::black);

// 绘制消息框
utils::draw_message_box(cvs, rect{10, 5, 40, 10}, "Title", 
                        "Message content\nMultiple lines supported",
                        colors::yellow, colors::default_color, colors::white, colors::cyan);

// 绘制菜单
std::vector<std::string> items = {"Option 1", "Option 2", "Option 3"};
utils::draw_menu(cvs, point{5, 3}, items, 0, colors::black, colors::cyan, colors::white);

// 绘制状态栏
utils::draw_status_bar(cvs, 20, 80, "Ready", colors::white, colors::blue);
```

### 交互式控件

```cpp
#include "UI/Terminal/control/control.h"

// 交互式菜单
ui::interactive_menu menu;
menu.set_title("主菜单");
menu.set_subtitle("请选择一个选项");
menu.add_item(ui::menu_item(1, "选项 1", "这是第一个选项"));
menu.add_item(ui::menu_item(2, "选项 2", "这是第二个选项"));
menu.add_item(ui::menu_item(3, "选项 3", "这是第三个选项"));

auto result = menu.run();
if (result.action == ui::menu_action::selected) {
    // 处理选择
}

// 文本输入框
ui::terminal::text_input_config config;
config.initial_value = "默认文本";
config.max_length = 50;
config.placeholder = "请输入文本...";
config.show_border = true;
config.border = ui::terminal::border_style::rounded;

ui::terminal::text_input input(ui::terminal::rect{10, 5, 40, 3}, config);
auto input_result = input.run(10, 5);
if (input_result.confirmed) {
    // 处理输入的文本
}

// 密码输入框
std::string password = ui::terminal::input_password("请输入密码：");

// 简单文本输入
std::string name = ui::terminal::input_text("请输入姓名：", "张三");
```

## API 参考

### canvas 类

| 方法 | 说明 |
|------|------|
| `canvas(width, height)` | 创建指定尺寸的画布 |
| `resize(width, height)` | 调整画布尺寸 |
| `clear()` | 清空画布 |
| `clear(bg_color)` | 使用指定背景色清空 |
| `render()` | 渲染到终端 |
| `render_at(x, y)` | 在指定位置渲染 |
| `draw_text(x, y, text, fg, bg, flags)` | 绘制文本（支持中文） |
| `draw_text_bounded(x, y, max_width, text, ...)` | 带宽度限制的文本绘制 |
| `draw_text_in_rect(area, text, ...)` | 在矩形区域内绘制文本 |
| `draw_point(x, y, ch, fg, bg)` | 绘制点 |
| `draw_line(x1, y1, x2, y2, ch, fg, bg)` | 绘制线 |
| `draw_line_bounded(bounds, x1, y1, x2, y2, ...)` | 带边界限制的线条绘制 |
| `draw_rect(x, y, w, h, ch, fg, bg, mode)` | 绘制矩形 |
| `draw_rect_bounded(bounds, x, y, w, h, ...)` | 带边界限制的矩形绘制 |
| `draw_border(x, y, w, h, style, fg, bg)` | 绘制边框 |
| `set_cell(x, y, cell)` | 设置单元格 |
| `get_cell(x, y)` | 获取单元格 |

### interactive_menu 类

| 方法 | 说明 |
|------|------|
| `set_title(title)` | 设置菜单标题 |
| `set_subtitle(subtitle)` | 设置菜单副标题 |
| `set_footer(footer)` | 设置菜单底部提示 |
| `add_item(item)` | 添加菜单项 |
| `clear_items()` | 清空所有菜单项 |
| `set_selected_index(index)` | 设置默认选中项 |
| `run()` | 运行菜单（阻塞式） |

### text_input 类

| 方法 | 说明 |
|------|------|
| `text_input(area, config)` | 构造函数，指定区域和配置 |
| `set_text(text)` | 设置文本内容 |
| `get_text()` | 获取文本内容 |
| `clear()` | 清空文本 |
| `set_cursor_position(pos)` | 设置光标位置 |
| `get_cursor_position()` | 获取光标位置 |
| `render(cvs)` | 渲染到画布 |
| `handle_key(key)` | 处理按键输入 |
| `run(screen_x, screen_y)` | 运行输入循环（阻塞式） |

### text_width 命名空间

| 函数 | 说明 |
|------|------|
| `is_wide_char(char32_t c)` | 判断字符是否为CJK宽字符 |
| `char_width(char32_t c)` | 获取字符显示宽度（1或2） |
| `calculate_width(text)` | 计算字符串的显示宽度 |
| `truncate_by_width(text, max_width)` | 按显示宽度截断字符串 |

### terminal_color 类

| 静态方法 | 说明 |
|----------|------|
| `from_standard(color)` | 从16色创建 |
| `from_256(index)` | 从256色索引创建 |
| `from_rgb(r, g, b)` | 从RGB值创建 |
| `from_hex(hex)` | 从十六进制创建 |
| `default_color()` | 默认颜色 |
| `transparent()` | 透明色 |

### 预定义颜色 (colors 命名空间)

`black`, `red`, `green`, `yellow`, `blue`, `magenta`, `cyan`, `white`,
`bright_black`, `bright_red`, `bright_green`, `bright_yellow`, 
`bright_blue`, `bright_magenta`, `bright_cyan`, `bright_white`,
`orange`, `pink`, `purple`, `brown`, `lime`, `aqua`, `navy`, `teal`,
`maroon`, `olive`, `silver`, `fuchsia`

### 边框样式 (border_style 枚举)

- `single` - 单线边框
- `double_line` - 双线边框
- `rounded` - 圆角边框
- `thick` - 粗线边框
- `ascii` - ASCII字符边框

### 单元格标志 (cell_flags 枚举)

- `bold` - 粗体
- `dim` - 暗淡
- `italic` - 斜体
- `underline` - 下划线
- `blink` - 闪烁
- `reverse` - 反色
- `hidden` - 隐藏
- `strikethrough` - 删除线

## 跨平台兼容性

> **适配日期**：2026-05-02  
> **适配状态**：✅ 已完成

| 平台 | 状态 | 说明 |
|------|------|------|
| Windows | ✅ 已验证 | 使用 Windows Console API |
| Linux | ✅ 已适配 | 使用 termios |

**API 映射**：

| Windows API | Linux POSIX API |
|-------------|-----------------|
| `_getch()` | `read()` + termios |
| `_kbhit()` | `select()` |
| `Sleep(ms)` | `std::this_thread::sleep_for()` |
| `GetStdHandle()` | `STDIN_FILENO` |
| `SetConsoleMode()` | `tcsetattr()` |
| `GetConsoleMode()` | `tcgetattr()` |

## 依赖

- `message/print.h` - 日志输出
- `message/ASNI_Escape_code.h` - ANSI转义码
- `message/console.h` - 控制台管理
- `config/language.h` - 国际化语言配置（可选）

## 测试

运行 `mylib.exe` 并选择菜单选项 **16** 进入 Terminal UI 测试界面。

测试项目包括：
1. 基础画布功能
2. 中文文本测试
3. 边框样式
4. 颜色系统
5. 文本样式
6. 进度条
7. UI组件
8. 菜单绘制
9. 圆形绘制
10. 表格绘制
11. 阴影效果
12. 动画效果
13. 交互式菜单测试
14. 文本输入框测试
15. 密码输入框测试
16. 运行所有测试

---

**最后更新：** 2026年4月30日
