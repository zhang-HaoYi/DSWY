# Terminal UI — 终端用户界面模块

提供基于 Canvas 的终端用户界面系统，支持字符/颜色/样式的精确绘制，
支持 UTF-8/CJK 字符、差异渲染、交互式控件。

## 文件结构

```
include/UI/Terminal/
├── types.h           # 基础类型: point, size, rect, cell_flags, 枚举定义
├── text_utils.h      # UTF-8/32 编解码、宽度计算、截断工具（集中管理）
├── color.h           # 颜色系统: 16/256/RGB/Hex, 多主题, ANSI转义
├── canvas.h          # 画布核心: 双缓冲差异渲染 + 屏幕归属协调, 全局背景色
├── primitives.h      # 高级绘制原语: 进度条/对齐/表格/按钮/阴影
├── i18n.h            # 国际化：tr()/tr_format() 文本翻译
├── theme.h           # 主题系统：terminal_palette + terminal_theme_manager
├── animation.h       # 动画系统：easing 缓动 + tween 补间
├── terminal_ui.h     # 终端UI管理器: 初始化/原始模式/统一按键读取
├── control/
│   ├── control.h           # 控件入口（聚合头文件，包含所有控件）
│   ├── mixin/              # Mixin 组合（对齐 Window control/mixin/）
│   │   ├── property_mixin.h   # 基础属性（text/name/bounds/visible/enabled/focused）
│   │   ├── style_mixin.h      # 样式管理（背景色/文本色/边框）
│   │   ├── layout_mixin.h     # 布局响应（stretch_mode/anchor）
│   │   ├── event_handler.h    # 按键处理
│   │   ├── hierarchy_mixin.h  # 层级结构（children）
│   │   ├── animation_mixin.h  # 帧驱动动画（tween 容器）
│   │   └── mixin_entry.h      # Mixin 组合入口
│   ├── widget.h          # 统一控件基类 terminal_widget（Mixin+CRTP）+ terminal_panel 容器
│   ├── widgets.h         # 基础控件集：label/button/checkbox/progress_bar/slider/dropdown/status_bar/text_input/list_view/tree_view
│   ├── text_input.h      # 文本输入控件（独立模式：密码/验证器/光标）
│   ├── spinner.h         # 加载指示器（帧动画）
│   ├── list_view.h       # 列表视图
│   ├── tree_view_terminal.h # 树形视图
│   ├── interactive_menu.h   # 交互式菜单（方向键/快捷键/Tab 导航）
│   ├── container.h       # 通用容器（无标题栏，支持滚动裁剪）
│   ├── split_panel.h     # 分割面板（可拖拽分割条）
│   ├── scroll_view.h     # 滚动视图（带滚动条和键盘导航）
│   ├── popup_menu.h      # 弹出菜单（支持键盘/鼠标选择）
│   ├── text_editor.h     # 文本编辑器（多行编辑，语法高亮）
│   ├── code_renderer.h   # 代码渲染器（多语言语法高亮）
│   ├── markdown_renderer.h # Markdown渲染器（标题/粗体/代码块）
│   ├── console_output.h  # 控制台输出（ANSI颜色，环形缓冲）
│   └── i18n_label.h      # 国际化标签（多语言支持）
└── html/
    └── terminal_html.h   # HTML 控件文本 -> 终端控件树解析（渲染/焦点/按键）
```

## 依赖关系

```
terminal_ui.h ───┬── types.h
                  ├── text_utils.h     ← UTF-8 工具
                  ├── color.h          ← 颜色系统
                  ├── canvas.h         ← 画布核心
                  ├── primitives.h     ← 绘制原语（依赖 canvas.h）
                  ├── i18n.h           ← 国际化
                  ├── ansi.hpp         ← ANSI 转义常量（外部）
                  └── console.hpp      ← 控制台模式（外部）
```

