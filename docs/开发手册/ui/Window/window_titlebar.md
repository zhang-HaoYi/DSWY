# window_titlebar 开发手册

> 模块文件：`include/UI/Window/window_titlebar.h`（声明）+ `src/ui_core/window_titlebar.cpp`（实现）
> 职责：跨平台自绘标题栏控件，负责窗口拖拽、双击最大化、最小化/最大化/关闭按钮与无边框窗口边缘缩放。
> 交叉链接：[README.md](README.md)、[window_theme.md](./window_theme.md)、[window_context.md](./window_context.md)、[control/base.md](./control/base.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [window_theme.md](./window_theme.md) | 标题栏外观数据 | 提供 `window_titlebar_theme`（高度、配色、按钮宽度） |
| [window_context.md](./window_context.md) | 窗口属性委托 | 拖拽、缩放、关闭通过它落到原生窗口 |
| [scene.md](./scene.md) | 场景 | 创建本控件（`init_titlebar`）、渲染与事件分发时排在控件之前 |
| [control/base.md](./control/base.md) | 控件基类 | 本类继承 `control_base`，复用 bounds 与可见性开关 |

设计要点：

1. 控件类型是 `control_type::custom`，字体取 `font_manager` 的默认字体，不参与主题控件体系。
2. 按钮命中区、拖拽区、缩放边缘全部按 bounds 与主题宽度计算，主题改变后无需重建控件。
3. 事件处理只依赖 `ui_event` 的鼠标部分，坐标系是窗口相对坐标；缩放过程改用 SDL 全局鼠标坐标，避免窗口移动造成的坐标反馈循环。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/window_titlebar.h"
```

头文件内部相对引入：

```text
window_titlebar.h
├── window_id.h、window_theme.h（本目录）
├── control/base.h → include/UI/Window/control/base.h
├── core/ui_types.h、core/font_manager.h
└── <string>
```

实现文件额外依赖 SDL2（`SDL_GetGlobalMouseState`）、`core/text_metrics.h`（标题截断测量）、`message/print.hpp`（日志）、`window_context.h`、`window_manager.h`。链接目标：`mylib_ui_core`。

## 3. 类型定义

本模块只有一个类 `window_titlebar`，无独立枚举。按钮与拖拽的内部状态（私有）：

| 状态 | 含义 |
|---|---|
| `m_hover_*` / `m_pressed_*` | 三个按钮的悬停与按下标志 |
| `m_hover_titlebar` | 鼠标在标题栏空白区（不含按钮） |
| `m_dragging`、`m_drag_offset_*` | 窗口拖拽状态与按下点偏移 |
| `m_resizing`、`m_resize_edge` | 边缘缩放状态与边缘位掩码（1 左、2 右、4 上、8 下） |
| `m_maximized`、`m_restore_*` | 最大化状态与还原用的窗口 rect |
| `m_icon_surface` | `SDL_Surface*`，以 `void*` 保存以避免头文件依赖 SDL2 |

## 4. API 参考

### 4.1 覆写的控件接口

```cpp
control_type get_type() const override;              // 恒返回 control_type::custom
void render(ui_renderer* renderer) override;
bool handle_event(ui_event& e) override;
ui_font* get_font() const override;                  // font_manager 默认字体
```

### 4.2 配置接口

```cpp
void set_theme(const window_titlebar_theme& theme);
void set_title(const std::string& title);
int height() const;
void set_window_id(window_id id);
void set_window_context(window_context* ctx);
void set_icon(void* surface);
```

| 方法 | 说明 |
|---|---|
| `set_theme` | 保存主题副本；按钮区宽度取 `theme.button_width`，高度取 `theme.height` |
| `set_title` | 保存标题文本，渲染时按可用宽度截断 |
| `height()` | 返回 `m_theme.height`，供布局计算"标题栏之下"的视口 |
| `set_window_id` | 保存窗口 ID，关闭时传给 `window_manager` |
| `set_window_context` | 设置窗口上下文指针（不持有所有权），拖拽/缩放/关闭都靠它 |
| `set_icon` | 设置图标 `SDL_Surface*`（`nullptr` 时不绘制图标） |

`render` 流程（与实现一致）：① 渲染器为空或不可见直接返回；② `update_button_rects` 重算按钮区（关闭按钮贴右缘，最大化、最小化依次向左，图标在 `x+8`）；③ 依次绘制背景、图标（`show_icon` 且 surface 非空）、标题、最小化、最大化、关闭按钮。

## 5. 行为详解

### 5.1 标题文本截断

标题起点在图标右侧 8px（无图标时为 bounds.x + 8），可用宽度到最小化按钮左侧 8px。超宽时逐字符移除到 `text + "..."` 能放下为止，再追加 `...`（与实现一致）。

### 5.2 事件处理（`handle_event`）

非鼠标事件、不可见或禁用状态一律返回 `false`。鼠标事件按下表分支：

| 事件 | 命中情形 | 行为 | 返回值 |
|---|---|---|---|
| `mouse_motion` | 缩放中 | 用全局鼠标坐标算增量，按边缘位调整 x/y/w/h；宽高都大于 100 时 `set_position` + `set_size` + `scene.on_resize` | `true` |
| `mouse_motion` | 常态 | 更新三个按钮与空白区 hover 标志；拖拽中按偏移移动窗口 | 关闭 hover 变化时 `true`，否则 `false` |
| `mouse_button_down`（左键） | 按钮区 | 置对应 pressed 标志 | `true` |
| `mouse_button_down`（左键） | 标题栏空白区 | 300ms 内两次按下切换最大化，否则 `start_drag` | `true` |
| `mouse_button_down`（左键） | 标题栏外、无边框窗口的边缘（左/右/下 10px 热区） | 记录缩放起点与边缘掩码，进入缩放 | `true` |
| `mouse_button_down`（右键） | 标题栏空白区 | `show_system_menu`（当前实现只打日志，菜单未实现） | `true` |
| `mouse_button_up`（左键） | 之前处于拖拽或按钮按下 | 触发关闭/最小化/最大化切换，清空状态 | `true` |
| `mouse_button_up`（左键） | 未参与交互 | 放行给控件层 | `false` |

关闭、最小化、最大化三个动作只在"按下与抬起都落在同一按钮"时触发。

> ⚠️ `mouse_button_up` 只在标题栏参与过交互（拖拽或按钮按下）时才消费。内容区按钮能否收到抬起事件依赖这一点，改动此逻辑会让所有 `on_click` 失效。

### 5.3 最大化与还原

`on_maximize_toggle`：进入最大化前把当前位置与尺寸存入 `m_restore_*`，然后 `set_fullscreen(m_maximized)`；还原时显式 `set_position(m_restore_x, m_restore_y)` 并 `on_resize(m_restore_w, m_restore_h)`，不依赖 SDL 的 FULLSCREEN_DESKTOP 内部行为。未绑定 `window_context` 时只翻转 `m_maximized` 标志。

### 5.4 缩放边缘

`handle_event` 的边缘热区是 10px，只检测左（1）、右（2）、下（8）三边，上边缘由标题栏自身处理。内部还有一个 `hit_test_resize`（热区 6px，含上边缘 4），当前事件路径未使用它，两者口径不同。

### 5.5 关闭

`on_close` 依次调 `window_context::on_close()`（内部已 `close_window`）与 `window_manager::close_window(m_window_id)`。`close_window` 对已移除的 ID 静默返回，因此重复调用无副作用。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/scene.h"
#include "UI/Window/window_theme.h"

using namespace ui;

void attach_titlebar(scene& sc, window_context* ctx) {
    // 1. 取带标题栏的窗口主题
    window_theme wt = window_theme_manager::fluent_dark();

    // 2. 创建标题栏（bounds 宽度取场景宽度，高度取主题值）
    sc.init_titlebar(wt, "My Window", ctx);

    // 3. 需要图标时自行传入 SDL_Surface*
    if (auto* tb = sc.get_titlebar()) {
        tb->set_icon(nullptr);
    }
}
```

预期输出：无（标题栏在渲染帧中绘制）。

> 示例未编译运行，调用序列按 `src/ui_core/window_titlebar.cpp` 与 `scene.h` 推导。

## 8. 常见问题

**双击标题栏没反应？** 双击判定是两次左键按下间隔 0 到 300ms（`std::chrono::steady_clock`），且两次都落在标题栏空白区（不含按钮）。主题字段 `double_click_maximize` 目前不参与判定，见 [window_theme.md](./window_theme.md)。

**右键标题栏的系统菜单在哪？** `show_system_menu` 是占位实现，只打印日志（还原/移动/大小/最小化/最大化/关闭菜单项尚未实现）。
