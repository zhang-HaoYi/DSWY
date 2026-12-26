# window_context 开发手册

> 模块文件：`include/UI/Window/window_context.h`（声明）+ `src/UI/core/window_context.cpp`（实现）
> 职责：单窗口全状态容器，持有窗口适配器、场景、独立事件队列、焦点/悬停控件与可选 JS 上下文。
> 交叉链接：[README.md](README.md)、[window_manager.md](./window_manager.md)、[scene.md](./scene.md)、[adapter/ui_window_adapter.md](./adapter/ui_window_adapter.md)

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
| [window_manager.md](./window_manager.md) | 创建/销毁窗口、事件路由 | 每个窗口对应一个 `window_context`，由管理器持有 |
| [scene.md](./scene.md) | 控件树、事件分发、渲染 | 本类持有 `std::unique_ptr<scene>` 并转发尺寸与事件 |
| [adapter/ui_window_adapter.md](./adapter/ui_window_adapter.md) | 后端无关的窗口操作 | 本类持有 `std::unique_ptr<ui_window_adapter>` 并委托属性设置 |

设计要点：

1. 每个窗口一个事件队列，`push_event` 线程安全，`drain_events` 在 UI 线程统一取出并交给场景。
2. 窗口属性（标题、位置、透明度等）全部委托给适配器的 `ui_context`，本类不直接操作后端。
3. 焦点与悬停控件是裸指针记录，不持有所有权，控件生命周期由场景负责。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/window_context.h"
```

头文件内部相对引入：

```text
window_context.h
├── window_id.h → include/UI/Window/window_id.h（窗口标识）
├── scene.h → include/UI/Window/scene.h（场景与控件树）
├── adapter/ui_window_adapter.h → include/UI/Window/adapter/ui_window_adapter.h（适配器基类）
├── core/ui_event.h → include/UI/Window/core/ui_event.h（事件）
├── <deque>、<mutex>、<memory>
└── 前向声明 parser::html::js_context（JS 引擎，不引入头文件）
```

标准库依赖：`<deque>`、`<mutex>`、`<memory>`。链接目标：`mylib_ui_core`（见 `src/UI/core/CMakeLists.txt`）。

## 3. 类型定义

本模块只有一个类 `window_context`，无枚举与结构体。私有状态（实现细节）：

| 状态 | 类型 | 说明 |
|---|---|---|
| 事件队列 | `std::deque<ui_event>` + `std::mutex` | `push_event` 加锁入队，`drain_events` 加锁换出 |
| `m_focused` / `m_hovered` | `control::model*` | 裸指针，不拥有所有权 |

## 4. API 参考

### 4.1 构造与析构

```cpp
window_context(window_id id, std::unique_ptr<ui_window_adapter> adapter);
~window_context();
```

| 参数 | 说明 |
|---|---|
| `id` | 窗口标识，保存后由 `id()` 返回 |
| `adapter` | 接管所有权；为空时各委托接口静默跳过 |

构造流程（与实现一致）：① 保存 `id` 与 `adapter`，创建 `scene`；② `scene->bind_window(id)`；③ 若适配器非空，用 `get_width()/get_height()` 设置场景尺寸。拷贝构造与拷贝赋值被 `delete`。

析构顺序固定：先 `m_scene.reset()` 释放场景及其控件持有的渲染资源，再 `m_adapter->shutdown()`。

> ⚠️ 析构顺序不能颠倒。适配器 `shutdown()` 会销毁 device/renderer/窗口并调用 TTF/IMG/SDL 的 Quit；场景里的控件若在这之后析构，会访问已销毁的渲染上下文导致崩溃。

### 4.2 标识与适配器

```cpp
window_id id() const;
ui_window_adapter* adapter();
const ui_window_adapter* adapter() const;
void set_adapter(std::unique_ptr<ui_window_adapter> adapter);
```

`id()` 返回构造时保存的标识。`set_adapter` 用于后端无关窗口创建后再绑定实际后端，接管新适配器的所有权。

### 4.3 场景与 JS 上下文

```cpp
scene& get_scene();
const scene& get_scene() const;
scene* scene_ptr();
void set_js_context(std::shared_ptr<parser::html::js_context> ctx);
parser::html::js_context* js_context() const;
```

| 方法 | 返回/说明 |
|---|---|
| `get_scene()` / `scene_ptr()` | 场景引用或指针，均非空（构造时创建） |
| `set_js_context` | 共享所有权保存 JS 上下文，可为空 |
| `js_context()` | 裸指针，未设置时为 `nullptr` |

### 4.4 事件队列

```cpp
void push_event(const ui_event& e);
void push_event(ui_event&& e);
void drain_events();
```

`push_event` 两个重载都加锁后入队。`drain_events` 的处理流程（与实现一致）：① 加锁把队列整体换出到局部容器；② 逐个处理事件；③ `window_resize` 事件取出 `window()->width/height` 调 `on_resize`，不进场景分发；④ 其余事件交给 `scene->handle_event`。

### 4.5 焦点与悬停

```cpp
control::model* focused_control() const;
control::model* hovered_control() const;
void set_focused_control(control::model* m);
void set_hovered_control(control::model* m);
```

四个接口都是内联存取，指针可为空，赋值不做所有权转移。

### 4.6 窗口属性委托

```cpp
void set_title(const std::string& title);
void set_size(int w, int h);
void set_position(int x, int y);
void set_opacity(float opacity);
void set_borderless(bool enable);
void set_fullscreen(bool enable);
void minimize();
```

除 `set_size` 外，各方法只转发给 `adapter->get_ui_context()` 的同名接口，适配器或 ui_context 为空时静默跳过。`set_size` 除转发外还做两件事：同步 `scene->set_size(w, h)`；把标题栏 bounds 更新为 `rect(0, 0, w, tb->height())`（宽度跟随窗口，高度不变）。

### 4.7 渲染与生命周期

```cpp
void render();
void on_resize(int w, int h);
void on_close();
```

| 方法 | 流程（与实现一致） |
|---|---|
| `render()` | 适配器为空返回；取 `get_ui_context()->get_renderer()`，为空返回；`begin_frame()` → `scene->render(renderer)` → `end_frame()` → `render_ui()` |
| `on_resize(w, h)` | 先 `adapter->on_resize(w, h)` 更新渲染器 viewport/projection，再 `scene->on_resize(w, h)` 重排 |
| `on_close()` | `scene->on_exit()` 后调 `window_manager::get().close_window(m_id)` 把自己从注册表移除 |

## 5. 行为详解

| 行为 | 约定 |
|---|---|
| 线程安全 | 只有 `push_event` 系列加锁；`drain_events` 与其余接口要在 UI 线程调用 |
| 空适配器 | 构造允许传空适配器，属性委托与渲染静默返回，不抛异常 |
| resize 事件 | 在 `drain_events` 中被截留，触发 `on_resize`，不会到达 `scene::handle_event` |
| 关闭语义 | `on_close` 会真的把窗口从 [window_manager.md](./window_manager.md) 注册表删除，`window_count()` 随之减少 |
| 渲染顺序 | `on_resize` 中适配器先于场景，保证布局回填使用更新后的渲染坐标系 |

> ⚠️ `on_close()` 之后本对象随注册表一起销毁。调用方不要在 `on_close()` 返回后继续使用 `window_context` 指针。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/window_context.h"
#include "UI/Window/adapter/sdl2_window_adapter.h"

using namespace ui;

void pump(window_context& ctx) {
    // 1. 事件入队（任意线程）
    ui_event e;
    e.type = ui_event_type::mouse_motion;
    ctx.push_event(e);

    // 2. UI 线程消费事件并渲染一帧
    ctx.drain_events();
    ctx.render();
}
```

预期输出：无（本示例驱动窗口事件与渲染，控制台不产生输出）。

> 示例未编译运行，调用序列按 `src/UI/core/window_context.cpp` 推导。`ui_event` 的构造细节见 [core/ui_event.md](./core/ui_event.md)。

## 8. 常见问题

**`set_size` 和直接改 `scene` 尺寸有什么区别？** `set_size` 同时更新窗口、场景和标题栏 bounds 三处。只调 `scene->set_size` 会让窗口尺寸与布局不一致。

**为什么 resize 事件不会进控件？** `drain_events` 把 `window_resize` 提前转成 `on_resize`，控件层拿不到该事件。需要感知尺寸变化的控件应重写 `on_parent_resize`（见 [control/base.md](./control/base.md)）。