**注意**：本模块为**纯头文件库**，无需额外链接 `.lib`，仅示例程序需要链接 `mylib_message`。

## 快速开始

```cpp
#include "UI/Terminal/terminal_ui.h"

using namespace ui::terminal;

int main() {
    auto& ui = terminal_ui_manager::instance();
    ui.initialize({});

    // 创建画布（带 OpenCode 深色背景）
    canvas cvs(80, 24, colors::opencode::bg);
    cvs.clear();

    // 绘制
    cvs.draw_border({0, 0, 80, 24}, border_style::rounded,
                    colors::opencode::border);
    cvs.draw_text(2, 1, "Hello, Terminal UI!",
                  colors::opencode::accent, colors::opencode::bg,
                  cell_flags::bold);

    // 渲染到终端
    cvs.render();

    // 等待输入后退出
    std::cin.get();
    return 0;
}
```

## canvas 核心 API

### 构造与属性

| 方法 | 说明 |
|------|------|
| `canvas(int w, int h, terminal_color bg)` | 构造画布，指定尺寸和全局背景色 |
| `width()` / `height()` / `dimensions()` | 画布尺寸 |
| `bounds()` | 画布边界（rect） |
| `resize(w, h)` | 重新设置尺寸 |
| `is_valid(x, y)` | 坐标是否在画布内 |
| `clear()` / `clear(bg)` | 清空画布（使用默认背景色或指定） |
| `fill(cell)` | 填充整个画布 |
| `default_background()` / `set_default_background(bg)` | 全局背景色读写 |

### 单元格操作

| 方法 | 说明 |
|------|------|
| `set_cell(x, y, cell)` / `get_cell(x, y)` | 读写单元格 |
| `set_char(x, y, ch)` | 设置字符 |
| `set_foreground(x, y, color)` / `set_background(x, y, color)` | 设置颜色 |
| `set_flags(x, y, flags)` / `add_flags(x, y, flags)` | 设置样式 |

### 文本绘制

| 方法 | 说明 |
|------|------|
| `draw_text(x, y, text, fg, bg, flags)` | 绘制 UTF-8 / UTF-32 文本 |
| `draw_text_bounded(x, y, max_width, text, ...)` | 宽度受限的文本 |
| `draw_text_in_rect(rect, text, ...)` | 在矩形区域内绘制 |

### 图形绘制

| 方法 | 说明 |
|------|------|
| `draw_point(x, y, ch, fg, bg)` | 绘制点 |
| `draw_line(x1,y1, x2,y2, ch, fg, bg)` | 绘制线（Bresenham） |
| `draw_line_bounded(rect, ...)` | 带裁剪的线 |
| `draw_horizontal_line(x, y, len, ch, ...)` | 水平线 |
| `draw_vertical_line(x, y, len, ch, ...)` | 垂直线 |
| `draw_rect(x, y, w, h, ch, fg, bg, mode)` | 绘制矩形（轮廓/填充） |
| `draw_rect_bounded(rect, ...)` | 带裁剪的矩形 |
| `draw_border(x, y, w, h, style, fg, bg)` | 绘制边框（5种风格） |

边框风格：`single`, `double_line`, `rounded`, `thick`, `ascii`

### 渲染

| 方法 | 说明 |
|------|------|
| `render()` | 双缓冲差异渲染：逐格对比，仅输出实际变化的区段；无变化时零 I/O |
| `render_at(screen_x, screen_y)` | 渲染到屏幕指定位置（位置不变走差异渲染） |
| `render_region(rect)` | 渲染特定区域 |
| `mark_all_dirty()` | 标记全部为脏 |

采用**双缓冲差异渲染**：画布保存"当前帧缓冲"与"上一帧已渲染缓冲"，渲染时逐行对比、
仅输出实际发生变化的单元格区段，所有转义序列一次性拼接写入（单次 `flush`），
避免高频刷新（光标闪烁、滚动日志、动画）下的整幅重绘与闪烁。

