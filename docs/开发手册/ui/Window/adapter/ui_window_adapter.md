# ui_window_adapter 模块手册

> 模块文件：include/UI/Window/adapter/ui_window_adapter.h
> 职责：定义窗口适配器抽象与模板基类，统一各渲染后端的窗口接入方式
> 交叉链接：[opengl_window_adapter.md §4](opengl_window_adapter.md)、[sdl2_window_adapter.md §4](sdl2_window_adapter.md)、[../core/ui_context.md §4](../core/ui_context.md)

ui_window_adapter.h 是适配器层的公共契约。它把"一个原生窗口加一个 UI 上下文加一帧循环"封装成统一接口，具体后端（OpenGL、SDL2、DX12）继承模板基类 ui_window_adapter_base 只补差异部分。配置集中在 ui_window_adapter_config。

> ⚠️ 使用前须知：模板基类析构里的 shutdown 是基类版本，派生类的清理逻辑必须在自己的析构里再调一次 shutdown（三个后端适配器都这么做）；config 的 share_context 与 enable_blending 字段基类不读取，是否生效取决于派生实现。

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

窗口系统与渲染后端的组合有多种（SDL2 窗口配 SDL 渲染器、通用窗口配 GL、Win32 窗口配 DX12），上层的 window_manager 不想写多套流程。适配器层把共性收进 ui_window_adapter 接口：初始化与关闭、帧三步（begin_frame、end_frame、render_ui）、尺寸查询与变更、事件回调注入、原生句柄暴露。模板基类用 WindowType 参数适配不同窗口类型，把窗口所有权、上下文持有、事件转发这些重复代码写一次。

## 2 引入方式与依赖

```cpp
#include "UI/Window/adapter/ui_window_adapter.h"
```

依赖 ../core/ui_context.h、../core/ui_event.h 与 memory、functional。对窗口类型只要求提供 get_width、get_height、get_native_window_handle、get_native_context_handle 四个成员（模板鸭子类型）。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `ui_window_adapter_config` | 字段 share_context（true）、enable_vsync（true）、clear_color（color(25,25,25,255)）、enable_depth_test（false）、enable_blending（true）。 |
| `ui_window_adapter` | 纯虚接口，见第 4 节。 |
| `ui_window_adapter_base<WindowType>` | 模板基类，持有 window_type* 与 unique_ptr<ui_context>。 |
| `ui_window_adapter::ui_event_callback` | std::function<void(const ui_event&)>。 |

## 4 API 参考

### 4.1 ui_window_adapter 接口

| 函数 | 说明 |
|------|------|
| `bool initialize(const ui_window_adapter_config& = {})` | 初始化，失败返回 false。 |
| `void shutdown()` / `bool is_initialized() const` | 关闭与状态查询。 |
| `ui_context* get_ui_context()` / const 版 | 取 UI 上下文。 |
| `void begin_frame()` / `end_frame()` / `render_ui()` | 帧三步：开始、结束、呈现。 |
| `int get_width()` / `get_height()` | 窗口尺寸。 |
| `void on_resize(int, int)` | 尺寸变更通知。 |
| `void set_event_callback(ui_event_callback)` | 注入事件回调。 |
| `void* get_native_window_handle()` / `get_native_context_handle()` | 原生窗口与渲染上下文句柄。 |

### 4.2 ui_window_adapter_base 模板基类

构造：`ui_window_adapter_base(window_type* window, bool owns_window = false)`。析构里若 m_initialized 为 true 则调用 shutdown()。

基类已实现：is_initialized、get_ui_context（两版，返回 m_ui_context.get()）、get_width/get_height（窗口为空返回 0）、get_native_window_handle/get_native_context_handle（窗口为空返回 nullptr）、set_event_callback（存入 m_event_callback）、shutdown（复位 m_ui_context；owns_window 为 true 时 delete 窗口并置空；m_initialized 置 false，未初始化时直接返回）。

派生类需实现 initialize、begin_frame、end_frame、render_ui、on_resize。受保护成员：m_window、m_owns_window、m_initialized、m_ui_context、m_config、m_event_callback；辅助 notify_event(const ui_event&) 在回调存在时转发。

## 5 行为详解

窗口所有权由 owns_window 参数决定：false 时窗口由外部（RAII 或窗口管理器）管理，shutdown 只放上下文；true 时基类 shutdown 负责 delete 窗口。派生类的 shutdown 通常复制这份语义（见 [opengl_window_adapter.md §5](opengl_window_adapter.md)）。

析构链上的虚函数语义是本层的关键细节：~ui_window_adapter_base 调用 shutdown() 时派生部分已析构，虚分派解析到基类版本。派生类特有的资源清理（GL 上下文、DX12 设备等）必须写进派生类自己的析构再调一次 shutdown，三个后端适配器的析构都检查 m_initialized 并调用自身 shutdown，正是为此。

notify_event 是唯一的事件出口。派生类把平台事件翻译成 ui_event 后经它交给 m_event_callback，上层（window_manager 或场景）在回调里派发给控件。回调签名是 void(const ui_event&)，不返回消费标志。

config 中 enable_vsync 与 clear_color 由派生实现转给 ui_context；share_context 与 enable_blending 在基类无任何读取，属于留给后端的语义位。clear_color 的默认值是接近黑的 (25,25,25,255)。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例展示适配器接口的通用帧循环（具体后端构造见对应手册）。示例未编译运行。

```cpp
#include "UI/Window/adapter/ui_window_adapter.h"

int run(ui_window_adapter& adapter) {
    ui_window_adapter_config cfg;
    cfg.enable_vsync = true;
    cfg.clear_color = ui::color(30, 30, 30, 255);

    if (!adapter.initialize(cfg)) return 1;

    adapter.set_event_callback([](const ui::ui_event& e) {
        // 派发给控件树
        (void)e;
    });

    while (true) {
        adapter.begin_frame();
        if (auto* ctx = adapter.get_ui_context()) {
            ctx->process_events();
        }
        adapter.end_frame();
        adapter.render_ui();
    }

    adapter.shutdown();
    return 0;
}
```

## 8 常见问题

**派生适配器的资源为什么要在自己的析构里再 shutdown 一次？** 基类析构里的虚调用解析到基类 shutdown，拿不到派生类的清理代码。派生析构自查 m_initialized 并调自身 shutdown 是本层的固定模式。

**share_context 设置了没有效果？** 基类不读取该字段，它是留给后端实现的语义位。查具体适配器的手册确认。

**get_ui_context 什么时候为空？** initialize 成功前、shutdown 之后，或初始化失败清理过。判空后再用。
