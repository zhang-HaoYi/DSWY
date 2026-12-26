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
- 交互式控件（文本输入、菜单、按钮、复选框、滑块、下拉等）
- 主题系统（terminal_theme_manager，OpenCode/Minimal/Light/Ocean/Monokai）
- 动画系统（animation.h：easing 缓动 + tween 补间）
- **HTML 控件文本解析**：`ui::terminal::html::load_terminal()` 将统一控件树翻译为终端控件树

核心文件：

| 文件 | 说明 |
|------|------|
| `terminal_ui.h` | 终端管理器（单例），原始模式/按键读取 |
| `canvas.h` | 画布核心，差异渲染，全局背景色 |
| `color.h` | 16/256/RGB/Hex 颜色系统 + 多主题 |
| `theme.h` | 主题调色板 + 主题管理器 |
| `animation.h` | 缓动函数 + 数值补间（帧驱动动画） |
| `text_utils.h` | UTF-8 编解码/宽度计算/截断 |
| `primitives.h` | 进度条/对齐/表格/阴影/按钮等高级绘制 |
| `types.h` | 基础类型定义 |
| `i18n.h` | 国际化文本翻译 |
| `control/widget.h` | 统一控件基类 `terminal_widget`（**Mixin 组合 + CRTP**，对齐 Window `control_base`）+ 容器 `terminal_panel` |
| `control/mixin/` | 六 Mixin 职责拆分（property/style/layout/event_handler/hierarchy/animation），属性命名对齐 Window |
| `control/widgets.h` | 控件集：label/button/checkbox/progress_bar/slider/dropdown/status_bar/text_input/list_view/tree_view |
| `control/text_input.h` | 交互式文本输入控件（独立模式） |
| `control/interactive_menu.h` | 交互式菜单控件 |
| `html/terminal_html.h` | HTML 控件文本 -> 终端控件树解析 |

> 本模块为纯头文件，无需额外链接 `.lib`；仅当使用 `html/terminal_html.h` 解析时需要链接 `mylib_parser`（通常经 `mylib_ui_core` 传递）。更多功能与 API 详情见 [Terminal/README.md](./Terminal/README.md)。

### Widget/
**统一控件树（控件文本）模块** — 属于 UI 模块、独立于终端与窗口两套 UI 构型。

将界面布局以纯文本（HTML 风格）形式描述为一棵后端无关的控件树，供
Window / Terminal 两套 UI 各自翻译为不同的控件构型：

| 文件 | 说明 |
|------|------|
| `widget_tree.h` | 统一控件节点 `widget_node` / 文档 `widget_tree`（属性解析、HTML 序列化、目标推断） |
| `widget_factory.h` | 目标路由辅助：`ui_target` 解析 / `resolve_target` |
| `widget_parser.h` | 声明：HTML 文本 -> 统一控件树（实现在 `src/UI/core/widget_parser.cpp`） |

目标路由规则：
- 文本根标签 `<window>` 默认路由到窗口 UI，`<terminal>` 默认路由到终端 UI；
- 根节点 `target="window"/"terminal"` 属性可强制指定目标；
- 调用方显式传入 `ui_target` 覆盖（例如把编写为 window 的布局解析为终端 UI）。

窗口 `ui::html::load_scene/load_control/save_scene/save_control` 与终端
`ui::terminal::html::load_terminal` 均基于该统一控件树工作。

可视化验证（终端为文本渲染）：`tests/ui/test_terminal_html_visual.cpp`（文本快照断言）+ 
`examples/visual_terminal_html.cpp`（ANSI 真彩渲染 + 快照 + `--theme` 主题切换），
详见 [Terminal/README.md](./Terminal/README.md) 与 [Widget/README.md](./Widget/README.md)。

---

### 对比概览

| 维度 | Window UI | Terminal UI |
|------|-----------|-------------|
| **渲染后端** | SDL2 / OpenGL / DirectX 12 | ANSI 终端转义序列 |
| **控件体系** | 23 种内置控件 + 自定义 | 11 种控件（label/button/checkbox/progress/slider/dropdown/status_bar/text_input/list_view/tree_view/panel） |
| **颜色系统** | `color` RGBA 8-bit | `terminal_color` 16/256/RGB/Hex |
| **主题系统** | Fluent / Material 等 | OpenCode / Minimal / Light / Ocean / Monokai |
| **动画系统** | easing + tween + animation_manager | easing + tween（帧驱动） |
| **统一控件文本** | `ui::widget` + `ui::html::load_*` | `ui::widget` + `ui::terminal::html::load_terminal` |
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