### 屏幕归属协调

多画布叠加（如嵌套菜单、输入框浮于父菜单之上、子目录弹窗）时，各画布各自做差异渲染，
会互相误判"屏幕未变化"导致画面残留/丢失。canvas 通过**屏幕归属机制**解决：

- 全局记录当前屏幕内容的所有者画布地址（`screen_state::owner`）；
- 画布渲染时若屏幕归属不是自己（被其他画布改写），强制全量重绘一次重建画面；
- 同一画布连续渲染时归属不变，差异渲染照常生效；
- 采用指针比较（非递增计数），**无版本号上限/回绕问题**。

> 使用经验：当多个 canvas 都渲染到同一区域（父菜单 → 子菜单 → 返回父菜单）时，
> 返回父菜单的实现应对画布调用 `mark_all_dirty()` 或复用同一 canvas，确保重建画面。

### 全局背景色机制

canvas 支持统一的全局背景色（`clear()` / 构造函数参数），通过 `ansi::reset` 同步：

- 设置背景色时（`set_default_background` / `clear(bg)`），自动修改全局 `ansi::reset` 为 `"\033[0m" + bg.to_background_ansi()`
- 后续任何 `ansi::reset` 输出都会在重置属性后立即恢复画布底色
- canvas 析构时自动还原 `ansi::reset = "\033[0m"`

## primitives 高级绘制原语

| 函数 | 说明 |
|------|------|
| `draw_aligned_text(cvs, rect, text, h_align, v_align, ...)` | 对齐文本（左/中/右 + 上/中/下） |
| `draw_multiline_text(cvs, rect, text, ...)` | 自动换行的多行文本 |
| `draw_circle(cvs, cx, cy, radius, ...)` | 近似圆形 |
| `draw_progress_bar(cvs, rect, progress, fill, empty, text_color, show_text)` | 进度条（合并版本） |
| `draw_progress_bar_with_text(cvs, rect, progress, text, ...)` | 带自定义文本的进度条 |
| `draw_table(cvs, pos, col_widths, row_count, ...)` | 表格 |
| `draw_shadow(cvs, rect, size, color)` | 阴影效果 |
| `draw_titled_border(cvs, rect, title, style, ...)` | 带标题的边框 |
| `draw_button(cvs, rect, text, fg, bg, pressed)` | 按钮 |
| `draw_separator(cvs, x, y, length, dir, ...)` | 分隔线 |
| `draw_checkbox(cvs, x, y, checked, focused, ...)` | 复选框 |
| `draw_radio(cvs, x, y, selected, focused, ...)` | 单选框 |

## color 颜色系统

支持四种颜色模式：

| 构造方法 | 示例 | 说明 |
|----------|------|------|
| `terminal_color::from_standard(color::red)` | `\033[31m` | 16 种标准色 |
| `terminal_color::from_256(196)` | `\033[38;5;196m` | 256 色索引 |
| `terminal_color::from_rgb(r, g, b)` | `\033[38;2;R;G;Bm` | 真彩色 |
| `terminal_color::from_hex(0x1e1e2e)` | `\033[38;2;30;30;46m` | 十六进制 |

### 内置主题

**opencode**（默认，OpenCode 官方深色：深黑背景 + 暖橙主色）：

| 名称 | 色值 | 用途 |
|------|------|------|
| `colors::opencode::bg` | `#0a0a0a` | 深黑背景 |
| `colors::opencode::fg` | `#eeeeee` | 亮灰前景 |
| `colors::opencode::accent` | `#fab283` | 暖橙强调（primary） |
| `colors::opencode::success` | `#7fd88f` | 绿 |
| `colors::opencode::warning` | `#f5a742` | 橙黄 |
| `colors::opencode::error` | `#e06c75` | 红 |
| `colors::opencode::title` | `#fab283` | 标题（暖橙） |
| `colors::opencode::dim` | `#808080` | 灰（textMuted） |
| `colors::opencode::border` | `#484848` | 边框 |
| `colors::opencode::input_bg` | `#141414` | 面板背景 |
| `colors::opencode::link` | `#5c9cf5` | 次级蓝 |
| `colors::opencode::highlight` | `#9d7cd8` | 紫 |

