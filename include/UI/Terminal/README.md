# Terminal UI 模块

基于画布的终端用户界面库，提供双缓冲渲染、丰富的颜色支持和交互控件。

## 模块概述

Terminal UI 模块是一个轻量级的终端界面库，以画布（Canvas）为核心设计，支持：

- **双缓冲渲染**：消除闪烁，流畅显示
- **多颜色模式**：16色、256色、RGB真彩色
- **中英文支持**：自动处理 CJK 字符宽度
- **国际化**：集成语言通配功能
- **跨平台**：Windows / Linux / macOS
- **交互控件**：交互式菜单、文本输入框

> 注意：本库不支持鼠标输入功能。

## 版本信息

- **版本**: 1.0.0
- **更新日期**: 2026-06

## 文件结构

```
Terminal/
├── control/                 # 交互控件
│   ├── control.h           # 控件聚合头文件
│   ├── interactive_menu.h  # 交互式菜单
│   └── text_input.h        # 文本输入框
├── canvas.h                # 画布核心
├── color.h                 # 颜色系统
├── i18n.h                  # 国际化支持
├── primitives.h            # 图形绘制原语
├── terminal_ui.h           # 主入口
└── types.h                 # 基础类型定义
```

## 快速开始

### 基础初始化

```cpp
#include "UI/Terminal/terminal_ui.h"

int main() {
    // 初始化终端 UI 库
    ui::terminal::terminal_config config;
    config.enable_utf8 = true;
    config.enable_ansi_colors = true;
    config.clear_screen_on_init = true;
    
    ui::terminal::initialize(config);
    
    // ... 你的代码 ...
    
    ui::terminal::shutdown();
    return 0;
}
```

### 创建画布并绘制

```cpp
#include "UI/Terminal/terminal_ui.h"

using namespace ui::terminal;

void draw_example() {
    // 创建全屏画布
    canvas cvs = create_full_screen_canvas();
    cvs.clear();
    
    // 绘制边框
    cvs.draw_border(cvs.bounds(), border_style::rounded, colors::cyan);
    
    // 绘制标题
    rect title_area{2, 0, cvs.width() - 4, 1};
    primitives::draw_aligned_text(cvs, title_area, "欢迎使用终端 UI",
                                  horizontal_align::center, vertical_align::top,
                                  colors::cyan, colors::default_color,
                                  cell_flags::bold);
    
    // 绘制文本
    cvs.draw_text(5, 5, "Hello, 世界!", colors::green);
    
    // 绘制进度条
    rect progress_area{5, 10, 30, 1};
    primitives::draw_progress_bar(cvs, progress_area, 0.75f,
                                  colors::cyan, colors::default_color,
                                  colors::bright_black, colors::default_color);
    
    // 渲染到终端
    cvs.render();
}
```

### 使用交互菜单

```cpp
#include "UI/Terminal/control/control.h"

int main() {
    ui::interactive_menu menu;
    
    menu.set_title("主菜单");
    menu.set_subtitle("请选择操作");
    
    menu.add_item({1, "新建文件", "创建一个新文件"});
    menu.add_item({2, "打开文件", "打开现有文件"});
    menu.add_item({3, "设置", "配置程序选项"});
    menu.add_item({4, "退出", "退出程序"});
    
    auto result = menu.run();
    
    if (result.action == ui::menu_action::selected) {
        switch (result.selected_id) {
            case 1: /* 新建文件 */ break;
            case 2: /* 打开文件 */ break;
            case 3: /* 设置 */ break;
            case 4: /* 退出 */ break;
        }
    }
    
    return 0;
}
```

### 使用文本输入

```cpp
#include "UI/Terminal/control/control.h"

using namespace ui::terminal;

void input_example() {
    // 简单文本输入
    std::string name = input_text("请输入用户名:", "默认值");
    
    // 密码输入
    std::string password = input_password("请输入密码:");
    
    // 自定义输入框
    rect input_area{10, 5, 40, 3};
    text_input_config config;
    config.placeholder = "在此输入...";
    config.max_length = 100;
    config.border = border_style::rounded;
    config.border_fg = colors::cyan;
    
    text_input input(input_area, config);
    auto result = input.run(10, 5);
    
    if (result.confirmed) {
        std::cout << "输入内容: " << result.text << std::endl;
    }
}
```

## 核心组件说明

### terminal_ui.h - 终端UI库标准入口

提供统一的终端UI库入口点，包含初始化、工具函数和便捷接口。

**核心类：`terminal_ui_manager`**

| 方法 | 说明 |
|------|------|
| `initialize(config)` | 初始化终端UI库 |
| `shutdown()` | 关闭终端UI库 |
| `clear_screen()` | 清屏 |
| `hide_cursor()` / `show_cursor()` | 隐藏/显示光标 |
| `set_cursor_position(x, y)` | 设置光标位置 |
| `set_color(fg, bg)` | 设置颜色 |
| `print_at(x, y, text)` | 在指定位置打印文本 |
| `create_canvas(width, height)` | 创建画布 |
| `create_full_screen_canvas()` | 创建全屏画布 |

