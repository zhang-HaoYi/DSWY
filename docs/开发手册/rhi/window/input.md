# input

> 模块文件：`include/rhi/window/input.h`（声明） / 无独立 `.cpp`
> 职责：定义 keyboard、mouse 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/window/input.h` 的职责是：定义 keyboard、mouse 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `keyboard` | 键盘工具类 | 具体后端或调用方按接口使用 |
| `mouse` | 鼠标工具类 | 具体后端或调用方按接口使用 |

设计要点：

- `keyboard`：键盘工具类
- `mouse`：鼠标工具类

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/window/input.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `event.h` | 由源码声明引入 |
| `#include` | `event_manager.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class keyboard`

键盘工具类

无公开字段。

### `class mouse`

鼠标工具类

无公开字段。

## 4. API 参考

### `keyboard`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static bool is_just_pressed(int key)` | key: int | `bool` | 检查按键是否刚刚按下 |
| `public: static bool is_pressed(int key) { return g_event_manager.is_key_pressed(key); }` | key: int key) { return g_event_manager.is_key_pressed( | `public: static bool` | 检查按键是否按下 |
| `return g_event_manager.is_key_pressed(key)` | key: key | `return g_event_manager.` | 未提供说明 |
| `static bool is_just_pressed(int key) { return g_event_manager.is_key_just_pressed(key); }` | key: int key) { return g_event_manager.is_key_just_pressed( | `bool` | 检查按键是否刚刚按下 |
| `return g_event_manager.is_key_just_pressed(key)` | key: key | `return g_event_manager.` | 未提供说明 |
| `static bool is_just_released(int key) { return g_event_manager.is_key_just_released(key); }` | key: int key) { return g_event_manager.is_key_just_released( | `bool` | 检查按键是否刚刚释放 |
| `return g_event_manager.is_key_just_released(key)` | key: key | `return g_event_manager.` | 未提供说明 |
| `static bool is_shift_pressed() { return is_pressed(304) \|\| is_pressed(303); }` | ) { return is_pressed(304) \|\| is_pressed(303: ) { return is_pressed(304) \|\| is_pressed(303 | `bool` | 检查Shift键是否按下 |
| `return is_pressed(304) \|\| is_pressed(303)` | 304) \|\| is_pressed(303: 304) \|\| is_pressed(303 | `return` | 未提供说明 |
| `static bool is_ctrl_pressed() { return is_pressed(306) \|\| is_pressed(305); }` | ) { return is_pressed(306) \|\| is_pressed(305: ) { return is_pressed(306) \|\| is_pressed(305 | `bool` | 检查Ctrl键是否按下 |
| `return is_pressed(306) \|\| is_pressed(305)` | 306) \|\| is_pressed(305: 306) \|\| is_pressed(305 | `return` | 未提供说明 |
| `static bool is_alt_pressed() { return is_pressed(308) \|\| is_pressed(307); }` | ) { return is_pressed(308) \|\| is_pressed(307: ) { return is_pressed(308) \|\| is_pressed(307 | `bool` | 检查Alt键是否按下 |
| `return is_pressed(308) \|\| is_pressed(307)` | 308) \|\| is_pressed(307: 308) \|\| is_pressed(307 | `return` | 未提供说明 |

### `mouse`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static bool is_button_pressed(mouse_button button)` | button: mouse_button | `bool` | 检查鼠标按钮是否按下 |
| `public: static void get_position(int& x, int& y) { g_event_manager.get_mouse_position(x, y); }` | x: int&, x: int& y) { g_event_manager.get_mouse_position(, y: y | `public: static void` | 获取鼠标位置 |
| `g_event_manager.get_mouse_position(x, y)` | x: x, y: y | `g_event_manager.` | 未提供说明 |
| `static bool is_button_pressed(mouse_button button) { return g_event_manager.is_mouse_button_pressed(button); }` | button: mouse_button button) { return g_event_manager.is_mouse_button_pressed( | `bool` | 检查鼠标按钮是否按下 |
| `return g_event_manager.is_mouse_button_pressed(button)` | button: button | `return g_event_manager.` | 未提供说明 |
| `static bool is_in_window() { return g_event_manager.is_mouse_in_window(); }` | ) { return g_event_manager.is_mouse_in_window(: ) { return g_event_manager.is_mouse_in_window( | `bool` | 检查鼠标是否在窗口内 |
| `return g_event_manager.is_mouse_in_window()` | 无 | `return g_event_manager.` | 未提供说明 |
| `static bool is_left_pressed() { return is_button_pressed(mouse_button::left); }` | left: ) { return is_button_pressed(mouse_button:: | `bool` | 检查左键是否按下 |
| `return is_button_pressed(mouse_button::left)` | left: mouse_button:: | `return` | 未提供说明 |
| `static bool is_middle_pressed() { return is_button_pressed(mouse_button::middle); }` | middle: ) { return is_button_pressed(mouse_button:: | `bool` | 检查中键是否按下 |
| `static bool is_right_pressed() { return is_button_pressed(mouse_button::right); }` | right: ) { return is_button_pressed(mouse_button:: | `bool` | 检查右键是否按下 |
| `static bool is_x1_pressed() { return is_button_pressed(mouse_button::x1); }` | x1: ) { return is_button_pressed(mouse_button:: | `bool` | 检查X1键是否按下 |
| `static bool is_x2_pressed() { return is_button_pressed(mouse_button::x2); }` | x2: ) { return is_button_pressed(mouse_button:: | `bool` | 检查X2键是否按下 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