另有 `colors::minimal`（简洁 16 色）和 `colors::light`（浅色主题）。

## text_utils UTF-8 工具

所有 UTF-8 相关操作集中管理，消除代码重复：

| 函数 | 说明 |
|------|------|
| `is_wide_char(c)` | 是否为 CJK 宽字符 |
| `char_width(c)` | 字符显示宽度（1 或 2） |
| `string_width(utf8)` | 字符串显示宽度 |
| `decode_utf8(str, i)` | 解码单字符，推进索引 |
| `encode_utf8(cp)` | 码点编码为 UTF-8 |
| `to_utf32(utf8)` / `to_utf8(utf32)` | 编码转换 |
| `truncate_utf8(str, max_width)` | 按宽度截断 |
| `utf8_char_length(lead)` | 首字节猜测字符长度 |

## terminal_ui_manager 终端管理器

单例类，统一管理终端环境：

| 方法 | 说明 |
|------|------|
| `instance()` | 获取单例 |
| `initialize(config)` | 初始化终端 |
| `shutdown()` | 关闭终端（恢复原始模式） |
| `create_canvas(w, h)` / `create_canvas(size)` | 创建画布 |
| `create_full_screen_canvas()` | 全屏画布 |
| `enable_raw_mode()` / `disable_raw_mode()` | 终端原始模式管理（消除 6 处重复，显式启用鼠标输入） |
| `read_key()` / `read_key_nowait()` / `kbhit()` | 按键读取（方向键/功能键统一映射） |
| `poll_event_nowait()` | 统一输入事件轮询（按键/鼠标），交互控件优先使用 |
| `read_mouse_nowait()` | 读取暂存的鼠标事件 |
| `get_terminal_width()` / `get_terminal_height()` | 终端尺寸 |

## control 交互控件

### 统一控件体系（control/widget.h + control/widgets.h + control/mixin/）

`terminal_widget` 采用 **Mixin 组合 + CRTP** 架构，与 Window UI 的 `control_base` 对齐，
职责拆分（`control/mixin/`，对齐 Window `control/mixin/`）：

```
terminal_widget
  ├─ property_mixin     基础属性：text/name/bounds/visible/enabled/focused
  ├─ style_mixin        样式管理：背景色/文本色/边框（命名对齐 Window）
  ├─ layout_mixin       布局响应：stretch_mode/anchor/on_parent_resize
  ├─ event_handler      按键处理（终端唯一输入源）
  ├─ hierarchy_mixin    层级结构：children()（terminal_widget 真实持有子列表）
  └─ animation_mixin    帧驱动动画（tween 容器统一推进）
```

属性 API 命名与 Window 完全对齐（`set_text/get_text`、`set_position/get_x/get_y`、
`set_size/get_width/get_height`、`set_bounds/get_bounds`、`set_visible/is_visible`、
`set_enabled/is_enabled`、`set_focused/is_focused`、`set_background_color/set_text_color`），
便于跨端控件迁移与统一认知。控件集：

### 基础控件

| 控件 | 类 | 说明 |
|------|----|----|
| 面板/容器 | `terminal_panel` | 可选边框+标题，absolute/vertical/horizontal 布局，递归渲染子控件 |
| 标签 | `terminal_label` | 单行/多行文本，对齐 |
| 按钮 | `terminal_button` | 按下动画，`on_click` 回调 |
| 复选框 | `terminal_checkbox` | 勾选动画，`on_change` 回调 |
| 进度条 | `terminal_progress_bar` | 数值平滑过渡动画 |
| 滑块 | `terminal_slider` | 左右调节，`on_change` 回调 |
| 下拉 | `terminal_dropdown` | 选项列表，展开动画 |
| 状态栏 | `terminal_status_bar` | 底部文本 |
| 文本输入 | `terminal_text_input` | 光标/编辑键，placeholder/password |
| 列表 | `terminal_list_view` | 包装现有 `list_view` |
| 树 | `terminal_tree_view` | 包装现有 `tree_view_terminal` |

