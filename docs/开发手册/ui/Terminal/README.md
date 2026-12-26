# Terminal 分支开发手册

> 适用范围：`My_lib/include/UI/Terminal/`（声明）与 `My_lib/src/UI/Terminal/`（实现）。本手册树以源码为唯一事实来源整理。本次交付范围收窄为 Terminal 分支，`Window/`、`Widget/`、`declarative/` 不在范围内。示例代码均未编译运行。文中路径自仓库根相对。

**目录**

1. [分支职责](#1-分支职责)
2. [文件清单](#2-文件清单)
3. [引入关系](#3-引入关系)
4. [公共约定](#4-公共约定)
5. [最小开始](#5-最小开始)
6. [模块分工速查](#6-模块分工速查)
7. [依赖与平台](#7-依赖与平台)
8. [手册使用建议](#8-手册使用建议)

---

## 1 分支职责

Terminal 分支实现在字符终端里运行的一整套 UI：字符格画布与差异渲染、ANSI 输出优化、几何与颜色类型、主题与动画、中英文案，以及控件层（面板、按钮、输入框、列表、树、菜单、日志、代码与 Markdown 展示等）。控件层分两套用法：一类是 `terminal_widget` 体系（控件树、焦点、主题），一类是独立类（自带输入循环或自绘接口，如 `text_input`、`interactive_menu`、`list_view`、`tree_view_terminal`）。

另有一条 HTML 装配链路：HTML 控件文本经 `mylib_parser` 解析为统一控件树后，`Terminal/html/terminal_html.h` 把它翻译成终端控件树。

分支内自带的源码注释文档（`include/UI/Terminal/README.md`）属背景资料，本次未整篇核对，与源码冲突时以源码和模块手册为准。

## 2 文件清单

### 2.1 声明文件（include/UI/Terminal）

| 源文件 | 手册 | 说明 |
|---|---|---|
| `types.h` | [types.md](types.md) | 几何类型 `point`/`size`/`rect`、`cell_flags`、`border_style` 等基础类型 |
| `color.h` | [color.md](color.md) | `color`/`rgb_color`/`terminal_color`/`colors` 预设、样式转义 |
| `text_utils.h` | [text_utils.md](text_utils.md) | UTF-8 解码、字符宽度、截断 |
| `canvas.h` | [canvas.md](canvas.md) | `cell`/`screen_state`、双缓冲差异渲染 |
| `primitives.h` | [primitives.md](primitives.md) | 基础绘制函数（文本、边框、表格、进度条等） |
| `terminal_ui.h` | [terminal_ui.md](terminal_ui.md) | `terminal_ui_manager`、输入事件、raw 模式、VT 鼠标跟踪与报文解码、常用对话框 |
| `layout.h` | [layout.md](layout.md) | 分栏比例钳制与矩形二分纯函数（T9 分栏反哺件） |
| `theme.h` | [theme.md](theme.md) | `terminal_palette`、5 套主题、`terminal_theme_manager` |
| `animation.h` | [animation.md](animation.md) | 缓动函数、`tween`、补间管理 |
| `i18n.h` | [i18n.md](i18n.md) | `tr()`/`tr_format()` 双实现切换 |
| `console_writer.h` + `src/UI/Terminal/console_writer.cpp` | [console_writer.md](console_writer.md) | 平台终端写入（Win32 `WriteFile` / POSIX `write`），声明与实现两路径 |
| `ansi_optimizer.h` + `src/UI/Terminal/ansi_optimizer.cpp` | [ansi_optimizer.md](ansi_optimizer.md) | ANSI 转义序列状态缓存与合并输出 |
| `control/control.h` | [control/control.md](control/control.md) | 控件集合聚合头，15 个控件头导航 |
| `control/widget.h` | [control/widget.md](control/widget.md) | `terminal_widget` 基类（六 Mixin 组合）与 `terminal_panel` |
| `control/widgets.h` | [control/widgets.md](control/widgets.md) | 标签、按钮、复选框、输入框、下拉、滑块等 10 个常用控件 |
| `control/tooltip.h` | [control/tooltip.md](control/tooltip.md) | 独立悬浮气泡提示控件与调度器（T6，与 Window 侧对称） |
| `control/mixin/property_mixin.h` | [control/mixin/property_mixin.md](control/mixin/property_mixin.md) | 属性存储 Mixin |
| `control/mixin/mixin_entry.h` | [control/mixin/mixin_entry.md](control/mixin/mixin_entry.md) | Mixin 入口与 CRTP 接线 |
| `control/mixin/style_mixin.h` | [control/mixin/style_mixin.md](control/mixin/style_mixin.md) | 样式与调色板 Mixin |
| `control/mixin/layout_mixin.h` | [control/mixin/layout_mixin.md](control/mixin/layout_mixin.md) | 布局与 bounds Mixin |
| `control/mixin/event_handler.h` | [control/mixin/event_handler.md](control/mixin/event_handler.md) | 事件分发 Mixin |
| `control/mixin/hierarchy_mixin.h` | [control/mixin/hierarchy_mixin.md](control/mixin/hierarchy_mixin.md) | 父子层级 Mixin |
| `control/mixin/animation_mixin.h` | [control/mixin/animation_mixin.md](control/mixin/animation_mixin.md) | 动画 Mixin |
| `control/spinner.h` | [control/spinner.md](control/spinner.md) | 加载动画（独立类，非 `terminal_widget`） |
| `control/container.h` | [control/container.md](control/container.md) | 滚动容器 |
| `control/i18n_label.h` | [control/i18n_label.md](control/i18n_label.md) | 国际化标签 |
| `control/split_panel.h` | [control/split_panel.md](control/split_panel.md) | 分割面板（命名方向注意） |
| `control/scroll_view.h` | [control/scroll_view.md](control/scroll_view.md) | 滚动视图 |
| `control/popup_menu.h` | [control/popup_menu.md](control/popup_menu.md) | 弹出菜单 |
| `control/text_editor.h` | [control/text_editor.md](control/text_editor.md) | 多行文本编辑器 |
| `control/text_input.h` | [control/text_input.md](control/text_input.md) | 单行输入框（独立类，自带 `run()` 循环） |
| `control/code_renderer.h` | [control/code_renderer.md](control/code_renderer.md) | 代码展示与简易语法高亮 |
| `control/console_output.h` | [control/console_output.md](control/console_output.md) | 日志输出（级别、环形缓冲、ANSI 分段） |
| `control/interactive_menu.h` | [control/interactive_menu.md](control/interactive_menu.md) | 全屏交互菜单（独立类，命名空间 `ui`） |
| `control/list_view.h` | [control/list_view.md](control/list_view.md) | 列表视图（独立类） |
| `control/markdown_renderer.h` | [control/markdown_renderer.md](control/markdown_renderer.md) | Markdown 只读渲染 |
| `control/tree_view_terminal.h` | [control/tree_view_terminal.md](control/tree_view_terminal.md) | 树形视图（独立类） |
| `html/terminal_html.h` | [html/terminal_html.md](html/terminal_html.md) | HTML 控件文本到终端控件树的装配 |

`include/UI/Terminal/README.md` 是源码自带说明文档，属背景资料，不生成模块手册。

### 2.2 实现文件（src/UI/Terminal）

| 源文件 | 归属 |
|---|---|
| `src/UI/Terminal/console_writer.cpp` | 并入 [console_writer.md](console_writer.md)（声明 `include/UI/Terminal/console_writer.h`） |
| `src/UI/Terminal/ansi_optimizer.cpp` | 并入 [ansi_optimizer.md](ansi_optimizer.md)（声明 `include/UI/Terminal/ansi_optimizer.h`） |

`src/UI/CMakeLists.txt` 中 `mylib_ui_terminal`（STATIC）由这两个 `.cpp` 组成；其余头文件全部内联，属 `mylib_UI`（INTERFACE）。


### 2.3 手册文件

共 39 个文件：本 README 加 38 本模块手册，目录树与源码树同构（`Terminal/`、`Terminal/control/`、`Terminal/control/mixin/`、`Terminal/html/`）。

## 3 引入关系

```
types.h / color.h / text_utils.h        基础层：几何、颜色、UTF-8 工具
        ↓
canvas.h / primitives.h                 绘制层：字符格画布 + 绘制原语
        ↓
terminal_ui.h / theme.h / animation.h / i18n.h
                                        平台层：输入输出、主题、动画、文案
        ↓
control/mixin/* → control/widget.h      控件基座：六个 Mixin 组合成 terminal_widget
        ↓
control/widgets.h / control/*.h         控件集合与独立控件
        ↓
html/terminal_html.h                    装配层（另需 mylib_parser 与 Widget 模块）
```

## 4 公共约定

键码（各类内静态常量与 `terminal_ui_manager` 一致，个别控件只支持子集）：

| 键 | 值 | 键 | 值 |
|---|---|---|---|
| Up | `0x0100` | Home | `0x0105` |
| Down | `0x0101` | End | `0x0106` |
| Left | `0x0102` | Page Up | `0x0107` |
| Right | `0x0103` | Page Down | `0x0108` |
| Delete | `0x0104` | Enter | `'\r'`（13） |
| Esc | `0x1b`（27） | Backspace | `'\b'`（8） |

Ctrl 组合键（`terminal_ui_manager`，编码规则与平台差异见 [terminal_ui.md §3.4.1](terminal_ui.md)）：

| 组合 | 值 | 说明 |
|---|---|---|
| Ctrl+A … Ctrl+Z | `0x0201` … `0x021A` | `kCtrlKeyBase(0x0200)` 与控制字节按位或，大小写与 Shift 不区分 |
| Ctrl+V | `0x0216` | 即 `kPasteKey`，文本输入框消费为粘贴 |
| Ctrl+H / I / J / M（Windows） | `0x0208` / `0x0209` / `0x020A` / `0x020D` | Windows 可区分；POSIX 单字节不可区分，保留 `8` / `9` / `10` / `13` |
| Ctrl+方向 / 功能键 | 未单独编码 | Windows 沿用方向键键码 `0x0100`-`0x0103`，POSIX 为转义序列 |

绑定写法：`terminal_ui_manager::ctrl_key('s')` 返回 Ctrl+S 键码（`0x0213`）。键码页选址与不冲突依据见 [terminal_ui.md §3.4.1](terminal_ui.md)，验收测试为 [tests/ui/test_terminal_ctrl_keys.cpp](../../../../tests/ui/test_terminal_ctrl_keys.cpp)。

鼠标折键走独立码页（`terminal_ui_manager`，选址与排除逻辑见 [terminal_ui.md §3.4.2](terminal_ui.md)）：

| 组合 | 值 | 说明 |
|---|---|---|
| 鼠标语义码页 | `0x0300` … `0x03FF` | `kMouseKeyBase` 起整页，与 Ctrl 页 `0x0200-0x021F`（含 `kPasteKey = 0x0216`）不重叠 |
| 滚轮上滚 / 下滚 | `0x0301` / `0x0302` | `kMouseWheelUpKey` / `kMouseWheelDownKey`，由 `mouse_key` 折出 |
| 文本排除 | — | `is_non_text_key` 同时覆盖 Ctrl 页与鼠标页，`text_input` / `widgets` 插入前先排除 |

事件返回值：`handle_key` 一般返回“是否消费该按键”，选中类控件另有“是否发生选中操作”的语义，以各手册为准；未识别的键（含未被控件消费的 Ctrl 组合键）返回 `false`。

统一鼠标入口（T10A 反哺）：`terminal_widget` / `mixin::event_handler` 提供虚 `handle_mouse(const terminal_mouse_event&, const rect&)` 与 `set_hovered` / `is_hovered` 悬浮态；`list_view`、`widgets.h` 各交互控件、`markdown_renderer`、`text_input` 与滚动容器均支持 move 悬浮高亮、左键点击与滚轮滚动，旧版 `handle_mouse(int, int, bool)` 保持兼容。验收测试：[tests/ui/test_terminal_control_mouse.cpp](../../../../tests/ui/test_terminal_control_mouse.cpp)。

文本：对外接口收发 UTF-8（`std::string`），内部按码点（`std::u32string`）编辑，显示宽度按 `text_utils::char_width`。底层截断走 `text_utils::truncate_utf8`，带省略号的控件截断走 `text_utils::truncate_utf8_with_ellipsis`（默认 ASCII 三点 "..."，UTF-8 安全不切坏多字节，与 Window 侧共用 [../Widget/text_policy.md](../Widget/text_policy.md) 属性口径：ellipsis / ellipsis-text / tooltip / tooltip-enabled / tooltip-delay）。

颜色与主题：控件经 `palette()` 取色，默认 `colors::opencode` 预设，`terminal_theme_manager` 单例切换主题（`set_theme_by_name` 精确匹配，返回 `bool`）。解析期固化的颜色（如代码高亮）换主题后需重新解析。

绘制：`canvas` 双缓冲差异渲染，`render_at(x, y)` 只刷变化格。控件渲染普遍不做边界裁剪，坐标为绝对字符格。

## 5 最小开始

CMake（链接目标以 `src/UI/CMakeLists.txt` 为准）：

```cmake
target_link_libraries(your_app PRIVATE
    mylib_UI           # 终端 UI 头文件（INTERFACE）
    mylib_ui_terminal  # console_writer / ansi_optimizer（STATIC）
    mylib_message
    mylib_config
    mylib_rhi)
```

语言标准：C++17（`std::clamp`、`std::string_view`、`std::filesystem`）。Windows 下 `mylib_UI` 定义 `NOMINMAX`。

最小示例（未运行验证）：

```cpp
#include <UI/Terminal/terminal_ui.h>
#include <UI/Terminal/control/text_input.h>

int main() {
    using namespace ui::terminal;
    auto& ui = terminal_ui_manager::instance();
    ui.initialize({});

    text_input_config cfg;
    cfg.placeholder = "type here";
    text_input input(rect{2, 2, 40, 3}, cfg);
    auto result = input.run(2, 2);
    // result.confirmed 时 result.text 为输入内容
    return result.confirmed ? 0 : 1;
}
```

## 6 模块分工速查

| 需求 | 去哪 |
|---|---|
| 画字符格、差异刷新 | `canvas.h` |
| 画边框、表格、进度条等成形元素 | `primitives.h` |
| 读键鼠事件、raw 模式、终端尺寸 | `terminal_ui.h` |
| VT 鼠标跟踪开关、鼠标报文解码 | `terminal_ui.h`（§4.6） |
| 分栏比例钳制、矩形二分 | `layout.h` |
| 颜色、主题 | `color.h`、`theme.h` |
| UTF-8 宽度与截断 | `text_utils.h` |
| 动画、缓动 | `animation.h` |
| 文案翻译 | `i18n.h` |
| 自绘控件、控件树、焦点、统一鼠标与悬浮态 | `control/widget.h`、`control/mixin/*` |
| 常用控件（标签/按钮/输入/下拉…） | `control/widgets.h` |
| 独立交互组件（输入框、菜单、列表、树） | `control/text_input.h`、`interactive_menu.h`、`list_view.h`、`tree_view_terminal.h` |
| 日志、代码、Markdown 展示 | `control/console_output.h`、`code_renderer.h`、`markdown_renderer.h` |
| HTML 驱动的终端界面 | `html/terminal_html.h`（另需 `mylib_parser`） |
| 终端字节输出、ANSI 合并 | `console_writer.h`、`ansi_optimizer.h` |

## 7 依赖与平台

- 构建目标：`mylib_UI`（INTERFACE，依赖 `mylib_message`、`mylib_config`、`mylib_rhi`）与 `mylib_ui_terminal`（STATIC，两个 `.cpp`，MSVC 下加 `/FS`，定义 `MYLIB_EXPORTS`，隐藏可见性、位置无关）。
- 平台分支：`console_writer` 分 Win32（`WriteFile`）与 POSIX（`write`）；`text_input` 的剪贴板粘贴仅 Win32（`OpenClipboard`/`CF_UNICODETEXT`），其他平台为空操作；`terminal_ui` 的 raw 模式与终端尺寸按平台实现。`text_input.h` 在 Win32 下包含 `<windows.h>`，依赖 `NOMINMAX`。
- HTML 装配链路依赖 `mylib_parser` 与 Widget 模块的 `widget_tree`/`widget_factory`，两者的细节不在本次范围。

## 8 手册使用建议

- 每本模块手册按同一骨架组织：模块定位、引入方式与依赖、类型定义、API 参考、行为详解、旧版兼容接口、完整示例、常见问题。查接口看第 4 章，查行为细节和坑看第 5 章。
- `> ⚠️` 是易错点提醒，`> 💡` 是使用提示。源码注释与实现不一致处，手册按实现写并在正文指出差异。
- 手册签名逐字取自源码。改源码后以源码为准，手册需同步。

交付说明：按用户最高约束，本次以“无既有样例手册”为前提，采用默认体例编写，未参照 `docs/开发手册/` 下的其他手册。

> 待确认清单（全分支汇总）：
> 1. `include/message/ansi.hpp`、`include/config/language.h` 不在授权读取范围，相关交叉行为未核对。
> 2. `UI/Widget/` 两个头文件与 `mylib_parser` 的细节未核对（不在本次范围）。
> 3. 全部示例未编译运行，预期输出按源码推导。
> 4. `include/UI/Terminal/README.md` 未整篇核对，仅作背景。