**配置结构：`terminal_config`**

```cpp
struct terminal_config {
    bool enable_utf8 = true;                    // 启用 UTF-8
    bool enable_ansi_colors = true;             // 启用 ANSI 颜色
    bool hide_cursor_during_render = true;      // 渲染时隐藏光标
    bool clear_screen_on_init = false;          // 初始化时清屏
    terminal_color default_background;          // 默认背景色
    terminal_color default_foreground;          // 默认前景色
};
```

### types.h - 基础类型

| 类型 | 说明 |
|------|------|
| `point` | 二维坐标点 (x, y) |
| `size` | 尺寸结构 (width, height) |
| `rect` | 矩形区域 (x, y, width, height) |
| `cell` | 画布单元格（字符 + 颜色 + 样式） |
| `cell_flags` | 单元格属性（粗体、斜体、下划线等） |
| `horizontal_align` | 水平对齐（左/中/右） |
| `vertical_align` | 垂直对齐（上/中/下） |
| `border_style` | 边框样式（单线/双线/圆角等） |
| `fill_mode` | 填充模式（轮廓/填充） |
| `direction` | 线条方向（水平/垂直） |

**文本宽度计算工具：`text_width`**

```cpp
// 判断字符是否为宽字符（CJK字符等）
bool is_wide_char(char32_t c);

// 获取字符的显示宽度（1或2）
int char_width(char32_t c);

// 计算UTF-8字符串的显示宽度
int calculate_width(std::string_view text);

// 在指定宽度内截断UTF-8字符串
std::string truncate_by_width(std::string_view text, int max_width);
```

### color.h - 颜色系统

支持多种颜色模式：16色标准色、256色索引、RGB真彩色。

**颜色类：`terminal_color`**

```cpp
// 16 色标准色
auto red = terminal_color::from_standard(color::red);

// 256 色索引
auto orange = terminal_color::from_256(215);

// RGB 真彩色
auto pink = terminal_color::from_rgb(255, 192, 203);
auto purple = terminal_color::from_hex(0x800080);

// 默认颜色
auto default_col = terminal_color::default_color();
auto transparent = terminal_color::transparent();

// 转换为 ANSI 转义序列
std::string fg_ansi = color.to_foreground_ansi();
std::string bg_ansi = color.to_background_ansi();
```

**预定义颜色（`colors` 命名空间）**

```cpp
colors::cyan          // 青色
colors::bright_black  // 亮黑（深灰）
colors::orange        // 橙色 (RGB)
colors::pink          // 粉色 (RGB)
colors::opencode::bg  // 主题背景色
colors::opencode::fg  // 主题前景色
colors::opencode::accent  // 主题强调色
```

**样式转义序列：`style_escape`**

```cpp
style_escape::bold();         // 粗体
style_escape::dim();          // 暗淡
style_escape::italic();       // 斜体
style_escape::underline();    // 下划线
style_escape::blink();        // 闪烁
style_escape::reverse();      // 反色
style_escape::hidden();       // 隐藏
style_escape::strikethrough(); // 删除线
```

### canvas.h - 画布核心

核心画布实现，提供双缓冲机制和各种绘制操作。

**核心类：`canvas`**

| 方法 | 说明 |
|------|------|
| `clear()` | 清空画布 |
| `fill(cell)` | 填充单元格 |
| `set_cell(x, y, cell)` | 设置单元格 |
| `get_cell(x, y)` | 获取单元格 |
| `draw_text(x, y, text)` | 绘制文本 |
| `draw_line(x1, y1, x2, y2)` | 绘制线条 |
| `draw_rect(x, y, w, h)` | 绘制矩形 |
| `draw_border(x, y, w, h, style)` | 绘制边框 |
| `render()` | 渲染到终端 |
| `render_at(x, y)` | 在指定位置渲染 |
| `copy_from(source, pos)` | 从其他画布复制 |

**双缓冲机制**

画布使用前后两个缓冲区，绘制操作在后台缓冲区进行，渲染时交换缓冲区，避免闪烁。

### primitives.h - 图形绘制原语

提供高级绘图功能，包括文本对齐、圆形、进度条等。

| 函数 | 说明 |
|------|------|
| `draw_aligned_text()` | 对齐文本绘制 |
| `draw_multiline_text()` | 多行文本（自动换行） |
| `draw_circle()` | 绘制圆形 |
| `draw_progress_bar()` | 绘制进度条 |
| `draw_progress_bar_with_text()` | 带文本的进度条 |
| `draw_table()` | 绘制表格 |
| `draw_button()` | 绘制按钮样式 |
| `draw_titled_border()` | 带标题的边框 |
| `draw_shadow()` | 绘制阴影效果 |
| `draw_separator()` | 绘制分隔线 |
| `draw_checkbox()` | 绘制复选框 |
| `draw_radio()` | 绘制单选按钮 |

### i18n.h - 国际化支持