### 容器与布局控件

| 控件 | 类 | 说明 |
|------|----|----|
| 通用容器 | `terminal_container` | 无标题栏，支持滚动裁剪、自定义背景色、滚动条 |
| 分割面板 | `terminal_split_panel` | 水平/垂直分割，可拖拽分割条，支持两个子面板 |
| 滚动视图 | `terminal_scroll_view` | 内容滚动、视口裁剪、键盘导航（Page Up/Down/Home/End） |

### 菜单与编辑器控件

| 控件 | 类 | 说明 |
|------|----|----|
| 弹出菜单 | `terminal_popup_menu` | 模态弹出，支持键盘导航（Up/Down/Enter/Escape）和鼠标点击 |
| 文本编辑器 | `terminal_text_editor` | 多行编辑、光标导航、语法高亮、行号、只读模式 |

### 渲染与显示控件

| 控件 | 类 | 说明 |
|------|----|----|
| 代码渲染器 | `terminal_code_renderer` | 多语言语法高亮（C++/Python/JavaScript）、行号、滚动 |
| Markdown渲染器 | `terminal_markdown_renderer` | 标题/粗体/代码块/引用/列表/分隔线渲染 |
| 控制台输出 | `terminal_console_output` | ANSI颜色、环形缓冲、时间戳、日志级别、搜索高亮 |

### 国际化控件

| 控件 | 类 | 说明 |
|------|----|----|
| 国际化标签 | `terminal_i18n_label` | 键值翻译、参数化翻译、语言切换自动更新 |

### text_input — 文本输入

| 引脚 | 说明 |
|------|------|
| 文本编辑 | 插入/删除/光标移动/Home/End |
| 密码模式 | `password_mode=true`，字符替换为 `*` |
| 验证器 | `validator` 回调过滤输入 |
| 最大长度 | `max_length` 限制 |
| 占位符 | `placeholder` 空态提示 |
| 回调 | `on_change` / `on_complete` |
| 光标闪烁 | `cursor_blink_interval_ms` 控制闪烁频率，差异渲染只重绘光标单元格 |
| 相对坐标渲染 | `run()` 局部画布以 area_ 左上角为原点作图，再由 `render_at` 定位到屏幕 |
| 鼠标点击定位 | `handle_mouse()` 支持左键点击定位光标，屏幕坐标自动换算到字符位置 |

> **与 Window UI API 对齐**：终端 `text_input` 也实现了 `get_text()` / `set_text()` 接口，
> 与 Window UI v3.0 的 `control_base` 虚函数签名保持一致，便于跨平台控件迁移。

### interactive_menu — 交互式菜单

| 功能 | 说明 |
|------|------|
| 方向键导航 | 上/下/PageUp/PageDown/Home/End |
| Tab 焦点切换 | 表单控件间 Tab 键切换输入焦点 |
| 禁用项 | 自动跳过 `enabled=false` 的项 |
| 数字快捷键 | `1`-`9` 直接选中选项 |
| 滚动 | 超出可视区自动滚屏 |
| 背景色自定义 | `set_background_color(bg)` 方法 |
| 标题/副标题/页脚 | 自定义文本 |
| 画布复用 | 成员 canvas 跨帧差异渲染，移动高亮仅重绘变化行 |
| 非阻塞统一事件轮询 | `poll_event_nowait()` 统一分发按键/鼠标 + 短休眠，可实时响应终端 resize |
| 鼠标交互 | 悬停高亮（`MOUSE_MOVED`→移动选中）、左键点击激活、右键取消（返回）、滚轮滚动 |

