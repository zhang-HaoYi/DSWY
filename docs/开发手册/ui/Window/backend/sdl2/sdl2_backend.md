# sdl2_backend 模块手册

> 模块文件：include/UI/Window/backend/sdl2/sdl2_backend.h
> 职责：SDL2 后端的注册入口，静态注册 sdl2_context 并聚合 SDL2 全家桶头文件
> 交叉链接：[sdl2_context.md §4](sdl2_context.md)、[sdl2_device.md §4](sdl2_device.md)、[../backend_registry.md §5](../backend_registry.md)

sdl2_backend.h 是 SDL2 后端的伞头加注册器。包含它即引入 SDL2 上下文、设备、渲染器、纹理、字体五件套，并触发向 ui_backend_registry 的静态注册。

> ⚠️ 使用前须知：注册的设备创建器永远抛出 ui_error，SDL2 后端没有可独立创建的设备，设备必须经 sdl2_context 获取；注册守卫是头文件内的 static 变量，每个翻译单元各一份。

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

把 SDL2 后端接到注册表的胶水层。构建目标 mylib_ui_sdl2 使用的是 src/UI/sdl2/sdl2_backend_register.cpp，该 .cpp 内容与本头文件的注册器一致，是链接场景下的注册载体；本头文件则给直接 include 的场景提供同样的静态注册。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/sdl2/sdl2_backend.h"
```

包含 sdl2_context.h、sdl2_device.h、sdl2_renderer.h、sdl2_texture.h、sdl2_font.h 与 ../backend_registry.h，间接引入 SDL2、SDL_image、SDL_ttf。

## 3 类型定义

detail 命名空间内：`s_sdl2_backend_registered`（static bool，注册守卫）、`sdl2_backend_register`（静态注册器结构）、`s_sdl2_register_instance`（静态实例）。均为头文件内 static，按翻译单元各一份。

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `inline bool is_sdl2_backend_registered()` | 返回 detail::s_sdl2_backend_registered，本翻译单元视角的注册状态。 |
| `inline std::unique_ptr<sdl2_context> create_sdl2_context()` | 便捷工厂，直接 new sdl2_context。 |

## 5 行为详解

sdl2_backend_register 的构造调用 register_backend(ui_backend_type::sdl2, 上下文创建器, 设备创建器)。上下文创建器返回 make_unique<sdl2_context>()；设备创建器直接 throw ui_error("sdl2_device requires SDL_Renderer, use sdl2_context instead")。原因是 sdl2_device 的构造需要 SDL_Renderer，而渲染器由窗口与上下文链路创建，无法凭空提供。

守卫 s_sdl2_backend_registered 是 static bool，作用域是单个翻译单元。多个 .cpp 各自包含本头时，注册会执行多次（同键覆盖，结果一致）。src/UI/sdl2/sdl2_backend_register.cpp 里的同名注册器是链接库场景的权威版本，注释要求 WHOLE_ARCHIVE 链接选项保证静态对象被初始化。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例经注册表创建 SDL2 上下文。示例未编译运行。

```cpp
#include "UI/Window/backend/sdl2/sdl2_backend.h"

int main() {
    auto ctx = ui::create_sdl2_context();
    ui::ui_config cfg;
    cfg.title = "sdl2 demo";
    if (!ctx->initialize(cfg)) return 1;

    while (!ctx->should_close()) {
        ctx->process_events();
        ctx->begin_frame();
        ctx->end_frame();
        ctx->present();
    }
    ctx->shutdown();
    return 0;
}
```

## 8 常见问题

**create_device(ui_backend_type::sdl2) 抛异常？** 预期行为。SDL2 设备需要现成的 SDL_Renderer，请用 create_context 拿到 sdl2_context 后从 get_device() 获取。

**is_sdl2_backend_registered 返回 false 但程序里明明注册了？** 该变量是每个翻译单元独立的 static，只反映本文件的注册器是否运行过。跨模块查询请改用 ui_backend_registry::is_backend_registered。
