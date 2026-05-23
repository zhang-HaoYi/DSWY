# Terminal UI 模块

基于画布的终端用户界面库，提供双缓冲渲染、丰富的颜色支持和交互控件。

## 模块概述

Terminal UI 模块是一个轻量级的终端界面库，以画布（Canvas）为核心设计，支持：

- **双缓冲渲染**：消除闪烁，流畅显示
- **多颜色模式**：16色、256色、RGB真彩色
- **中英文支持**：自动处理 CJK 字符宽度
- **国际化**：集成语言通配功能
- **跨平台**：Windows / Linux / macOS

> 注意：本库不支持鼠标输入功能。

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

### color.h - 颜色系统

```cpp
// 16 色标准色
auto red = terminal_color::from_standard(color::red);

// 256 色索引
auto orange = terminal_color::from_256(215);

// RGB 真彩色
auto pink = terminal_color::from_rgb(255, 192, 203);
auto purple = terminal_color::from_hex(0x800080);

// 预定义颜色（colors 命名空间）
colors::cyan          // 青色
colors::bright_black  // 亮黑（深灰）
colors::opencode::bg  // 主题背景色
colors::opencode::fg  // 主题前景色
```

### canvas.h - 画布操作

| 方法 | 说明 |
|------|------|
| `clear()` | 清空画布 |
| `draw_text()` | 绘制文本 |
| `draw_line()` | 绘制线条 |
| `draw_rect()` | 绘制矩形 |
| `draw_border()` | 绘制边框 |
| `set_cell()` | 设置单元格 |
| `render()` | 渲染到终端 |

### primitives.h - 图形原语

| 函数 | 说明 |
|------|------|
| `draw_aligned_text()` | 对齐文本绘制 |
| `draw_multiline_text()` | 多行文本（自动换行） |
| `draw_circle()` | 绘制圆形 |
| `draw_progress_bar()` | 绘制进度条 |
| `draw_table()` | 绘制表格 |
| `draw_button()` | 绘制按钮样式 |
| `draw_titled_border()` | 带标题的边框 |
| `draw_shadow()` | 绘制阴影效果 |

### i18n.h - 国际化

模块自动集成语言通配功能，支持通过 `[中文文本]` 格式获取翻译：

```cpp
// 自动翻译（需配置语言文件）
std::string text = tr("菜单");  // 根据当前语言返回对应翻译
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

- 方向键导航
- 数字键快速选择
- PageUp/PageDown 翻页
- Home/End 跳转
- Esc 取消
- 自动滚动支持
- 降级文本模式

### text_input - 文本输入框

- 光标移动与编辑
- 密码模式
- 输入验证
- 最大长度限制
- 占位符显示
- UTF-8 中文支持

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