## theme 主题系统（theme.h）

`terminal_theme_manager` 全局单例，运行时切换主题，与 Window UI 的 `theme_manager` 用法一致：

```cpp
terminal_theme_manager::instance().set_theme(terminal_palette::ocean());
terminal_theme_manager::instance().set_theme_by_name("monokai");
```

内置主题：`opencode`（默认）/ `minimal` / `light` / `ocean`（深海蓝）/ `monokai`。
控件渲染默认从 `palette()` 取色，可通过 `set_theme_override()` 覆盖单个控件。

## animation 动画系统（animation.h）

帧驱动动画，控件在 `update(delta_ms)` 中推进：

```cpp
// 缓动函数
float v = apply_easing(easing::ease_out_back, t);

// 数值补间（进度条/滑块/按下动画等）
tween tw;
tw.start(0.0f, 1.0f, 200.0f, easing::ease_in_out);
if (tw.update(16)) { ... }   // 仍在运行
float x = tw.value();
```

内置缓动：`linear / ease_in / ease_out / ease_in_out / ease_out_back / bounce`。
按钮按下、勾选、进度平滑、滑块平滑、下拉展开均已接入。

## HTML 控件文本解析（html/terminal_html.h）

将统一控件树（ui::widget）翻译为终端控件树，支持把**编写为 window 的布局**解析为终端 UI：

```cpp
#include <UI/Terminal/html/terminal_html.h>
#include <UI/Widget/widget_tree.h>
using namespace ui::terminal::html;

// 一份 window 写法的布局 -> 显式解析为终端 UI
auto result = load_terminal(R"(
    <window width="80" height="24" theme="ocean">
        <panel id="main" title="主面板">
            <button id="ok" text="确定" x="2" y="2" width="10" height="3"/>
            <text-input id="cmd" placeholder="输入..." x="2" y="5" width="40" height="1"/>
        </panel>
    </window>
)", ui_target::terminal);

if (result.ok()) {
    terminal_document doc = std::move(result.value());
    canvas cvs(doc.width, doc.height);
    doc.render(cvs);               // 渲染整棵控件树
    doc.handle_key('\t');          // Tab 切换焦点
    doc.find_as<terminal_button>("ok")->set_on_click([](){ /* ... */ });
}
```

- 根标签 `<window>` / `<terminal>` / `<panel>` / `<container>` 均可作为根；
- 支持 `theme`、`layout`、`border`、`border-style` 等面板属性；
- 控件属性：`id/text/x/y/width/height/visible/enabled/bg-color/text-color`
  与控件特有属性（`checked/value/min/max/step/items/selected/placeholder/password`）；
- 使用需链接 `mylib_parser`（HTML -> DOM -> 统一控件树，通常经 `mylib_ui_core` 传递）。

### 可视化验证

终端是文本渲染，"可视化验证"以**文本快照**形式提供（对齐 Window 已移除的旧 `test_ui_html_visual`）：

- `tests/ui/test_terminal_html_visual.cpp`：把 window 写法布局解析为终端 UI 并渲染到离屏
  canvas，序列化为文本快照输出（跳过宽字符第二格占位，保持 CJK 文本连续），
  断言关键内容 / 主题切换 / 布局一致（3 项，CTest 默认执行）；
- `examples/visual_terminal_html.cpp`：非交互可视化验证程序 —— ANSI 真彩渲染到终端 +
  文本快照 + `--theme opencode|ocean|monokai` 主题切换：

```bash
# 终端 UI HTML 解析可视化验证（文本快照测试）
tests/release/ui/test_terminal_html_visual.exe

# 可视化验证程序（真彩渲染 + 快照 + 主题）
build/examples/Release/example_terminal_html_visual.exe
build/examples/Release/example_terminal_html_visual.exe --theme ocean
```

