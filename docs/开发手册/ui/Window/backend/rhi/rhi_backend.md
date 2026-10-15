# rhi_backend 模块手册

> 模块文件：include/UI/Window/backend/rhi/rhi_backend.h
> 实现文件：src/ui_rhi/rhi_backend_register.cpp（链接库场景的注册载体）
> 职责：RHI 后端注册入口，把 rhi_ui_context 注册为 ui_backend_type::opengl 的创建器
> 交叉链接：[rhi_ui_context.md §4](rhi_ui_context.md)、[../backend_registry.md §5](../backend_registry.md)、[../../adapter/opengl_window_adapter.md §5](../../adapter/opengl_window_adapter.md)

rhi_backend.h 用一个静态全局注册器在 main 之前把 rhi_ui_context 挂进 ui_backend_registry，并提供便捷工厂 create_rhi_context。

> ⚠️ 使用前须知：RHI 后端注册的类型是 ui_backend_type::opengl，不注册设备创建器；头文件内的 static 注册器每个翻译单元各执行一次，链接库场景以 src/ui_rhi/rhi_backend_register.cpp 为准。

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

RHI 路径的 UI 上下文是 rhi_ui_context，它既支持直接 GL 渲染也支持注入 RHI 设备的 RHI-only 模式。上层通过 ui_backend_type::opengl 找到它，所以注册键就是 opengl。rhi_backend.h 负责这个绑定，src/ui_rhi/rhi_backend_register.cpp 还额外向 window_manager 注册 OpenGL 窗口适配器工厂。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/rhi/rhi_backend.h"
```

依赖 ../backend_registry.h、rhi_ui_context.h、rhi_ui_renderer.h 与 memory。

## 3 类型定义

detail::rhi_backend_registrar：构造时执行注册的结构体。detail::s_rhi_backend_registrar：头文件内 static 全局实例，程序启动时（main 之前）构造。

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `inline std::unique_ptr<rhi_ui_context> create_rhi_context()` | 便捷工厂，返回 make_unique<rhi_ui_context>()。 |

注册行为发生在静态初始化期，无显式 API。

## 5 行为详解

注册内容是 register_context_creator(ui_backend_type::opengl, lambda 返回 make_unique<rhi_ui_context>())。只注册上下文不注册设备，因此 create_device(opengl) 会抛 ui_error，设备请经 rhi_ui_context::get_device() 获取。

src/ui_rhi/rhi_backend_register.cpp 除了注册上下文，还调用 window_manager::get().set_platform_adapter_factory(ui_backend_type::opengl, ...) 注册无边框窗口适配器工厂：工厂把 platform_window 静态转成 sdl2::window* 后调用 create_opengl_adapter。注释说明 platform_window 实为 sdl2::window（create_window 以 backend_rendering::opengl 创建，自带 GL 上下文属性）。该文件要求 WHOLE_ARCHIVE 链接选项。

头文件里的 static 注册器是每个翻译单元一份的局部静态，包含本头的所有 .cpp 都会执行一次注册，同键覆盖无功能差异。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例创建 RHI 上下文并用外部窗口语义初始化。示例未编译运行。

```cpp
#include "UI/Window/backend/rhi/rhi_backend.h"

int main() {
    auto ctx = ui::create_rhi_context();
    // 外部窗口语义（配合 opengl_window_adapter 使用）
    // ctx->set_external_sdl_semantics(true);
    // ctx->initialize_from_native(sdl_window, gl_context);
    return 0;
}
```

## 8 常见问题

**为什么 RHI 后端注册在 opengl 名下？** ui_backend_type 里没有独立的 rhi 取值，RHI 的 GL 路径就是 opengl 语义。directx12 类型由注入 RHI 设备后的 rhi_ui_context::get_backend_type 动态回报。

**链接后 create_context(opengl) 抛未注册？** 静态注册器没进二进制。给 mylib_ui_rhi 加 WHOLE_ARCHIVE，或显式调用 rhi_backend_register.cpp 中的注册路径。
