# window_theme 开发手册

> 模块文件：`include/UI/Window/window_theme.h`（声明）+ `src/UI/core/window_theme.cpp`（实现）
> 职责：窗口壳主题数据（边框、阴影、透明度、自绘标题栏外观）与内置主题工厂。
> 交叉链接：[README.md](README.md)、[theme.md](./theme.md)、[window_titlebar.md](./window_titlebar.md)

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
| [theme.md](./theme.md) | 控件主题（调色板、指标） | 与本模块互补：本模块只管窗口壳 |
| [window_titlebar.md](./window_titlebar.md) | 自绘标题栏控件 | 消费 `window_titlebar_theme` 渲染按钮与背景 |

设计要点：

1. 窗口壳主题与控件主题分离，两套状态各自独立切换。
2. 主题是纯数据结构体，字段全部带默认值，工厂方法只做字段覆盖。
3. 管理器持有全局唯一活动主题，`active()` 返回引用。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/window_theme.h"
```

头文件内部相对引入：

```text
window_theme.h
└── core/ui_types.h → include/UI/Window/core/ui_types.h（color）
```

标准库依赖：`<string>`（接口签名使用）。链接目标：`mylib_ui_core`。

## 3. 类型定义

### 3.1 struct window_titlebar_theme（自绘标题栏主题）

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `enabled` | `bool` | `false` | 是否启用自绘标题栏 |
| `height` | `int` | `32` | 标题栏高度（像素） |
| `background` | `color` | `0x3366CC` | 背景色 |
| `text_color` | `color` | `0xFFFFFF` | 标题与图标配色 |
| `hover_color` | `color` | `0x3D3D3D` | 最小化/最大化按钮悬停色 |
| `pressed_color` | `color` | `0x4D4D4D` | 最小化/最大化按钮按下色 |
| `close_hover` | `color` | `0xE81123` | 关闭按钮悬停色（Win 风格红） |
| `close_pressed` | `color` | `0xC42B1C` | 关闭按钮按下色 |
| `close_text` | `color` | `0xFFFFFF` | 关闭符号配色 |
| `button_width` | `int` | `46` | 单个按钮宽度 |
| `icon_size` | `int` | `16` | 图标边长 |
| `show_icon` | `bool` | `true` | 是否绘制图标 |
| `draggable` | `bool` | `true` | 标题栏空白区是否可拖拽窗口 |
| `double_click_maximize` | `bool` | `true` | 双击切换最大化（实际由标题栏的双击间隔判定） |

### 3.2 struct window_theme（窗口壳主题）

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `borderless` | `bool` | `false` | 无边框模式 |
| `border_color` | `color` | `0x444444` | 边框色 |
| `border_width` | `int` | `1` | 边框宽度 |
| `shadow_enabled` | `bool` | `true` | 是否绘制阴影 |
| `shadow_radius` | `int` | `8` | 阴影半径 |
| `shadow_color` | `color` | `rgba(0,0,0,60)` | 阴影色 |
| `opacity` | `float` | `1.0f` | 窗口透明度 |
| `titlebar` | `window_titlebar_theme` | 见 3.1 | 自绘标题栏子主题 |
| `fade_in_duration` | `float` | `0.15f` | 淡入时长（秒） |
| `fade_out_duration` | `float` | `0.1f` | 淡出时长（秒） |

### 3.3 struct window_theme_manager（主题管理器）

| 成员 | 签名 | 说明 |
|---|---|---|
| `active` | `static window_theme& active()` | 返回全局活动主题的引用 |
| `set_active` | `static void set_active(const window_theme& theme)` | 整体替换活动主题 |
| `fluent_dark` 等 4 个工厂 | `static window_theme <name>()` | 返回内置主题的副本 |

## 4. API 参考

### 4.1 活动主题

```cpp
static window_theme& active();
static void set_active(const window_theme& theme);
```

`active()` 直接返回静态对象 `s_active` 的引用，修改它等同于修改全局主题；`set_active` 按值覆盖 `s_active`。

### 4.2 内置主题工厂

```cpp
static window_theme fluent_dark();
static window_theme fluent_light();
static window_theme material_dark();
static window_theme material_light();
```

工厂的实际覆盖值（与 `src/UI/core/window_theme.cpp` 一致）：

| 工厂 | 相对基底 | 覆盖字段 |
|---|---|---|
| `fluent_dark()` | 默认值起点 | `borderless=true`；`titlebar.enabled=true`、`height=32`、`background=0x2D1B4E`、`text_color=0xE8E0F0`、`hover_color=0x3D2860`、`pressed_color=0x4A3270`、`close_text=0xE8E0F0` |
| `fluent_light()` | `fluent_dark()` | `border_color=0xB0C4DE`、`shadow_color` alpha 降为 30、`titlebar.background=0x2B88D8`、`text_color=0xFFFFFF`、`hover_color=0x3A96E8`、`pressed_color=0x1E78C0`、`close_text=0xFFFFFF` |
| `material_dark()` | `fluent_dark()` | `titlebar.background=0x1F1F1F`、`titlebar.height=40`、`shadow_radius=12` |
| `material_light()` | `fluent_light()` | `titlebar.height=40`、`shadow_radius=12` |

## 5. 行为详解

- 结构体默认值与工厂值不同：`window_titlebar_theme::enabled` 默认 `false`，只有 `fluent_*` / `material_*` 工厂才置 `true`。用默认构造的主题不会出现自绘标题栏。
- 工厂之间是"基底 + 覆盖"关系，`fluent_light` 的未覆盖字段继承 `fluent_dark`（例如 `borderless=true`、`shadow_enabled=true`、`button_width=46`）。
- `window_theme_manager` 无加锁，活动主题是全局可变状态；多线程切换主题需要调用方自行同步。

> ⚠️ `set_active` 之后不会自动重绘已存在窗口的标题栏。已创建的窗口需要重新 `scene::init_titlebar` 或触发重绘才能看到新主题。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/window_theme.h"
#include <iostream>

using namespace ui;

int main() {
    // 1. 取内置主题
    window_theme t = window_theme_manager::fluent_light();

    // 2. 局部调整后设为活动主题
    t.titlebar.height = 36;
    window_theme_manager::set_active(t);

    // 3. 读回校验
    std::cout << window_theme_manager::active().titlebar.height << "\n";  // 36
    std::cout << window_theme_manager::active().borderless << "\n";       // 1
    return 0;
}
```

预期输出：

```text
36
1
```

> 示例未编译运行，输出按 `src/UI/core/window_theme.cpp` 的工厂实现推导。

## 8. 常见问题

**`window_theme` 和 [theme.md](./theme.md) 的 `theme_manager` 什么关系？** 两套独立状态：`theme_manager` 管控件颜色（按钮、面板等），`window_theme` 管窗口壳（边框、阴影、标题栏）。互不覆盖，需分别设置。

**为什么用默认构造的主题没有标题栏？** `window_titlebar_theme::enabled` 默认 `false`。要自绘标题栏用 `fluent_dark()` 等工厂，或手动 `t.titlebar.enabled = true`。
