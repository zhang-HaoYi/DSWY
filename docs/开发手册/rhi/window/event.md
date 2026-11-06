# event

> 模块文件：`include/rhi/window/event.h`（声明） / 无独立 `.cpp`
> 职责：定义 event、window_event、window_resize_event、window_move_event、keyboard_event 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/window/event.h` 的职责是：定义 event、window_event、window_resize_event、window_move_event、keyboard_event 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `event` | 基础事件类 | 具体后端或调用方按接口使用 |
| `window_event` | 窗口事件基类 | 具体后端或调用方按接口使用 |
| `window_resize_event` | 窗口大小变更事件 | 具体后端或调用方按接口使用 |
| `window_move_event` | 窗口移动事件 | 具体后端或调用方按接口使用 |
| `keyboard_event` | 键盘事件基类 | 具体后端或调用方按接口使用 |
| `key_down_event` | 键盘按下事件 | 具体后端或调用方按接口使用 |

设计要点：

- `event`：基础事件类
- `window_event`：窗口事件基类
- `window_resize_event`：窗口大小变更事件
- `window_move_event`：窗口移动事件

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/window/event.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `event_type`

事件类型枚举

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `window_shown` | `0` | 未提供说明 |
| `window_hidden` | `1` | 未提供说明 |
| `window_exposed` | `2` | 未提供说明 |
| `window_moved` | `3` | 未提供说明 |
| `window_resized` | `4` | 未提供说明 |
| `window_size_changed` | `5` | 未提供说明 |
| `window_minimized` | `6` | 未提供说明 |
| `window_maximized` | `7` | 未提供说明 |
| `window_restored` | `8` | 未提供说明 |
| `window_enter` | `9` | 未提供说明 |
| `window_leave` | `10` | 未提供说明 |
| `window_focus_gained` | `11` | 未提供说明 |
| `window_focus_lost` | `12` | 未提供说明 |
| `window_close` | `13` | 未提供说明 |
| `key_down` | `14` | 未提供说明 |
| `key_up` | `15` | 未提供说明 |
| `text_input` | `16` | 未提供说明 |
| `mouse_motion` | `17` | 未提供说明 |
| `mouse_button_down` | `18` | 未提供说明 |
| `mouse_button_up` | `19` | 未提供说明 |
| `mouse_wheel` | `20` | 未提供说明 |
| `quit` | `21` | 未提供说明 |
| `app_terminating` | `22` | 未提供说明 |
| `app_lowmemory` | `23` | 未提供说明 |
| `app_willenterbackground` | `24` | 未提供说明 |
| `app_didenterbackground` | `25` | 未提供说明 |
| `app_willenterforeground` | `26` | 未提供说明 |
| `app_didenterforeground` | `27` | 未提供说明 |
| `clipboard_update` | `28` | 未提供说明 |
| `drop_file` | `29` | 未提供说明 |
| `drop_text` | `30` | 未提供说明 |
| `drop_begin` | `31` | 未提供说明 |
| `drop_complete` | `32` | 未提供说明 |
| `user_event` | `33` | 未提供说明 |

### `mouse_button`

鼠标按钮枚举

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `left` | `1` | 未提供说明 |
| `middle` | `2` | 未提供说明 |
| `right` | `3` | 未提供说明 |
| `x1` | `4` | 未提供说明 |
| `x2` | `5` | 未提供说明 |

### `class event`

基础事件类

无公开字段。

### `class window_event`

窗口事件基类

无公开字段。

### `class window_resize_event`

窗口大小变更事件

无公开字段。

### `class window_move_event`

窗口移动事件

无公开字段。

### `class keyboard_event`

键盘事件基类

无公开字段。

### `class key_down_event`

键盘按下事件

无公开字段。

### `class key_up_event`

键盘释放事件

无公开字段。

### `class text_input_event`

文本输入事件

无公开字段。

### `class mouse_event`

鼠标事件基类

无公开字段。

### `class mouse_motion_event`

鼠标移动事件

无公开字段。

### `class mouse_button_event`

鼠标按钮事件基类

无公开字段。

### `class mouse_button_down_event`

鼠标按钮按下事件

无公开字段。

### `class mouse_button_up_event`

鼠标按钮释放事件

无公开字段。

### `class mouse_wheel_event`

鼠标滚轮事件

无公开字段。

### `class quit_event`

退出事件

无公开字段。

### `class window_close_event`

窗口关闭事件

无公开字段。

### `class drop_file_event`

拖放事件

无公开字段。

### `class drop_text_event`

拖放文本事件

无公开字段。

### `class user_event`

自定义事件

无公开字段。

### `class event_listener`

事件监听器接口

无公开字段。

### `class event_dispatcher`

事件分发器接口

无公开字段。

## 4. API 参考

### `event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual event_type get_type() const = 0` | 无 | `event_type` | 未提供说明 |
| `virtual const char* get_name() const = 0` | 无 | `const char*` | 未提供说明 |
| `public: virtual ~event() = default` | 无 | `public: virtual ~` | 未提供说明 |

### `window_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `window_event(int x, int y, int width, int height) : m_x(x), m_y(y), m_width(width), m_height(height)` | x: int, y: int, width: int, height: int height) : m_x(x), m_y(y), m_width(width), m_height( | `构造` | 未提供说明 |
| `public: window_event() {}` | 无 | `public:` | 未提供说明 |
| `int get_x() const { return m_x; }` | 无 | `int` | 未提供说明 |
| `int get_y() const { return m_y; }` | 无 | `int` | 未提供说明 |
| `int get_width() const { return m_width; }` | 无 | `int` | 未提供说明 |
| `int get_height() const { return m_height; }` | 无 | `int` | 未提供说明 |

### `window_resize_event`

继承关系：`public window_event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: window_resize_event(int width, int height) : window_event(0, 0, width, height) {}` | width: int, int height) : window_event(0: int height) : window_event(0, 0: 0, width: width, height: height | `public:` | 未提供说明 |
| `const char* get_name() const override { return "window_resized"; }` | 无 | `const char*` | 未提供说明 |

### `window_move_event`

继承关系：`public window_event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: window_move_event(int x, int y) : window_event(x, y, 0, 0) {}` | x: int, x: int y) : window_event(, y: y, 0: 0, 0: 0 | `public:` | 未提供说明 |
| `const char* get_name() const override { return "window_moved"; }` | 无 | `const char*` | 未提供说明 |

### `keyboard_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `int get_keycode() const` | 无 | `int` | 未提供说明 |
| `public: keyboard_event(int keycode, int scancode, int mod, bool repeat) : m_keycode(keycode), m_scancode(scancode), m_mod(mod), m_repeat(repeat) {}` | keycode: int, scancode: int, mod: int, repeat: bool repeat) : m_keycode(keycode), m_scancode(scancode), m_mod(mod), m_repeat( | `public:` | 未提供说明 |
| `int get_scancode() const { return m_scancode; }` | 无 | `int` | 未提供说明 |
| `int get_mod() const { return m_mod; }` | 无 | `int` | 未提供说明 |
| `bool is_repeat() const { return m_repeat; }` | 无 | `bool` | 未提供说明 |

### `key_down_event`

继承关系：`public keyboard_event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: key_down_event(int keycode, int scancode, int mod, bool repeat) : keyboard_event(keycode, scancode, mod, repeat) {}` | keycode: int, scancode: int, mod: int, keycode: bool repeat) : keyboard_event(, scancode: scancode, mod: mod, repeat: repeat | `public:` | 未提供说明 |
| `const char* get_name() const override { return "key_down"; }` | 无 | `const char*` | 未提供说明 |

### `key_up_event`

继承关系：`public keyboard_event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: key_up_event(int keycode, int scancode, int mod) : keyboard_event(keycode, scancode, mod, false) {}` | keycode: int, scancode: int, keycode: int mod) : keyboard_event(, scancode: scancode, mod: mod, false: false | `public:` | 未提供说明 |
| `const char* get_name() const override { return "key_up"; }` | 无 | `const char*` | 未提供说明 |

### `text_input_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: text_input_event(const std::string& text) : m_text(text) {}` | text: const std::string& text) : m_text( | `public:` | 未提供说明 |
| `const char* get_name() const override { return "text_input"; }` | 无 | `const char*` | 未提供说明 |
| `const std::string& get_text() const { return m_text; }` | 无 | `const std::string&` | 未提供说明 |

### `mouse_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `int get_x() const` | 无 | `int` | 未提供说明 |
| `public: mouse_event(int x, int y) : m_x(x), m_y(y) {}` | x: int, y: int y) : m_x(x), m_y( | `public:` | 未提供说明 |
| `int get_y() const { return m_y; }` | 无 | `int` | 未提供说明 |

### `mouse_motion_event`

继承关系：`public mouse_event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: mouse_motion_event(int x, int y, int rel_x, int rel_y) : mouse_event(x, y), m_rel_x(rel_x), m_rel_y(rel_y) {}` | x: int, y: int, rel_x: int, x: int rel_y) : mouse_event(, rel_y: y), m_rel_x(rel_x), m_rel_y( | `public:` | 未提供说明 |
| `const char* get_name() const override { return "mouse_motion"; }` | 无 | `const char*` | 未提供说明 |
| `int get_rel_x() const { return m_rel_x; }` | 无 | `int` | 未提供说明 |
| `int get_rel_y() const { return m_rel_y; }` | 无 | `int` | 未提供说明 |

### `mouse_button_event`

继承关系：`public mouse_event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `mouse_button get_button() const` | 无 | `mouse_button` | 未提供说明 |
| `public: mouse_button_event(int x, int y, mouse_button button, int clicks) : mouse_event(x, y), m_button(button), m_clicks(clicks) {}` | x: int, y: int, button: mouse_button, x: int clicks) : mouse_event(, clicks: y), m_button(button), m_clicks( | `public:` | 未提供说明 |
| `int get_clicks() const { return m_clicks; }` | 无 | `int` | 未提供说明 |

### `mouse_button_down_event`

继承关系：`public mouse_button_event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: mouse_button_down_event(int x, int y, mouse_button button, int clicks) : mouse_button_event(x, y, button, clicks) {}` | x: int, y: int, button: mouse_button, x: int clicks) : mouse_button_event(, y: y, button: button, clicks: clicks | `public:` | 未提供说明 |
| `const char* get_name() const override { return "mouse_button_down"; }` | 无 | `const char*` | 未提供说明 |

### `mouse_button_up_event`

继承关系：`public mouse_button_event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: mouse_button_up_event(int x, int y, mouse_button button, int clicks) : mouse_button_event(x, y, button, clicks) {}` | x: int, y: int, button: mouse_button, x: int clicks) : mouse_button_event(, y: y, button: button, clicks: clicks | `public:` | 未提供说明 |
| `const char* get_name() const override { return "mouse_button_up"; }` | 无 | `const char*` | 未提供说明 |

### `mouse_wheel_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: mouse_wheel_event(int wheel_x, int wheel_y) : m_wheel_x(wheel_x), m_wheel_y(wheel_y) {}` | wheel_x: int, wheel_y: int wheel_y) : m_wheel_x(wheel_x), m_wheel_y( | `public:` | 未提供说明 |
| `const char* get_name() const override { return "mouse_wheel"; }` | 无 | `const char*` | 未提供说明 |
| `int get_wheel_x() const { return m_wheel_x; }` | 无 | `int` | 未提供说明 |
| `int get_wheel_y() const { return m_wheel_y; }` | 无 | `int` | 未提供说明 |

### `quit_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: quit_event() {}` | 无 | `public:` | 未提供说明 |
| `const char* get_name() const override { return "quit"; }` | 无 | `const char*` | 未提供说明 |

### `window_close_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: window_close_event() {}` | 无 | `public:` | 未提供说明 |
| `const char* get_name() const override { return "window_close"; }` | 无 | `const char*` | 未提供说明 |

### `drop_file_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: drop_file_event(const std::string& file_path) : m_file_path(file_path) {}` | file_path: const std::string& file_path) : m_file_path( | `public:` | 未提供说明 |
| `const char* get_name() const override { return "drop_file"; }` | 无 | `const char*` | 未提供说明 |
| `const std::string& get_file_path() const { return m_file_path; }` | 无 | `const std::string&` | 未提供说明 |

### `drop_text_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: drop_text_event(const std::string& text) : m_text(text) {}` | text: const std::string& text) : m_text( | `public:` | 未提供说明 |
| `const char* get_name() const override { return "drop_text"; }` | 无 | `const char*` | 未提供说明 |
| `const std::string& get_text() const { return m_text; }` | 无 | `const std::string&` | 未提供说明 |

### `user_event`

继承关系：`public event`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `event_type get_type() const override` | 无 | `event_type` | 未提供说明 |
| `public: user_event(void* user_data) : m_user_data(user_data) {}` | user_data: void* user_data) : m_user_data( | `public:` | 未提供说明 |
| `const char* get_name() const override { return "user_event"; }` | 无 | `const char*` | 未提供说明 |
| `void* get_user_data() const { return m_user_data; }` | 无 | `void*` | 未提供说明 |

### `event_listener`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual bool on_event(event& event) = 0` | event: event& | `bool` | 未提供说明 |
| `public: virtual ~event_listener() = default` | 无 | `public: virtual ~` | 未提供说明 |

### `event_dispatcher`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual void dispatch(event& event) = 0` | event: event& | `void` | 未提供说明 |
| `virtual void on_window_resize(std::function<void(window_resize_event&)> callback) = 0` | callback: std::function<void(window_resize_event&)> | `void` | 窗口事件回调 |
| `virtual void on_window_move(std::function<void(window_move_event&)> callback) = 0` | callback: std::function<void(window_move_event&)> | `void` | 未提供说明 |
| `virtual void on_window_close(std::function<void(window_close_event&)> callback) = 0` | callback: std::function<void(window_close_event&)> | `void` | 未提供说明 |
| `virtual void on_key_down(std::function<void(key_down_event&)> callback) = 0` | callback: std::function<void(key_down_event&)> | `void` | 键盘事件回调 |
| `virtual void on_key_up(std::function<void(key_up_event&)> callback) = 0` | callback: std::function<void(key_up_event&)> | `void` | 未提供说明 |
| `virtual void on_text_input(std::function<void(text_input_event&)> callback) = 0` | callback: std::function<void(text_input_event&)> | `void` | 未提供说明 |
| `virtual void on_mouse_motion(std::function<void(mouse_motion_event&)> callback) = 0` | callback: std::function<void(mouse_motion_event&)> | `void` | 鼠标事件回调 |
| `virtual void on_mouse_button_down(std::function<void(mouse_button_down_event&)> callback) = 0` | callback: std::function<void(mouse_button_down_event&)> | `void` | 未提供说明 |
| `virtual void on_mouse_button_up(std::function<void(mouse_button_up_event&)> callback) = 0` | callback: std::function<void(mouse_button_up_event&)> | `void` | 未提供说明 |
| `virtual void on_mouse_wheel(std::function<void(mouse_wheel_event&)> callback) = 0` | callback: std::function<void(mouse_wheel_event&)> | `void` | 未提供说明 |
| `virtual void on_quit(std::function<void(quit_event&)> callback) = 0` | callback: std::function<void(quit_event&)> | `void` | 其他事件回调 |
| `virtual void on_drop_file(std::function<void(drop_file_event&)> callback) = 0` | callback: std::function<void(drop_file_event&)> | `void` | 未提供说明 |
| `virtual void on_drop_text(std::function<void(drop_text_event&)> callback) = 0` | callback: std::function<void(drop_text_event&)> | `void` | 未提供说明 |
| `public: virtual ~event_dispatcher() = default` | 无 | `public: virtual ~` | 未提供说明 |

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

