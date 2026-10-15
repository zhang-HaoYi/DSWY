# window_manager 开发手册

> 模块文件：`include/UI/Window/window_manager.h`（声明）+ `src/ui_core/window_manager.cpp`（实现）
> 职责：窗口管理器全局单例，负责窗口生命周期、单事件泵、多窗口事件路由、帧更新与统一渲染。
> 交叉链接：[README.md](README.md)、[window_context.md](./window_context.md)、[core/ui_types.md](./core/ui_types.md)、[adapter/ui_window_adapter.md](./adapter/ui_window_adapter.md)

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
| [window_context.md](./window_context.md) | 单窗口状态容器 | 本类的注册表值就是 `std::unique_ptr<window_context>` |
| [window_id.md](./window_id.md) | 窗口标识 | 注册表以 `id.value()` 为键 |
| [adapter/sdl2_window_adapter.md](./adapter/sdl2_window_adapter.md) | SDL2 缺省后端 | `create_window` 的兜底适配器 |
| [core/ui_types.md](./core/ui_types.md) | `ui_config`、`ui_backend_type`、`ui_error` | 创建参数与异常类型 |

设计要点：

1. 全局单例（函数内静态对象），构造析构私有，禁止拷贝。
2. 单事件泵：`process_events` 统一取原生事件，按窗口 ID 路由到各 `window_context` 的队列。
3. 后端解耦：GL/DX12 适配器由后端模块注册工厂钩子，未注册时回退 SDL2 并告警，窗口保持可用。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/window_manager.h"
```

头文件内部相对引入：

```text
window_manager.h
├── window_id.h、window_context.h（本目录）
├── core/ui_types.h（ui_config、ui_backend_type）
├── core/event_converter.h（事件转换器接口）
├── <unordered_map>、<vector>、<functional>、<memory>
```

实现文件额外依赖：SDL2（事件泵）、`message/print.hpp`（日志）、`UI/declarative/async.h`（UI 回投）、`rhi/sdl2/window.h`（原生窗口）、`parser/html/js_bridge.h`。链接目标：`mylib_ui_core`（`PRIVATE` 依赖 `SDL2::SDL2`、`mylib_message`、`mylib_parser`、`mylib_runtime`，`PUBLIC` 依赖 `mylib_UI`、`mylib_id`）。

## 3. 类型定义

### 3.1 回调类型别名

| 别名 | 签名 | 说明 |
|---|---|---|
| `global_event_callback` | `std::function<bool(window_id source, const ui_event& e)>` | 全局事件监听，返回 `true` 表示已消费，事件不再投递到窗口 |
| `platform_adapter_factory` | `std::function<std::unique_ptr<ui_window_adapter>(void* platform_window, bool owns_window)>` | 平台适配器工厂，`platform_window` 为 `sdl2::window*` |

## 4. API 参考

### 4.1 单例

```cpp
static window_manager& get();
```

返回进程内唯一实例（函数内静态对象）。

### 4.2 窗口生命周期

```cpp
window_id create_window(const ui_config& cfg);
window_id register_window(std::unique_ptr<ui_window_adapter> adapter, const std::string& name = "");
void close_window(window_id id);
bool is_valid(window_id id) const;
window_context& get_window(window_id id);
const window_context& get_window(window_id id) const;
window_context* get_window_ptr(window_id id);
std::vector<window_id> all_windows() const;
size_t window_count() const;
```

`create_window` 处理流程（与实现一致）：

1. 生成 ID（名称形如 `window_N`）；设置 `SDL_HINT_IME_SHOW_UI=1`（必须在建窗前，修复 Windows 输入法候选窗不显示）。
2. 计算位置（`cfg.x`/`cfg.y` 小于 0 时居中）与 SDL 标志（`resizable`/`borderless`/`fullscreen` 映射），按 `cfg.render_backend` 选原生渲染模式（`opengl` 走 GL 上下文，其余走 `sdl2`），创建 `sdl2::window`。
3. 选适配器：非 SDL2 后端查工厂钩子，未注册则打印 `_war` 并回退 `sdl2_window_adapter(owns_window=true)`；随后 `initialize(adapter_cfg)`（`vsync` 取 `cfg.vsync`，`cfg.clear_color.a > 0` 时设清屏色）。初始化失败打印 `_err` 并返回 `window_id::invalid()`。
4. 创建 `window_context`，设置场景尺寸；`cfg.opacity < 1.0f` 时设置透明度；`cfg.custom_titlebar` 为真时确保 `theme_manager` 已 `init()`，再 `scene::init_titlebar(active_window_theme(), cfg.title, ctx)`。
5. 注册 `m_windows[id.value()]` 与 `native_id → window_id` 映射（native_id 取自 `get_ui_context()->get_native_window_id()`）；第一个窗口自动获得焦点。

`register_window` 流程：适配器为空或 `get_ui_context()` 为空时打印 `_err` 并返回 `window_id::invalid()`；`name` 为空则沿用 `window_N` 命名；注册映射的方式与 `create_window` 末步相同。

| 方法 | 成功返回 | 失败返回/异常 |
|---|---|---|
| `create_window` | 新窗口 ID | `window_id::invalid()`（适配器初始化失败） |
| `register_window` | 新窗口 ID | `window_id::invalid()`（适配器无效） |
| `close_window` | 无 | ID 不在注册表时静默返回，可重复调用 |
| `is_valid` | ID 有效且在注册表中为 `true` | 否则 `false` |
| `get_window` | `window_context&` | 抛 `ui_error("WindowManager: 无效窗口 ID")` |
| `get_window_ptr` | `window_context*` | 未找到返回 `nullptr` |

### 4.3 主循环集成

```cpp
void process_events();
void update(float dt);
void render_all();
void shutdown_all();
void drain_ui_tasks();
```

| 方法 | 流程（与实现一致） |
|---|---|
| `process_events()` | 懒创建 `sdl2_event_converter`；默认 `SDL_PollEvent` 忙轮询并逐个 `route_native_event`；空闲等待模式改为 `SDL_WaitEventTimeout(timeout_ms)` 循环，单次调用处理事件数达到上限即返回 |
| `update(dt)` | 先 `declarative::async::drain_ui_tasks()`；对每个窗口：`drain_events()` → `scene.update(dt)` → JS 上下文有则 `execute_pending_jobs()` |
| `render_all()` | 遍历所有窗口 `ctx->render()` |
| `shutdown_all()` | 先 `font_manager::instance().clear()` 与 `sdl2_font_cache::instance().clear()`（避免 TTF_Quit 前的静态析构问题），再按窗口 ID 逆序 `close_window` |
| `drain_ui_tasks()` | 单独消费声明式 UI 回投任务，自定义循环时可显式调用 |

### 4.4 空闲等待

```cpp
void set_idle_wait(bool enable, int timeout_ms = 4);
bool idle_wait_enabled() const;
void set_idle_wait_max_events(int max_events);
int idle_wait_max_events() const;
```

| 参数 | 默认 | 说明 |
|---|---|---|
| `enable` | `false` | 关闭时保持 `SDL_PollEvent` 忙轮询（历史行为） |
| `timeout_ms` | 4 | 无事件时 `SDL_WaitEventTimeout` 的让出时长；传入 `<= 0` 不修改现有值 |
| `max_events` | 32 | 非忙等模式单帧事件处理上限；传入 `<= 0` 不修改现有值 |

### 4.5 焦点、回调与查找

```cpp
window_id focused_window() const;
void set_focus(window_id id);
void add_global_event_listener(global_event_callback cb);
window_id find_window_by_native_id(uint32_t native_id) const;
void set_platform_adapter_factory(ui_backend_type type, platform_adapter_factory factory);
bool has_platform_adapter_factory(ui_backend_type type) const;
```

| 方法 | 说明 |
|---|---|
| `focused_window` / `set_focus` | 内联读写 `m_focused`，不做校验 |
| `add_global_event_listener` | 回调为空则忽略；监听按注册顺序执行，返回 `true` 即拦截 |
| `find_window_by_native_id` | 查 `native_id` 映射，未命中返回 `window_id::invalid()` |
| `set_platform_adapter_factory` | 注册后端工厂并打 `_log`；`has_platform_adapter_factory` 查询是否已注册 |

## 5. 行为详解

事件路由（`route_native_event`，与实现一致）：

| 事件情形 | 处理 | 结果 |
|---|---|---|
| 退出事件（`is_quit_event`） | 先取窗口 ID 快照，再逐个 `ctx->on_close()` | 快照避免 `on_close` 修改注册表导致迭代器失效 |
| 需特殊路由（如 `SDL_TEXTINPUT` 无 windowID） | `handle_special_event(native_event, m_focused)` 转换；无焦点窗口则丢弃 | 经全局监听后投递到焦点窗口 |
| `window_close` | `ctx->on_close()` | 窗口从注册表移除 |
| 常规事件 | `convert` 转换并填 `source_window_id = native_id`，经全局监听 | 投递到目标窗口的事件队列 |

其余约定：

- 空闲等待开启时事件流持续不断也不饿死帧：单次 `process_events` 处理事件数到上限即返回，剩余事件留在 SDL 队列下一帧继续消费，事件不丢失。
- `set_idle_wait` 与 `set_idle_wait_max_events` 对非法数值（`<= 0`）保持上次有效配置，只打日志不改状态。
- `update()` 每帧都消费 UI 回投任务，独立调用 `drain_ui_tasks()` 是同一函数，供自定义循环聚焦消费。

> ⚠️ `get_window()` 查不到 ID 时抛 `ui_error`。不确定 ID 有效性时用 `get_window_ptr()`（返回 `nullptr`）或先 `is_valid()`。

> ⚠️ `shutdown_all()` 会清空字体缓存并销毁全部窗口。之后继续使用任何窗口句柄都是悬垂访问；`font_manager` 的缓存也已被清空，需重新加载。

## 6. 旧版兼容接口

无废弃接口。`set_idle_wait(false)` 保留的忙轮询是默认行为，不是兼容层。

## 7. 完整示例

```cpp
#include "UI/Window/window_manager.h"
#include "UI/Window/core/ui_types.h"