快照示例（`window` 布局 -> 终端 UI）：

```
╭─主面板───────────────────────────────────────────────────╮
│ HTML 布局可视化                                          │
│ ▀▀▀▀▀▀▀▀▀▀  ▀▀▀▀▀▀▀▀▀▀                                   │
│           █           █                                  │
│    确定   █    取消   █                                  │
│           █           █                                  │
│                                                          │
│                                                          │
│ ██████████████████60%███░░░░░░░░░░░░░░░░                 │
│                                                          │
│                                                          │
 就绪
```

## 示例程序

```bash
# 逻辑单元测试（8 组断言）
# 源文件: examples/test_terminal_ui.cpp
build/examples/Debug/test_terminal_ui.exe

# 可视化展示（渲染到终端，演示所有绘制原语）
# 源文件: examples/demo_terminal_ui.cpp
build/examples/Debug/demo_terminal_ui.exe
```

## 新控件使用示例

### 通用容器 (terminal_container)

```cpp
terminal_container container;
container.set_bounds({0, 0, 80, 20});
container.set_content_height(100);  // 设置内容高度
container.set_bg_color(colors::opencode::input_bg);

// 添加子控件
auto label = std::make_shared<terminal_label>(rect{0, 0, 20, 1});
label->set_text("Scrollable content");
container.add_child(label);

// 渲染
container.render(cvs);

// 滚动控制
container.scroll_down(5);
container.scroll_to_top();
```

### 分割面板 (terminal_split_panel)

```cpp
terminal_split_panel panel;
panel.set_bounds({0, 0, 80, 24});
panel.set_direction(terminal_split_panel::split_direction::vertical);
panel.set_split_ratio(0.4f);  // 左侧占40%

auto left = std::make_shared<terminal_panel>(rect{0, 0, 30, 22});
left->set_title("文件浏览器");
auto right = std::make_shared<terminal_panel>(rect{33, 0, 45, 22});
right->set_title("编辑器");

panel.set_first_panel(left.get());
panel.set_second_panel(right.get());
panel.render(cvs);
```

### 弹出菜单 (terminal_popup_menu)

```cpp
terminal_popup_menu menu;
menu.add_item("新建", []() { /* 新建文件 */ }, "Ctrl+N");
menu.add_item("打开", []() { /* 打开文件 */ }, "Ctrl+O");
menu.add_separator();
menu.add_item("保存", []() { /* 保存文件 */ }, "Ctrl+S");

// 在鼠标位置显示菜单
menu.show(mouse_x, mouse_y);
menu.render(cvs);

// 处理键盘事件
if (key == key::up) menu.select_prev();
if (key == key::enter) menu.activate_selected();
```

### 文本编辑器 (terminal_text_editor)

```cpp
terminal_text_editor editor;
editor.set_bounds({0, 0, 60, 20});
editor.set_text("#include <iostream>\n\nint main() {\n    return 0;\n}");
editor.set_highlight_language(highlight_language::cpp);
editor.set_show_line_numbers(true);

// 渲染
editor.render(cvs);

// 处理键盘事件
editor.handle_key(key_code);
```

### 代码渲染器 (terminal_code_renderer)

```cpp
terminal_code_renderer renderer;
renderer.set_bounds({0, 0, 70, 15});
renderer.set_code(R"(
#include <iostream>
#include <vector>

int main() {
    std::vector<int> nums = {1, 2, 3, 4, 5};
    for (int n : nums) {
        std::cout << n << " ";
    }
    return 0;
})", code_language::cpp);

renderer.set_show_line_numbers(true);
renderer.render(cvs);
```

### 控制台输出 (terminal_console_output)

