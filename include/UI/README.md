# UI — 用户界面模块

本模块提供两套独立的用户界面系统：Window UI（图形窗口 GUI）和 Terminal UI（终端界面），
共享一致的设计理念和颜色体系。两套系统均可独立使用，按需链接。

## 目录说明

### Window/
跨平台窗口 GUI 子系统，采用四层架构：

```
适配器层: SDL2 / OpenGL / DirectX 12
    ↓
核心抽象: ui_renderer / ui_context / ui_event / ui_types
    ↓
控件体系: control_base → 16 种内置控件
    ↓
主题系统: theme_manager + theme_palette (Fluent / Material)
```

- **后端着色器无关**: 通过纯虚接口 `ui_renderer` 解耦绘制与后端
- **16 种控件**: button / label / text_input / text_display / text_editor / panel / split_panel / popup / toolbar / status_bar / scroll_list / context_menu / i18n_label / layout / markdown_renderer / code_renderer / sidebar
- **双主题**: Fluent Design + Material Design 开箱即用，运行时切换
- **v3.0 API 一致性**: 所有控件统一继承 `control_base`，`color` 体系全局统一，6 处硬编码 RGB 已消除
- **三种后端**: SDL2（全功能）/ DirectX 12 / OpenGL

核心文件：

| 文件 | 说明 |
|------|------|
| `control/base.h` | 控件基类 `control_base` |
| `control/model/button.h` | 按钮（filled / text / outlined 三种变体） |
| `control/model/label.h` | 标签（含 i18n_label 国际化变体） |
| `control/model/panel.h` | 容器面板 + 分割面板（可嵌套子控件） |
| `control/model/text_editor.h` | VSCode 风格文本编辑器（语法高亮） |
| `control/model/text_display.h` | 可滚动文本展示 |
| `control/model/context_menu.h` | 右键上下文菜单（键盘导航） |
| `control/text_input.h` | 文本输入框（密码/验证器/占位符） |
| `core/ui_renderer.h` | 渲染器抽象接口 |
| `core/ui_context.h` | 上下文抽象接口 |
| `theme.h` | 主题管理器 + 调色板（Fluent/Material） |
| `scene.h` | 场景管理 + 控件注册 |

16 个控件的完整列表与用法见 [Window/README.md](./Window/README.md)。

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

> 本模块为纯头文件，无需额外链接 `.lib`。更多功能与 API 详情见 [Terminal/README.md](./Terminal/README.md)。

---

### 对比概览

| 维度 | Window UI | Terminal UI |
|------|-----------|-------------|
| **渲染后端** | SDL2 / OpenGL / DirectX 12 | ANSI 终端转义序列 |
| **控件体系** | 14 种内置控件 + 自定义 | 2 种交互控件 + 绘制原语 |
| **颜色系统** | `color` RGBA 8-bit | `terminal_color` 16/256/RGB/Hex |
| **主题系统** | Fluent / Material（4 种） | OpenCode / Minimal / Light（3 种） |
| **链接方式** | 静态库（STATIC） | 纯头文件（header-only） |
| **适用场景** | 图形化桌面应用 | CLI 工具 / 纯终端环境 |
| **窗口模式** | 原生 OS 窗口 | 终端全屏/固定画布 |

### 示例

#### Window UI 示例
```cpp
#include "UI/Window/control/model/button.h"

using namespace ui;

control::button btn;
btn.set_position(100, 50);
btn.set_size(120, 36);
btn.set_text("Click Me");
btn.set_style_variant(control::button_style_variant::filled);
btn.set_on_click([]() { /* 点击回调 */ });
```

#### Terminal UI 示例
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
