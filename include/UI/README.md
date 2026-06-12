# UI — 用户界面模块

本模块提供图形用户界面和终端界面相关功能。

## 目录说明

### Window/
基于 GLFW 的窗口系统和 GUI 框架。

### Terminal/
**终端 UI 系统** — 纯头文件终端界面库。

基于 Canvas 的终端渲染引擎，支持：
- 字符/颜色/样式的精确逐格绘制
- 差异渲染（仅输出变化区域）
- UTF-8/CJK 字符支持
- 交互式控件（文本输入、菜单）
- OpenCode 风格多主题配色
- 单缓冲架构，全局背景色

核心文件：

| 文件 | 说明 |
|------|------|
| `terminal_ui.h` | 终端管理器（单例），原始模式/按键读取 |
| `canvas.h` | 画布核心，差异渲染，全局背景色 |
| `color.h` | 16/256/RGB/Hex 颜色系统 + 多主题 |
| `text_utils.h` | UTF-8 编解码/宽度计算/截断 |
| `primitives.h` | 进度条/对齐/表格/阴影/按钮等高级绘制 |
| `types.h` | 基础类型定义 |
| `i18n.h` | 国际化文本翻译 |
| `control/text_input.h` | 交互式文本输入控件 |
| `control/interactive_menu.h` | 交互式菜单控件 |

> 本模块为纯头文件，无需额外链接 `.lib`。

### 示例

```cpp
#include "UI/Terminal/terminal_ui.h"

using namespace ui::terminal;

auto& ui = terminal_ui_manager::instance();
ui.initialize({});

canvas cvs(80, 24, colors::opencode::bg);
cvs.clear();
cvs.draw_border({0, 0, 80, 24}, border_style::rounded);
cvs.draw_text(2, 1, "Hello", colors::opencode::accent, colors::opencode::bg);
cvs.render();
```

详情见 [Terminal/README.md](./Terminal/README.md)。