```cpp
terminal_console_output console;
console.set_bounds({0, 0, 80, 10});
console.set_show_timestamps(true);
console.set_auto_scroll(true);

// 添加日志
console.append("系统启动", log_level::info);
console.append("连接数据库...", log_level::info);
console.append("连接成功", log_level::success);
console.append("警告：内存使用率 85%", log_level::warning);
console.append("错误：文件未找到", log_level::error);

// 搜索高亮
console.set_search_query("错误");

console.render(cvs);
```

> **自动滚动修复（2026-08-26）**：`append()` 增加新行后，若 `auto_scroll_` 开启，先在
> `scroll_to_bottom()` **之前**调用 `scroll_.set_content_height(lines_.size())` 同步内容高度。
> 否则 `scroll_to_bottom` 会基于 append 前的**旧** `content_height_`（该值仅在 render 循环的
> `update()` 阶段才被刷新）计算贴底偏移——追加行数越多滚动偏移越偏低，auto_scroll 停在历史/中间
> 位置、最新行不在视口内（ai_cli 前端"实时日志"区滚动不正确；后台日志页因增量小、视口大不明显）。

### 国际化标签 (terminal_i18n_label)

```cpp
terminal_i18n_label label;
label.set_bounds({0, 0, 30, 3});

// 使用翻译键
label.set_i18n_key("welcome_message");

// 或设置直接文本
label.set_text("直接文本");

// 参数化翻译
label.set_param("name", "用户");
label.set_i18n_key("hello_user");

label.render(cvs);
```

## 设计说明

1. **纯头文件**：所有模板/内联函数，无需编译链接
2. **双缓冲差异渲染**：仅输出变化单元格区段，配合屏幕归属协调消除多画布叠加残留，减少终端 I/O 与闪烁
3. **全局背景色**：通过 `ansi::reset` 重定向实现统一底色，无需逐个细胞设置
4. **无 `print.hpp` 依赖**：终端 UI 不依赖项目重日志系统
5. **ai_cli 集成**：`ui_mode.h`（位于 `include/AI/network/Compatible/`）利用 Terminal UI 实现了
   10 个命令的交互式主菜单 + 参数表单，无参数启动 `ai_cli` 自动进入 UI 模式，
   支持方向键导航、Tab 切换表单焦点、数字快捷键快速选择。
   详见 `include/AI/network/Compatible/ui_mode.h`。

## 更新记录

- **v3.11.1 (2026-08-26)**：修复 `terminal_console_output` 自动滚动偏移偏低
  - `append()` 在 `scroll_to_bottom()` 之前先 `scroll_.set_content_height(lines_.size())`，
    避免贴底基于刷新的旧 `content_height_`（`update()` 才刷新），使 ai_cli 前端"实时日志"区
    始终停在最新行（后台日志页增量小、视口大，此前不明显）
- **v3.11.0 (2026-08-23)**：补全缺失核心控件（9 个新控件）
  - **容器与布局控件**：
    - `terminal_container`：通用容器，支持滚动裁剪、自定义背景色、滚动条
    - `terminal_split_panel`：分割面板，水平/垂直分割，可拖拽分割条
    - `terminal_scroll_view`：滚动视图，带滚动条和键盘导航
  - **菜单与编辑器控件**：
    - `terminal_popup_menu`：弹出菜单，支持键盘/鼠标选择
    - `terminal_text_editor`：文本编辑器，多行编辑、语法高亮、行号
  - **渲染与显示控件**：
    - `terminal_code_renderer`：代码渲染器，多语言语法高亮
    - `terminal_markdown_renderer`：Markdown渲染器，支持标题/粗体/代码块
    - `terminal_console_output`：控制台输出，ANSI颜色、环形缓冲、搜索高亮
  - **国际化控件**：
    - `terminal_i18n_label`：国际化标签，多语言支持
  - 更新 `control.h` 聚合头文件，包含所有 16 个控件
  - 新增 `test_terminal_new_controls.cpp` 单元测试
  - 新增 `test_canvas_diff.cpp` 双缓冲差异渲染验证测试
