# backend_registry 模块手册

> 模块文件：include/UI/Window/backend/backend_registry.h
> 职责：全局后端注册表，用创建器解耦 UI 核心层与具体渲染后端
> 交叉链接：[rhi/rhi_backend.md §4](rhi/rhi_backend.md)、[sdl2/sdl2_backend.md §4](sdl2/sdl2_backend.md)、[../core/ui_context.md §3](../core/ui_context.md)

ui_backend_registry 是后端解耦的枢纽。SDL2、RHI 等后端在静态初始化期把各自的上下文与设备创建器注册进来，上层按 ui_backend_type 查表创建，核心层不包含任何后端头文件。

> ⚠️ 使用前须知：is_backend_registered 只查上下文创建器表，仅注册设备的后端会被判为未注册；register_all_backends 是空函数，注释提到的 sdl2_backend.cpp 等文件并不存在，实际注册在 *_backend_register.cpp 与各后端头文件的静态注册器里；静态注册器定义在头文件中，每个包含它的翻译单元各有一份。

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

核心层要按配置创建不同后端的 ui_context 与 ui_device，但不能直接 include 各后端头。注册表把"怎么创建"变成数据：后端提供两个 std::function 创建器，上层只认 ui_backend_type 枚举。这个模式与 RHI 自己的 backend_registry 一致。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/backend_registry.h"
```

依赖 ../core/ui_types.h、../core/ui_context.h、../core/ui_device.h 与 memory、unordered_map、functional、vector。未注册类型抛出的 ui_error 来自 ui_types.h。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `ui_backend_registry::context_creator` | std::function<std::unique_ptr<ui_context>()>。 |
| `ui_backend_registry::device_creator` | std::function<std::unique_ptr<ui_device>()>。 |
| `ui_backend_registry` | 单例注册表，构造与拷贝均不可外部使用。 |
| `ui_backend_auto_register` | 静态注册辅助类，构造时完成一次 register_backend。 |

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `static ui_backend_registry& instance()` | 全局单例。 |
| `void register_backend(type, ctx_creator, dev_creator)` | 同时注册上下文与设备创建器。 |
| `void register_context_creator(type, creator)` / `register_device_creator(...)` | 分别注册。 |
| `bool is_backend_registered(type) const` | 仅查上下文创建器表。 |
| `bool is_context_creator_registered(type)` / `is_device_creator_registered(type)` | 分表查询。 |
| `std::unique_ptr<ui_context> create_context(type)` | 查表创建，未注册抛 ui_error。 |
| `std::unique_ptr<ui_device> create_device(type)` | 同上，未注册抛 ui_error。 |
| `std::vector<ui_backend_type> get_registered_types() const` | 列出上下文表中已注册类型。 |
| `size_t get_backend_count() const` | 上下文表条目数。 |
| `void clear()` / `void unregister_backend(type)` | 清空或按类型移除两张表的条目。 |

辅助函数 `inline std::unique_ptr<ui_context> create_context(ui_backend_type)` 是 create_context 的便捷转发。`inline void register_all_backends()` 是空函数，三个 #if 分支只有注释。

## 5 行为详解

两张表是独立的 unordered_map，注册器可以只登记一半。is_backend_registered 与 get_registered_types 都只看上下文表，这是有意的约定：能创建上下文才算后端可用，因为设备通常由上下文内部创建（例如 sdl2_device 需要 SDL_Renderer）。sdl2 后端正是这样，它的 device_creator 直接抛异常，引导调用方使用 sdl2_context。

创建失败的语义是抛出 ui_error 而不是返回空指针，消息里带类型数值。调用方若希望降级，先用 is_context_creator_registered 判断。

注册的生命周期问题：sdl2 与 RHI 的注册器写成静态全局对象，本仓库实际的注册代码在 src/UI/sdl2/sdl2_backend_register.cpp 与 src/UI/rhi/rhi_backend_register.cpp（构建目标 mylib_ui_sdl2 与 mylib_ui_rhi），两个文件的注释都要求 WHOLE_ARCHIVE 链接选项，否则静态变量不进链接、注册不会发生。rhi/rhi_backend.h 与 sdl2/sdl2_backend.h 里也有同类静态注册器，且是头文件内的 static 对象，每个包含它们的翻译单元都会执行一次注册（覆盖同键，无功能差异但启动开销随包含方数量增长）。

register_all_backends 注释提到的 sdl2_backend.cpp、opengl_backend.cpp、webui_backend.cpp 在仓库中不存在，该函数实际什么都不做，注册完全依赖静态初始化。

## 6 旧版兼容接口

ui_context_creator 与 ui_device_creator 两个别名（定义在 [../core/ui_context.md §3](../core/ui_context.md) 与 [../core/ui_device.md §3](../core/ui_device.md)）注释标注为向后兼容保留，本注册表使用的是自有别名。

## 7 完整示例

以下示例注册自定义后端并创建上下文。示例未编译运行。

```cpp
#include "UI/Window/backend/backend_registry.h"

using namespace ui;

void register_my_backend() {
    ui_backend_registry::instance().register_backend(
        ui_backend_type::webui,
        []() -> std::unique_ptr<ui_context> { return nullptr; },   // 示意
        []() -> std::unique_ptr<ui_device> { return nullptr; });
}

void use_backend() {
    if (ui_backend_registry::instance().is_context_creator_registered(ui_backend_type::sdl2)) {
        auto ctx = ui_backend_registry::instance().create_context(ui_backend_type::sdl2);
        (void)ctx;
    }
}
```

## 8 常见问题

**create_context 抛出"未注册的 UI 后端类型"？** 对应后端的静态注册器没被链接进来。构建目标需带 WHOLE_ARCHIVE（或在代码里显式引用注册单元），确保 *_backend_register.cpp 的静态对象进入二进制。

**is_backend_registered 返回 false 但设备创建器明明注册了？** 该函数只查上下文表。判断设备用 is_device_creator_registered。

**想加自定义后端该怎么做？** 仿照 ui_backend_auto_register 的用法，在一个被链接的编译单元里放静态实例，或在初始化代码里显式调用 register_backend。
