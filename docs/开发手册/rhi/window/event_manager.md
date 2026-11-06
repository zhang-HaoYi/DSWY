# event_manager

> 模块文件：`include/rhi/window/event_manager.h`（声明） / `src/rhi/event_manager.cpp`
> 职责：定义 event_manager、listener_info、mouse_state、keyboard_state 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/window/event_manager.h` 的职责是：定义 event_manager、listener_info、mouse_state、keyboard_state 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `event_manager` | event_manager.h * @brief 事件管理系统 - 单例模式 * * 提供事件的分发、监听和移除功能 | 具体后端或调用方按接口使用 |
| `listener_info` | event_manager.h * @brief 事件管理系统 - 单例模式 * * 提供事件的分发、监听和移除功能 | 具体后端或调用方按接口使用 |
| `mouse_state` | 每个事件类型的监听器是否需要重新排序（添加/移除后置脏标记） | 具体后端或调用方按接口使用 |
| `keyboard_state` | 每个事件类型的监听器是否需要重新排序（添加/移除后置脏标记） | 具体后端或调用方按接口使用 |

设计要点：

- `event_manager`：event_manager.h * @brief 事件管理系统 - 单例模式 * * 提供事件的分发、监听和移除功能
- `listener_info`：event_manager.h * @brief 事件管理系统 - 单例模式 * * 提供事件的分发、监听和移除功能
- `mouse_state`：每个事件类型的监听器是否需要重新排序（添加/移除后置脏标记）
- `keyboard_state`：每个事件类型的监听器是否需要重新排序（添加/移除后置脏标记）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/window/event_manager.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `event.h` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |

实现文件：

- `src/rhi/event_manager.cpp`

链接目标：`mylib_rhi`。

## 3. 类型定义

### `class event_manager`

event_manager.h * @brief 事件管理系统 - 单例模式 * * 提供事件的分发、监听和移除功能

无公开字段。

### `struct listener_info`

event_manager.h * @brief 事件管理系统 - 单例模式 * * 提供事件的分发、监听和移除功能

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `callback` | `event_callback` | `见定义` | 未提供说明 |
| `priority` | `int` | `0` | 未提供说明 |
| `id` | `listener_id` | `见定义` | 未提供说明 |

### `struct mouse_state`

每个事件类型的监听器是否需要重新排序（添加/移除后置脏标记）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `x` | `int` | `0` | 未提供说明 |
| `y` | `int` | `0` | 未提供说明 |
| `buttons` | `bool buttons[5]` | `见定义` | 未提供说明 |

### `struct keyboard_state`

每个事件类型的监听器是否需要重新排序（添加/移除后置脏标记）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `keys` | `bool keys[512]` | `见定义` | 未提供说明 |

## 4. API 参考

### `event_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `if (event.get_type() == event_type::quit)` | event.get_type() =: event.get_type() = = event_type::quit | `构造` | 未提供说明 |
| `bool remove_listener(listener_id id)` | id: listener_id | `bool` | 未提供说明 |
| `void remove_event_listener(std::shared_ptr<event_listener> listener)` | listener: std::shared_ptr<event_listener> | `void` | 按事件类型和回调函数移除监听器 |
| `event_manager() { }` | 无 | `构造` | 未提供说明 |
| `public: static event_manager& get_instance() { static event_manager instance; return instance; }` | 无 | `public: static event_manager&` | 未提供说明 |
| `void dispatch_event(event& event) { if (!m_enabled) return; auto it = m_listeners.find(event.get_type()); if (it != m_listeners.end()) { std::vector<listener_info>& listeners = it->second; bool& dirty = m_listeners_dirty[event.get_type()]; if (dirty) { std::sort(listeners.begin(), listeners.end(), [](const listener_info& a, const listener_info& b) { return a.priority > b.priority; }); dirty = false; } for (auto& listener : listeners) { if (listener.callback(event)) { break; } } } for (auto& obj : m_event_objects) { if (obj->on_event(event)) { break; } } if (event.get_type() == event_type::quit) { m_quit_requested = true; } }` | dirty: event& event) { if (!m_enabled) return; auto it = m_listeners.find(event.get_type()); if (it != m_listeners.end()) { std::vector<listener_info>& listeners = it->second; bool& = m_listeners_dirty[event.get_type()]; if (dirty) { std::sort(listeners.begin(), listeners.end(), [](const listener_info& a, const listener_info& b) { return a.priority > b.priority; }); dirty = false; } for (auto& listener : listeners) { if (listener.callback(event)) { break; } } } for (auto& obj : m_event_objects) { if (obj->on_event(event)) { break; } } if (event.get_type() =: const listener_info& b) { return a.priority > b.priority; }); dirty = false; } for (auto& listener : listeners) { if (listener.callback(event)) { break; } } } for (auto& obj : m_event_objects) { if (obj->on_event(event)) { break; } } if (event.get_type() = = event_type::quit | `void` | 未提供说明 |
| `auto it = m_listeners.find(event.get_type())` | event.get_type(): event.get_type() | `auto it = m_listeners.` | 未提供说明 |
| `std::sort(listeners.begin(), listeners.end(), [](const listener_info& a, const listener_info& b) { return a.priority > b.priority; })` | listeners.begin(): listeners.begin(), listeners.end(): listeners.end(), [](const listener_info& a, const listener_info& b) { return a.priority > b.priority; }: [](const listener_info& a, const listener_info& b) { return a.priority > b.priority; } | `构造` | 未提供说明 |
| `listener_id add_listener(event_type type, event_callback callback, int priority = 0) { listener_id id = m_next_listener_id++; m_listeners[type].push_back({ callback, priority, id }); m_listeners_dirty[type] = true; return id; }` | type: event_type, callback: event_callback, id: int priority = 0) { listener_id = m_next_listener_id++; m_listeners[type].push_back({ callback, priority: priority, id }: id } | `listener_id` | 未提供说明 |
| `m_listeners[type].push_back({ callback, priority, id })` | callback: {, priority: priority, id }: id } | `m_listeners[type].` | 未提供说明 |
| `bool remove_listener(listener_id id) { for (auto& [type, listeners] : m_listeners) { auto it = std::remove_if(listeners.begin(), listeners.end(), [id](const listener_info& info) { return info.id == id; }); if (it != listeners.end()) { listeners.erase(it, listeners.end()); m_listeners_dirty[type] = true; return true; } } return false; }` | it: listener_id id) { for (auto& [type, listeners] : m_listeners) { auto = std::remove_if(listeners.begin(), listeners.end(): listeners.end(), [id](const listener_info& info) { return info.id == id; }); if (it !: [id](const listener_info& info) { return info.id == id; }); if (it ! = listeners.end()) { listeners.erase(it, listeners.end(): listeners.end() | `bool` | 未提供说明 |
| `auto it = std::remove_if(listeners.begin(), listeners.end(), [id](const listener_info& info) { return info.id == id; })` | listeners.begin(): listeners.begin(), listeners.end(): listeners.end(), [id](const listener_info& info) { return info.id =: [id](const listener_info& info) { return info.id = = id; } | `auto it =` | 未提供说明 |
| `listeners.erase(it, listeners.end())` | it: it, listeners.end(): listeners.end() | `listeners.` | 未提供说明 |
| `void remove_listener_by_type(event_type type, event_callback callback) { auto it = m_listeners.find(type); if (it == m_listeners.end()) return; auto& listeners = it->second; listeners.erase( std::remove_if(listeners.begin(), listeners.end(), [&callback](const listener_info& info) { return info.callback.target_type() == callback.target_type(); }), listeners.end() ); }` | type: event_type, listeners: event_callback callback) { auto it = m_listeners.find(type); if (it == m_listeners.end()) return; auto& = it->second; listeners.erase( std::remove_if(listeners.begin(), listeners.end(): listeners.end(), [&callback](const listener_info& info) { return info.callback.target_type() =: [&callback](const listener_info& info) { return info.callback.target_type() = = callback.target_type(); }), listeners.end() | `void` | 按事件类型和回调函数移除监听器 |
| `auto it = m_listeners.find(type)` | type: type | `auto it = m_listeners.` | 按事件类型和回调函数移除监听器 |
| `listeners.erase( std::remove_if(listeners.begin(), listeners.end(), [&callback](const listener_info& info) { return info.callback.target_type() == callback.target_type(); }), listeners.end() )` | std::remove_if(listeners.begin(), listeners.end(), [&callback](const listener_info& info) { return info.callback.target_type() =: std::remove_if(listeners.begin(), listeners.end(), [&callback](const listener_info& info) { return info.callback.target_type() = = callback.target_type(); }), listeners.end(): listeners.end() | `listeners.` | 按事件类型和回调函数移除监听器 |
| `return info.callback.target_type() == callback.target_type()` | ) =: ) = = callback.target_type( | `return info.callback.` | 按事件类型和回调函数移除监听器 |
| `void add_event_listener(std::shared_ptr<event_listener> listener) { m_event_objects.push_back(listener); }` | listener: std::shared_ptr<event_listener> listener) { m_event_objects.push_back( | `void` | 按事件类型和回调函数移除监听器 |
| `m_event_objects.push_back(listener)` | listener: listener | `m_event_objects.` | 按事件类型和回调函数移除监听器 |
| `void remove_event_listener(std::shared_ptr<event_listener> listener) { m_event_objects.erase( std::remove(m_event_objects.begin(), m_event_objects.end(), listener), m_event_objects.end() ); }` | std::shared_ptr<event_listener> listener) { m_event_objects.erase( std::remove(m_event_objects.begin(), m_event_objects.end(), listener): std::shared_ptr<event_listener> listener) { m_event_objects.erase( std::remove(m_event_objects.begin(), m_event_objects.end(), listener), m_event_objects.end(): m_event_objects.end() | `void` | 按事件类型和回调函数移除监听器 |
| `m_event_objects.erase( std::remove(m_event_objects.begin(), m_event_objects.end(), listener), m_event_objects.end() )` | std::remove(m_event_objects.begin(), m_event_objects.end(), listener): std::remove(m_event_objects.begin(), m_event_objects.end(), listener), m_event_objects.end(): m_event_objects.end() | `m_event_objects.` | 按事件类型和回调函数移除监听器 |
| `void set_enabled(bool enable) { m_enabled = enable; }` | enable: bool | `void` | 按事件类型和回调函数移除监听器 |
| `bool is_quit_requested() const { return m_quit_requested; }` | 无 | `bool` | 按事件类型和回调函数移除监听器 |
| `void request_quit() { m_quit_requested = true; }` | 无 | `void` | 按事件类型和回调函数移除监听器 |
| `void update_key_states() { for (int i = 0; i < 512; ++i) { m_keyboard_state.previous_keys[i] = m_keyboard_state.keys[i]; } }` | i: ) { for (int = 0; i < 512; ++i | `void` | 按事件类型和回调函数移除监听器 |
| `void set_key_state(int key, bool pressed) { if (key >= 0 && key < 512) { m_keyboard_state.keys[key] = pressed; } }` | key: int, bool pressed) { if (key >: bool pressed) { if (key > = 0 && key < 512 | `void` | 按事件类型和回调函数移除监听器 |
| `void set_mouse_state(int x, int y) { m_mouse_state.x = x; m_mouse_state.y = y; }` | x: int, y: int | `void` | 按事件类型和回调函数移除监听器 |
| `void set_mouse_button_state(mouse_button button, bool pressed) { int index = static_cast<int>(button) - 1; if (index >= 0 && index < 5) { m_mouse_state.buttons[index] = pressed; } }` | button: mouse_button, bool pressed) { int index = static_cast<int>(button) - 1; if (index >: bool pressed) { int index = static_cast<int>(button) - 1; if (index > = 0 && index < 5 | `void` | 按事件类型和回调函数移除监听器 |
| `void set_mouse_in_window(bool in_window) { m_mouse_state.in_window = in_window; }` | in_window: bool | `void` | 按事件类型和回调函数移除监听器 |
| `const mouse_state& get_mouse_state() const { return m_mouse_state; }` | 无 | `const mouse_state&` | 按事件类型和回调函数移除监听器 |
| `const keyboard_state& get_keyboard_state() const { return m_keyboard_state; }` | 无 | `const keyboard_state&` | 按事件类型和回调函数移除监听器 |
| `bool is_key_pressed(int key) const { if (key >= 0 && key < 512) { return m_keyboard_state.keys[key]; } return false; }` | int key) const { if (key >: int key) const { if (key > = 0 && key < 512 | `bool` | 按事件类型和回调函数移除监听器 |
| `bool is_key_just_pressed(int key) const { if (key >= 0 && key < 512) { return m_keyboard_state.keys[key] && !m_keyboard_state.previous_keys[key]; } return false; }` | int key) const { if (key >: int key) const { if (key > = 0 && key < 512 | `bool` | 按事件类型和回调函数移除监听器 |
| `bool is_key_just_released(int key) const { if (key >= 0 && key < 512) { return !m_keyboard_state.keys[key] && m_keyboard_state.previous_keys[key]; } return false; }` | int key) const { if (key >: int key) const { if (key > = 0 && key < 512 | `bool` | 按事件类型和回调函数移除监听器 |
| `bool is_mouse_button_pressed(mouse_button button) const { int index = static_cast<int>(button) - 1; if (index >= 0 && index < 5) { return m_mouse_state.buttons[index]; } return false; }` | mouse_button button) const { int index = static_cast<int>(button) - 1; if (index >: mouse_button button) const { int index = static_cast<int>(button) - 1; if (index > = 0 && index < 5 | `bool` | 按事件类型和回调函数移除监听器 |
| `void get_mouse_position(int& x, int& y) const { x = m_mouse_state.x; y = m_mouse_state.y; }` | x: int&, y: int& | `void` | 按事件类型和回调函数移除监听器 |
| `bool is_mouse_in_window() const { return m_mouse_state.in_window; }` | 无 | `bool` | 按事件类型和回调函数移除监听器 |
| `~event_manager() { m_listeners.clear(); m_event_objects.clear(); }` | 无 | `析构` | 按事件类型和回调函数移除监听器 |
| `m_listeners.clear()` | 无 | `m_listeners.` | 按事件类型和回调函数移除监听器 |

## 5. 行为详解

实现路径：

- `src/rhi/event_manager.cpp`

实现未使用 `false` 或 `nullptr` 作为统一失败返回；读写接口按函数签名返回统计值、句柄或 `void`。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

