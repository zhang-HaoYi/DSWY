# ui_context 模块手册

> 模块文件：include/UI/Window/core/ui_context.h
> 职责：定义窗口上下文抽象，覆盖初始化、帧循环、窗口控制、事件与计时
> 交叉链接：[ui_types.md §3](ui_types.md)、[ui_device.md §4](ui_device.md)、[ui_event.md §4](ui_event.md)

ui_context.h 是一扇窗口加一个渲染循环的完整生命周期契约。它支持两条初始化路径：自建窗口和接管外部原生窗口。帧控制、设备访问、窗口属性、事件监听、计时与配置读写都在这个接口里。

> ⚠️ 使用前须知：remove_event_listener 按事件类型整体移除，无法只撤掉一个处理函数；接管外部窗口时 owns_window 返回 false，shutdown 不应销毁外部窗口；帧时间与 FPS 的口径由后端实现定义。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

ui_context 把窗口、设备、渲染器、事件和时钟聚在一个对象里。典型用法是 initialize 建窗口，之后每帧 begin_frame、业务绘制、end_frame、present，循环到 should_close 为 true，最后 shutdown。多窗口系统（window_manager）为每个窗口持有一个上下文实现，并把原生事件经 [event_converter.md](event_converter.md) 填进监听器。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/ui_context.h"
```

依赖 ui_types.h、ui_device.h、ui_renderer.h、ui_event.h 与 memory、functional。ui_context_creator 别名用到 std::function。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `ui_context` | 纯虚上下文接口，见第 4 节。 |
| `ui_context_creator` | std::function<std::unique_ptr<ui_context>()>，注释标注为向后兼容保留。 |

## 4 API 参考

### 4.1 初始化与关闭

| 函数 | 说明 |
|------|------|
| `bool initialize(const ui_config&)` | 创建新窗口并初始化，失败返回 false。 |
| `bool initialize_from_native(void* window_handle, void* context_handle = nullptr)` | 接管外部窗口（SDL_Window*、GLFWwindow* 等），context_handle 可为 nullptr。 |
| `void shutdown()` | 关闭上下文。 |
| `bool is_initialized() const` | 初始化状态。 |
| `bool owns_window() const` | 外部窗口模式下返回 false。 |

### 4.2 帧控制与设备

`begin_frame()`、`end_frame()`、`present()`；`ui_device* get_device()`、`ui_renderer* get_renderer()`。

### 4.3 窗口信息与控制

| 函数 | 说明 |
|------|------|
| `int get_width()` / `get_height()` / `float get_scale_factor()` | 尺寸与 DPI 缩放。 |
| `const std::string& get_title()` / `set_title(const std::string&)` | 标题。 |
| `set_size(int, int)` / `set_vsync(bool)` | 尺寸与垂直同步。 |
| `bool should_close() const` | 关闭标志。 |
| `set_position(int x, int y)` / `get_position(int&, int&)` | 位置，-1 表示居中。 |
| `set_min_size(int, int)` / `set_max_size(int, int)` | 尺寸约束。 |
| `set_fullscreen(bool)` / `set_opacity(float)` / `get_opacity()` | 全屏与不透明度。 |
| `set_always_on_top(bool)` / `set_borderless(bool)` / `minimize()` | 置顶、无边框、最小化。 |
| `uint32_t get_native_window_id() const` | 原生窗口 ID（SDL_GetWindowID）。 |

### 4.4 事件与计时

| 函数 | 说明 |
|------|------|
| `process_events()` | 泵事件，触发监听器。 |
| `add_event_listener(ui_event_type, ui_event_handler)` | 按类型注册监听器。 |
| `remove_event_listener(ui_event_type)` | 移除该类型的监听器。 |
| `float get_frame_time()` / `get_fps()` / `get_total_time()` | 帧时间（毫秒）、FPS、总运行时间（秒）。 |

### 4.5 配置

`const ui_config& get_config() const`、`set_clear_color(const color&)`、`color get_clear_color() const`。

## 5 行为详解

两条初始化路径互斥。initialize 用 ui_config 造窗口，此时 owns_window 为 true，shutdown 一并销毁窗口；initialize_from_native 接管调用方的窗口句柄，owns_window 为 false，shutdown 只释放上下文自己创建的资源，外部窗口归还调用方管理。context_handle 允许为空表示由后端自建渲染上下文。

事件模型是 push 式：process_events 从平台队列取事件，按 ui_event_type 触发 add_event_listener 注册的处理函数（ui_event_handler 签名见 [ui_event.md §3](ui_event.md)）。同一类型注册多次的覆盖或叠加行为由实现定义，本层不约束。remove_event_listener 只认类型，撤掉的是该类型下的监听器集合，不能精确到单个回调。

计时接口中 get_frame_time 单位是毫秒，get_total_time 单位是秒，get_fps 是瞬时或平滑值由实现定义。get_scale_factor 对应高 DPI 场景，坐标换算时按它做逻辑像素到物理像素的映射。

set_position 的 -1 语义是居中，与 ui_config 的 x、y 初始字段一致。minimize 无对应的 restore 接口，恢复操作需走平台层或窗口管理器。

## 6 旧版兼容接口

`using ui_context_creator = std::function<std::unique_ptr<ui_context>()>;` 保留用于向后兼容。

## 7 完整示例

以下示例跑一个最小帧循环。示例未编译运行。

```cpp
#include "UI/Window/core/ui_context.h"

int run(ui_context* ctx) {
    ui::ui_config cfg;
    cfg.title = "demo";
    cfg.width = 1280;
    cfg.height = 720;
    cfg.render_backend = ui::ui_backend_type::sdl2;

    if (!ctx->initialize(cfg)) return 1;

    ctx->add_event_listener(ui::ui_event_type::window_close,
        [ctx](const ui::ui_event&) {
            return true;
        });

    while (!ctx->should_close()) {
        ctx->process_events();
        ctx->begin_frame();

        auto* renderer = ctx->get_renderer();
        renderer->draw_rect(ui::rect(0, 0, ctx->get_width(), ctx->get_height()),
                            ctx->get_clear_color());

        ctx->end_frame();
        ctx->present();
    }

    ctx->shutdown();
    return 0;
}
```

## 8 常见问题

**怎么只移除一个事件回调？** 做不到。remove_event_listener 按类型清空。需要精细管理时，让一个分发回调内部维护自己的处理函数列表。

**接管外部窗口后 shutdown 会把我的窗口关掉吗？** 不会。owns_window 为 false 表示上下文不拥有窗口，只回收自己创建的资源。

**get_frame_time 和 get_fps 的单位是什么？** 帧时间是毫秒，FPS 是每秒帧数，总时间是秒。具体是瞬时值还是滑动平均由后端实现定义。

**set_position 传 0 会移到左上角吗？** 会。-1 才表示居中，0 是合法坐标。