模块自动集成语言通配功能，支持通过 `[中文文本]` 格式获取翻译：

```cpp
// 自动翻译（需配置语言文件）
std::string text = tr("菜单");  // 根据当前语言返回对应翻译
std::string formatted = tr_format("格式化文本");  // 带格式化的翻译

// 默认状态（未配置时自动回退到原文）
// 无需初始化即可使用
```

## 依赖关系

```
Terminal UI 模块
├── message/print.hpp      // 日志输出
├── message/ansi.hpp       // ANSI 转义序列
├── message/console.hpp    // 控制台操作
└── config/language.h      // 国际化支持（可选）
```

## 控件列表

### interactive_menu - 交互式菜单

基于画布的交互式菜单控件，支持键盘导航和快速选择。

**核心功能：**
- 方向键导航（上/下）
- 数字键快速选择（1-9, 0=10）
- PageUp/PageDown 翻页
- Home/End 跳转
- Esc 取消
- 自动滚动支持
- 降级文本模式（终端不可用时）

**使用示例：**

```cpp
#include "UI/Terminal/control/control.h"

ui::interactive_menu menu;
menu.set_title("主菜单");
menu.set_subtitle("请选择操作");
menu.set_footer("Up/Down: Navigate  Enter: Select  Esc: Back");

menu.add_item({1, "新建文件", "创建一个新文件"});
menu.add_item({2, "打开文件", "打开现有文件"});
menu.add_item({3, "设置", "配置程序选项", false});  // 禁用项
menu.add_item({4, "退出", "退出程序"});

auto result = menu.run();

if (result.action == ui::menu_action::selected) {
    switch (result.selected_id) {
        case 1: /* 新建文件 */ break;
        case 2: /* 打开文件 */ break;
        case 4: /* 退出 */ break;
    }
}
```

**菜单项结构：**

```cpp
struct menu_item {
    int id;              // 菜单项ID
    std::string label;   // 显示标签
    std::string description;  // 描述文本（显示在底部）
    bool enabled;        // 是否启用
};
```

### text_input - 文本输入框

支持光标编辑、密码模式、输入验证的文本输入控件。

**核心功能：**
- 光标移动与编辑（左/右、Home/End）
- 删除操作（Backspace、Delete）
- 密码模式（显示为 * 或自定义字符）
- 输入验证（自定义验证器）
- 最大长度限制
- 占位符显示
- UTF-8 中文支持
- 光标闪烁

**使用示例：**

```cpp
#include "UI/Terminal/control/control.h"

using namespace ui::terminal;

// 简单文本输入
std::string name = input_text("请输入用户名:", "默认值");

// 密码输入
std::string password = input_password("请输入密码:");

// 自定义输入框
rect input_area{10, 5, 40, 3};
text_input_config config;
config.initial_value = "初始值";
config.max_length = 100;
config.placeholder = "在此输入...";
config.password_mode = false;
config.border = border_style::rounded;
config.border_fg = colors::cyan;
config.cursor_blink_interval_ms = 500;

// 输入验证器（只允许数字）
config.validator = [](char32_t ch) {
    return ch >= U'0' && ch <= U'9';
};

// 输入变化回调
config.on_change = [](const std::string& text) {
    std::cout << "当前输入: " << text << std::endl;
};

// 输入完成回调
config.on_complete = [](const std::string& text) {
    std::cout << "输入完成: " << text << std::endl;
};

text_input input(input_area, config);
auto result = input.run(10, 5);

if (result.confirmed) {
    std::cout << "输入内容: " << result.text << std::endl;
} else if (result.cancelled) {
    std::cout << "输入已取消" << std::endl;
}
```

**配置结构：**

```cpp
struct text_input_config {
    std::string initial_value;              // 初始值
    size_t max_length = 256;                // 最大长度
    bool password_mode = false;             // 密码模式
    char32_t password_char = U'*';          // 密码字符
    std::string placeholder;                // 占位符
    std::function<bool(char32_t)> validator; // 输入验证器
    std::function<void(const std::string&)> on_complete; // 完成回调
    std::function<void(const std::string&)> on_change;   // 变化回调
    
    terminal_color foreground;              // 前景色
    terminal_color background;              // 背景色
    terminal_color cursor_fg;               // 光标前景色
    terminal_color cursor_bg;               // 光标背景色
    terminal_color placeholder_fg;          // 占位符前景色
    terminal_color border_fg;               // 边框前景色
    
    border_style border;                    // 边框样式
    bool show_border = true;                // 显示边框
    int cursor_blink_interval_ms = 500;     // 光标闪烁间隔
};
```

## 注意事项

1. **终端模式**：交互控件会自动设置/恢复终端原始模式
2. **RAII 保护**：控件析构时自动恢复终端状态
3. **降级处理**：终端不可用时自动降级为文本模式
4. **线程安全**：单例管理器非线程安全，请在主线程使用

## 平台兼容

| 平台 | 状态 |
|------|------|
| Windows | 完全支持 |
| Linux | 完全支持 |
| macOS | 完全支持 |
