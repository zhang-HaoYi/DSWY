# event

> 模块文件：`include/rhi/glfw/event.h`（声明） / 无独立 `.cpp`
> 职责：定义 event_dispatcher 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/glfw/event.h` 的职责是：定义 event_dispatcher 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `event_dispatcher` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/glfw/event.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | 无 | 本文件未直接引入其他项目头文件 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class event_dispatcher`

无公开字段。

## 4. API 参考

### `event_dispatcher`

继承关系：`public win::event_dispatcher`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void dispatch(win::event& event) override` | event: win::event& | `void` | 未提供说明 |
| `public: event_dispatcher() {}` | 无 | `public:` | 未提供说明 |
| `void dispatch(win::event& event) override { switch (event.get_type()) { case win::event_type::window_resized: if (m_window_resize_callback) { m_window_resize_callback(static_cast<win::window_resize_event&>(event)); } break; case win::event_type::window_moved: if (m_window_move_callback) { m_window_move_callback(static_cast<win::window_move_event&>(event)); } break; case win::event_type::window_close: if (m_window_close_callback) { m_window_close_callback(static_cast<win::window_close_event&>(event)); } break; case win::event_type::key_down: if (m_key_down_callback) { m_key_down_callback(static_cast<win::key_down_event&>(event)); } break; case win::event_type::key_up: if (m_key_up_callback) { m_key_up_callback(static_cast<win::key_up_event&>(event)); } break; case win::event_type::text_input: if (m_text_input_callback) { m_text_input_callback(static_cast<win::text_input_event&>(event)); } break; case win::event_type::mouse_motion: if (m_mouse_motion_callback) { m_mouse_motion_callback(static_cast<win::mouse_motion_event&>(event)); } break; case win::event_type::mouse_button_down: if (m_mouse_button_down_callback) { m_mouse_button_down_callback(static_cast<win::mouse_button_down_event&>(event)); } break; case win::event_type::mouse_button_up: if (m_mouse_button_up_callback) { m_mouse_button_up_callback(static_cast<win::mouse_button_up_event&>(event)); } break; case win::event_type::mouse_wheel: if (m_mouse_wheel_callback) { m_mouse_wheel_callback(static_cast<win::mouse_wheel_event&>(event)); } break; case win::event_type::quit: if (m_quit_callback) { m_quit_callback(static_cast<win::quit_event&>(event)); } break; default: break; } }` | win::event& event) override { switch (event.get_type()) { case win::event_type::window_resized: if (m_window_resize_callback) { m_window_resize_callback(static_cast<win::window_resize_event&>(event)); } break; case win::event_type::window_moved: if (m_window_move_callback) { m_window_move_callback(static_cast<win::window_move_event&>(event)); } break; case win::event_type::window_close: if (m_window_close_callback) { m_window_close_callback(static_cast<win::window_close_event&>(event)); } break; case win::event_type::key_down: if (m_key_down_callback) { m_key_down_callback(static_cast<win::key_down_event&>(event)); } break; case win::event_type::key_up: if (m_key_up_callback) { m_key_up_callback(static_cast<win::key_up_event&>(event)); } break; case win::event_type::text_input: if (m_text_input_callback) { m_text_input_callback(static_cast<win::text_input_event&>(event)); } break; case win::event_type::mouse_motion: if (m_mouse_motion_callback) { m_mouse_motion_callback(static_cast<win::mouse_motion_event&>(event)); } break; case win::event_type::mouse_button_down: if (m_mouse_button_down_callback) { m_mouse_button_down_callback(static_cast<win::mouse_button_down_event&>(event)); } break; case win::event_type::mouse_button_up: if (m_mouse_button_up_callback) { m_mouse_button_up_callback(static_cast<win::mouse_button_up_event&>(event)); } break; case win::event_type::mouse_wheel: if (m_mouse_wheel_callback) { m_mouse_wheel_callback(static_cast<win::mouse_wheel_event&>(event)); } break; case win::event_type::quit: if (m_quit_callback) { m_quit_callback(static_cast<win::quit_event&>(event): win::event& event) override { switch (event.get_type()) { case win::event_type::window_resized: if (m_window_resize_callback) { m_window_resize_callback(static_cast<win::window_resize_event&>(event)); } break; case win::event_type::window_moved: if (m_window_move_callback) { m_window_move_callback(static_cast<win::window_move_event&>(event)); } break; case win::event_type::window_close: if (m_window_close_callback) { m_window_close_callback(static_cast<win::window_close_event&>(event)); } break; case win::event_type::key_down: if (m_key_down_callback) { m_key_down_callback(static_cast<win::key_down_event&>(event)); } break; case win::event_type::key_up: if (m_key_up_callback) { m_key_up_callback(static_cast<win::key_up_event&>(event)); } break; case win::event_type::text_input: if (m_text_input_callback) { m_text_input_callback(static_cast<win::text_input_event&>(event)); } break; case win::event_type::mouse_motion: if (m_mouse_motion_callback) { m_mouse_motion_callback(static_cast<win::mouse_motion_event&>(event)); } break; case win::event_type::mouse_button_down: if (m_mouse_button_down_callback) { m_mouse_button_down_callback(static_cast<win::mouse_button_down_event&>(event)); } break; case win::event_type::mouse_button_up: if (m_mouse_button_up_callback) { m_mouse_button_up_callback(static_cast<win::mouse_button_up_event&>(event)); } break; case win::event_type::mouse_wheel: if (m_mouse_wheel_callback) { m_mouse_wheel_callback(static_cast<win::mouse_wheel_event&>(event)); } break; case win::event_type::quit: if (m_quit_callback) { m_quit_callback(static_cast<win::quit_event&>(event) | `void` | 未提供说明 |
| `m_window_resize_callback(static_cast<win::window_resize_event&>(event))` | static_cast<win::window_resize_event&>(event): static_cast<win::window_resize_event&>(event) | `构造` | 未提供说明 |
| `m_window_move_callback(static_cast<win::window_move_event&>(event))` | static_cast<win::window_move_event&>(event): static_cast<win::window_move_event&>(event) | `构造` | 未提供说明 |
| `m_window_close_callback(static_cast<win::window_close_event&>(event))` | static_cast<win::window_close_event&>(event): static_cast<win::window_close_event&>(event) | `构造` | 未提供说明 |
| `m_key_down_callback(static_cast<win::key_down_event&>(event))` | static_cast<win::key_down_event&>(event): static_cast<win::key_down_event&>(event) | `构造` | 未提供说明 |
| `m_key_up_callback(static_cast<win::key_up_event&>(event))` | static_cast<win::key_up_event&>(event): static_cast<win::key_up_event&>(event) | `构造` | 未提供说明 |
| `m_text_input_callback(static_cast<win::text_input_event&>(event))` | static_cast<win::text_input_event&>(event): static_cast<win::text_input_event&>(event) | `构造` | 未提供说明 |
| `m_mouse_motion_callback(static_cast<win::mouse_motion_event&>(event))` | static_cast<win::mouse_motion_event&>(event): static_cast<win::mouse_motion_event&>(event) | `构造` | 未提供说明 |
| `m_mouse_button_down_callback(static_cast<win::mouse_button_down_event&>(event))` | static_cast<win::mouse_button_down_event&>(event): static_cast<win::mouse_button_down_event&>(event) | `构造` | 未提供说明 |
| `m_mouse_button_up_callback(static_cast<win::mouse_button_up_event&>(event))` | static_cast<win::mouse_button_up_event&>(event): static_cast<win::mouse_button_up_event&>(event) | `构造` | 未提供说明 |
| `m_mouse_wheel_callback(static_cast<win::mouse_wheel_event&>(event))` | static_cast<win::mouse_wheel_event&>(event): static_cast<win::mouse_wheel_event&>(event) | `构造` | 未提供说明 |
| `m_quit_callback(static_cast<win::quit_event&>(event))` | static_cast<win::quit_event&>(event): static_cast<win::quit_event&>(event) | `构造` | 未提供说明 |
| `void on_window_resize(std::function<void(win::window_resize_event&)> callback) override { m_window_resize_callback = callback; }` | callback: std::function<void(win::window_resize_event&)> | `void` | 窗口事件回调 |
| `void on_window_move(std::function<void(win::window_move_event&)> callback) override { m_window_move_callback = callback; }` | callback: std::function<void(win::window_move_event&)> | `void` | 未提供说明 |
| `void on_window_close(std::function<void(win::window_close_event&)> callback) override { m_window_close_callback = callback; }` | callback: std::function<void(win::window_close_event&)> | `void` | 未提供说明 |
| `void on_key_down(std::function<void(win::key_down_event&)> callback) override { m_key_down_callback = callback; }` | callback: std::function<void(win::key_down_event&)> | `void` | 键盘事件回调 |
| `void on_key_up(std::function<void(win::key_up_event&)> callback) override { m_key_up_callback = callback; }` | callback: std::function<void(win::key_up_event&)> | `void` | 未提供说明 |
| `void on_text_input(std::function<void(win::text_input_event&)> callback) override { m_text_input_callback = callback; }` | callback: std::function<void(win::text_input_event&)> | `void` | 未提供说明 |
| `void on_mouse_motion(std::function<void(win::mouse_motion_event&)> callback) override { m_mouse_motion_callback = callback; }` | callback: std::function<void(win::mouse_motion_event&)> | `void` | 鼠标事件回调 |
| `void on_mouse_button_down(std::function<void(win::mouse_button_down_event&)> callback) override { m_mouse_button_down_callback = callback; }` | callback: std::function<void(win::mouse_button_down_event&)> | `void` | 未提供说明 |
| `void on_mouse_button_up(std::function<void(win::mouse_button_up_event&)> callback) override { m_mouse_button_up_callback = callback; }` | callback: std::function<void(win::mouse_button_up_event&)> | `void` | 未提供说明 |
| `void on_mouse_wheel(std::function<void(win::mouse_wheel_event&)> callback) override { m_mouse_wheel_callback = callback; }` | callback: std::function<void(win::mouse_wheel_event&)> | `void` | 未提供说明 |
| `void on_quit(std::function<void(win::quit_event&)> callback) override { m_quit_callback = callback; }` | callback: std::function<void(win::quit_event&)> | `void` | 其他事件回调 |
| `void on_drop_file(std::function<void(win::drop_file_event&)> callback) override { m_drop_file_callback = callback; }` | callback: std::function<void(win::drop_file_event&)> | `void` | 未提供说明 |
| `void on_drop_text(std::function<void(win::drop_text_event&)> callback) override { m_drop_text_callback = callback; }` | callback: std::function<void(win::drop_text_event&)> | `void` | 未提供说明 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**接口返回值如何理解？**  
按 API 表中的返回类型读取；源码未提供统一错误码。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