using namespace ui;

int main() {
    auto& wm = window_manager::get();

    // 1. 创建窗口（SDL2 缺省后端）
    ui_config cfg;
    cfg.title = "demo";
    cfg.width = 800;
    cfg.height = 600;
    window_id id = wm.create_window(cfg);
    if (!wm.is_valid(id)) return 1;

    // 2. 主循环
    while (wm.window_count() > 0) {
        wm.process_events();
        wm.update(16.0f);
        wm.render_all();
    }

    // 3. 收尾（窗口已全部关闭时也可重复调用）
    wm.shutdown_all();
    return 0;
}
```

预期输出：无固定输出，窗口关闭后进程退出。

> 示例未编译运行。`ui_config` 字段默认值见 [core/ui_types.md](./core/ui_types.md)；`cfg.custom_titlebar`、`cfg.render_backend` 等字段以该文档为准。

## 8. 常见问题

**`create_window` 返回的 ID 什么时候失效？** 窗口被 `close_window`、`window_close` 事件或退出事件关闭后失效。判据是 `is_valid(id)` 返回 `false`，不要缓存 `window_context` 指针跨帧使用。

**主循环为什么要 `process_events` + `update` + `render_all` 三步？** 三步职责不同：`process_events` 只做取事件和路由，`update` 消费队列并推进场景与 JS 任务，`render_all` 出帧。只调 `update` 不调 `process_events` 时窗口会失去输入。

**开了空闲等待会不会丢事件？** 不会。到单帧上限时函数直接返回，未处理的事件留在 SDL 队列，下一帧继续。
