# rhi_ui_context 模块手册

> 模块文件：include/UI/Window/backend/rhi/rhi_ui_context.h（声明）+ src/UI/rhi/rhi_ui_context.cpp（实现）
> 职责：RHI UI 上下文，管理渲染器与设备的生命周期，提供帧循环、事件分发与窗口属性管理。
> 交叉链接：[core/ui_context.md §1](../../core/ui_context.md)、[rhi_ui_renderer.md §1](rhi_ui_renderer.md)、[rhi_ui_device.md §1](rhi_ui_device.md)、[rhi_ui_font_impl.md §1](rhi_ui_font_impl.md)、[rhi_backend.md §4](rhi_backend.md)

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

> ⚠️ 使用前须知（以下均经源码逐条核验）
> 1. `process_events()` 是空实现，事件必须由外部代码调用 `dispatch_event()` 推入；`add_event_listener()` 每个 `ui_event_type` 只保留一个 handler，同类型重复注册会覆盖先前的。
> 2. `initialize_from_native()` 接入外部窗口后 `owns_window()` 返回 false，`begin_frame()` 不清屏，缓冲区交换由外部负责，`present()` 只提交命令。
> 3. `get_scale_factor()` 恒返回 1.0f。
> 4. 窗口属性一组接口默认「写缓存 + 安全空转」。仅当调用方先 `set_external_sdl_semantics(true)`、编译期定义 `MYLIB_SDL2_FOUND`、且外部句柄确为 `SDL_Window*` 时才通过 SDL API 下发。`get_native_window_id()` 无外部窗口时返回 0。
> 5. `set_rhi_device()` 必须在 `initialize_from_native()` 之前调用，注入后渲染器走 RHI-only 路径，`present()` 不再触碰 GL；设备生命周期由注入方管理。
> 6. `set_title()` 与 `set_vsync()` 只写成员缓存，不向外部窗口或交换链下发。
> 7. `initialize_from_native()` 不读取外部窗口的真实尺寸，渲染器按默认 800x600 初始化，需调用方随后调 `set_size()` 校正。

## 1 模块定位

`rhi_ui_context` 继承 [core/ui_context.md §4](../../core/ui_context.md) 的 `ui_context` 契约，是 RHI 后端的上下文实现。它把渲染器（`rhi_ui_renderer`）和设备（`rhi_ui_device`）绑成一对，向上层提供帧循环、事件分发和窗口属性管理。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_context.md](../../core/ui_context.md) | 上下文基类，定义全部虚接口 | 继承并逐个 override |
| [rhi_ui_renderer.md](rhi_ui_renderer.md) | 绘制、批处理、清屏 | 持有 `std::unique_ptr<rhi_ui_renderer>`，帧循环转发给它 |
| [rhi_ui_device.md](rhi_ui_device.md) | 纹理与字体创建 | 持有 `std::unique_ptr<rhi_ui_device>`，`get_device()` 返回其裸指针 |
| [rhi_ui_font_impl.md](rhi_ui_font_impl.md) | stb_truetype 字体实现 | 头内提供别名 `using rhi_ui_font = rhi_ui_font_impl;` |
| [rhi_backend.md](rhi_backend.md) | 后端注册 | 注册本类为 `ui_backend_type::opengl` 的上下文创建器 |

设计要点：

1. 两条初始化路径。`initialize()` 自建渲染环境并接管清屏（`m_owns_context = true`）；`initialize_from_native()` 只借用外部窗口，清屏和交换缓冲由外部负责。
2. 外部句柄保守判定。`void*` 句柄无法判定类型，只有调用方显式声明 SDL 语义后才可能被当 `SDL_Window*` 使用，其余情况一律走软实现，避免把裸 HWND 强转后崩溃。
3. 事件表为单 handler 映射。`std::unordered_map<ui_event_type, ui_event_handler>` 每个类型存一个函数对象，不支持同类型多播。
4. 窗口属性软实现。setter 总是先写缓存，条件满足时再下放真实窗口；getter 在有实窗时读系统值，无窗时读缓存。

## 2 引入方式与依赖

```cpp
#include <UI/Window/backend/rhi/rhi_ui_context.h>
```

头文件内部引入树：

```text
rhi_ui_context.h
├── #include "../../core/ui_context.h"          → include/UI/Window/core/ui_context.h（上下文基类）
├── #include "../../core/ui_device.h"           → include/UI/Window/core/ui_device.h（设备基类）
├── #include "rhi_ui_renderer.h"                → include/UI/Window/backend/rhi/rhi_ui_renderer.h（渲染器）
├── #include "rhi_ui_device.h"                  → include/UI/Window/backend/rhi/rhi_ui_device.h（设备实现）
├── #include "rhi_ui_font_impl.h"               → include/UI/Window/backend/rhi/rhi_ui_font_impl.h（别名来源）
├── #include "../../../../rhi/active_device.h"  → include/rhi/active_device.h（RHI 活跃设备）
└── 标准库：<memory> <functional> <chrono>
```

实现文件 src/UI/rhi/rhi_ui_context.cpp 额外引入 include/rhi/device.h、include/rhi/command_queue.h、include/message/print.hpp；定义 `MYLIB_SDL2_FOUND` 时引入 `SDL2/SDL.h`，并按平台引入 GL 头（Windows 为 `GL/glew.h`，macOS 为 `OpenGL/gl3.h`，其余为 `GL/gl.h`）。

| 依赖 | 用途 | 条件 |
|---|---|---|
| RHI（include/rhi/） | `present()` 提交命令、`get_backend_type()` 查询注入设备后端 | 始终 |
| SDL2 | 窗口属性下放（SDL_SetWindowSize 等） | 仅编译期 `MYLIB_SDL2_FOUND` 且声明 SDL 语义 |
| GLEW/OpenGL | 无 RHI 设备时 `present()` 降级 `glFlush()` | 编译期按平台 |
| mylib_ui_rhi | 链接目标（构建目标 mylib_ui_rhi） | 始终 |

## 3 类型定义

```cpp
using rhi_ui_font = rhi_ui_font_impl;
```

| 名称 | 引入位置 | 说明 |
|---|---|---|
| `rhi_ui_font` | rhi_ui_context.h 头内 | `rhi_ui_font_impl` 的别名，供上层按 RHI 字体类型书写 |

`rhi_ui_context` 无自定义枚举或结构体。构造函数初始值如下：

| 成员 | 初始值 | 说明 |
|---|---|---|
| `m_initialized` | `false` | 是否已初始化 |
| `m_owns_context` | `false` | 自建模式为 true，外部窗口模式为 false |
| `m_width` / `m_height` | 800 / 600 | 默认尺寸，外部窗口模式不自动读取真实尺寸 |
| `m_vsync` | `true` | 仅缓存 |
| `m_should_close` | `false` | 关闭请求标志 |
| `m_frame_time` / `m_fps` / `m_total_time` | 0 | 帧统计 |
| `m_external_window` / `m_external_context` | `nullptr` | 外部句柄 |
| `m_external_is_sdl` | `false` | 外部句柄是否声明为 SDL_Window* |
| `m_rhi_device` | `nullptr` | 外部注入的 RHI 设备 |

窗口属性缓存字段（Phase 1 软实现）：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_pos_x` / `m_pos_y` | int | -1 | 窗口位置，-1 表示居中或未设置 |
| `m_min_w` / `m_min_h` | int | 0 | 最小尺寸，0 表示未约束 |
| `m_max_w` / `m_max_h` | int | 0 | 最大尺寸，0 表示未约束 |
| `m_fullscreen` | bool | false | 全屏态 |
| `m_opacity` | float | 1.0f | 不透明度 |
| `m_always_on_top` | bool | false | 置顶 |
| `m_borderless` | bool | false | 无边框 |

## 4 API 参考

### 4.1 初始化与生命周期

#### `bool initialize(const ui_config& config)`

```cpp
bool initialize(const ui_config& config) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| config | `const ui_config&` | 取用字段：width、height、title、vsync、clear_color；并整体存入 `m_config` |

- 成功值：`true`。已初始化时重复调用直接返回 `true`。
- 失败值：渲染器初始化失败时 `false`。
- 处理流程（与实现一致）：
  1. `m_initialized` 为 true 时立即返回 `true`。
  2. 置 `m_owns_context = true`，把 config 各字段拷入成员。
  3. 创建 `rhi_ui_renderer` 并调用 `initialize(m_width, m_height)`，失败返回 `false`。
  4. 创建 `rhi_ui_device` 并 `set_renderer(m_renderer.get())`。
  5. 记录起始时间，置 `m_initialized = true`，返回 `true`。

#### `bool initialize_from_native(void* window_handle, void* context_handle = nullptr)`

```cpp
bool initialize_from_native(void* window_handle, void* context_handle = nullptr) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| window_handle | `void*` | 外部窗口句柄，不可为空 |
| context_handle | `void*` | 外部设备/上下文句柄，可为 `nullptr`，仅保存不解析 |

- 成功值：`true`。已初始化时重复调用直接返回 `true`。
- 失败值：`window_handle` 为空或渲染器初始化失败时 `false`，失败时渲染器被 reset。
- 处理流程（与实现一致）：
  1. 已初始化时返回 `true`；`window_handle` 为空返回 `false`。
  2. 置 `m_owns_context = false`，保存两个句柄。
  3. 标题置 `"External Window"`，`m_vsync = true`，清屏色置 `{0, 0, 0, 0}`。尺寸沿用成员当前值（构造默认 800x600）。
  4. 若 `m_rhi_device` 非空，渲染器走 `initialize(m_width, m_height, m_rhi_device)` 的 RHI-only 路径；否则走直接 GL 路径。失败时 reset 渲染器并返回 `false`。
  5. 创建设备、记录起始时间、置 `m_initialized = true`。

#### `void shutdown()`

```cpp
void shutdown() override;
```

- 返回值：无。未初始化时直接返回。
- 处理流程（与实现一致）：
  1. reset 渲染器与设备（`unique_ptr` 析构对应资源）。
  2. 清空外部句柄，置 `m_initialized = false`、`m_owns_context = false`。
- 析构函数在 `m_initialized` 为 true 时自动调用本函数。

#### 状态查询

```cpp
bool is_initialized() const override;   // 返回 m_initialized
bool owns_window() const override;      // 返回 m_owns_context
```

| 接口 | 返回值 | 说明 |
|---|---|---|
| `is_initialized()` | bool | 是否初始化成功 |
| `owns_window()` | bool | 自建模式 true；外部窗口模式 false |

### 4.2 帧循环

#### `void begin_frame()`

```cpp
void begin_frame() override;
```

- 处理流程（与实现一致）：
  1. 用 `high_resolution_clock` 计算 `m_frame_time`（毫秒），刷新 `m_last_frame_time`。
  2. `m_fps = m_frame_time > 0 ? 1000.0f / m_frame_time : 0`；`m_total_time` 为自初始化起的秒数。
  3. 转发 `m_renderer->begin_frame()`。
  4. 仅当 `m_owns_context` 为 true 时调用 `m_renderer->clear(m_clear_color)`。外部窗口模式不清屏，由外部适配器负责（例如 OpenGL 适配器在外部窗口模式下自行 `glClear`）。

#### `void end_frame()`

```cpp
void end_frame() override;
```

转发 `m_renderer->end_frame()`，无其他处理。

#### `void present()`

```cpp
void present() override;   // 实现在 src/UI/rhi/rhi_ui_context.cpp
```

提交当前帧到 GPU，不执行缓冲区交换。处理流程（与实现一致）：

| 条件 | 行为 |
|---|---|
| `m_rhi_device` 非空（RHI-only 模式） | 直接返回。渲染命令已在 `flush_batch_rhi` 中 `submit_and_wait` 提交，DX12 下没有 GL 上下文，触碰 GL 会崩溃 |
| `rhi::get_active_device()` 非空 | 创建 command_pool 与 command_buffer，调用 `submit_and_wait()` 统一提交 |
| 无活跃 RHI 设备 | 降级调用 `glFlush()` |

> ⚠️ 外部窗口模式下 SwapBuffers 永远由外部窗口管理方执行，`present()` 只负责命令提交。

### 4.3 设备与渲染器访问

```cpp
ui_device* get_device() override;
ui_renderer* get_renderer() override;
```

| 接口 | 返回值 | 说明 |
|---|---|---|
| `get_device()` | `ui_device*` | 内部 `rhi_ui_device` 的裸指针，shutdown 后失效 |
| `get_renderer()` | `ui_renderer*` | 内部 `rhi_ui_renderer` 的裸指针，shutdown 后失效 |

### 4.4 窗口属性

简单 getter/setter（全部为头内联实现）：

| 签名 | 返回 | 行为 |
|---|---|---|
| `int get_width() const` | `m_width` | 缓存值 |
| `int get_height() const` | `m_height` | 缓存值 |
| `float get_scale_factor() const` | 恒 `1.0f` | 无 DPI 换算 |
| `const std::string& get_title() const` | `m_title` | 缓存值 |
| `void set_title(const std::string& title)` | 无 | 仅写 `m_title`，不下发外部窗口 |
| `void set_vsync(bool enabled)` | 无 | 仅写 `m_vsync`，运行时对交换链无效 |
| `bool should_close() const` | `m_should_close` | 关闭请求 |
| `void set_should_close(bool close)` | 无 | 写 `m_should_close`（基类外扩展，非 override） |
| `color get_clear_color() const` | `m_clear_color` | 缓存值 |

#### `void set_size(int width, int height)`

```cpp
void set_size(int width, int height) override;   // 实现在 src/UI/rhi/rhi_ui_context.cpp
```

| 参数 | 类型 | 说明 |
|---|---|---|
| width / height | int | 新的窗口与渲染尺寸 |

- 处理流程（与实现一致）：
  1. 更新 `m_width`、`m_height` 缓存。
  2. 存在可按 SDL_Window* 使用的外部窗口时调用 `SDL_SetWindowSize`，SDL 回投 `SDL_WINDOWEVENT_RESIZED`，经 window_manager 路由到 `window_context::on_resize` 完成场景重排。同尺寸重复调用对 SDL 是空操作，不会形成事件回环。
  3. 无 SDL 外部窗口时打印一条 `<RHI_UI_Ctx>` 警告，仅更新渲染器。
  4. 最后调用 `m_renderer->resize(width, height)` 更新投影与视口。

#### `void set_position(int x, int y)` / `void get_position(int& x, int& y) const`

```cpp
void set_position(int x, int y) override;
void get_position(int& x, int& y) const override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| x / y | int | 目标位置；setter 中负值按 `SDL_WINDOWPOS_CENTERED` 下发 |
| x / y（out） | int& | 读回位置 |

- setter：先写 `m_pos_x`/`m_pos_y` 缓存；有 SDL 实窗时 `SDL_SetWindowPosition`（负坐标换算为居中）。
- getter：先回填缓存；有 SDL 实窗时用 `SDL_GetWindowPosition` 覆盖为系统实际位置。

#### `void set_min_size(int w, int h)` / `void set_max_size(int w, int h)`

先写缓存（`m_min_w/m_min_h`、`m_max_w/m_max_h`），有 SDL 实窗时分别调用 `SDL_SetWindowMinimumSize`、`SDL_SetWindowMaximumSize`。0 表示未约束。

#### `void set_fullscreen(bool enable)`

- 处理流程（与实现一致）：
  1. 写 `m_fullscreen` 缓存。
  2. 有 SDL 实窗：`SDL_SetWindowFullscreen(sdl_win, enable ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0)`，打印 `<RHI_UI_Ctx> set_fullscreen(on/off) SDL 下发` 日志。
  3. 无 SDL 实窗（编译期有 SDL）：打印 `<RHI_UI_Ctx> set_fullscreen(on/off) 无 SDL 外部窗口` 警告。
  4. SDL 不可用：打印 `<RHI_UI_Ctx> set_fullscreen: SDL 不可用，仅记录状态` 警告。

#### `void set_opacity(float opacity)` / `float get_opacity() const`

- setter：把 opacity 钳制到 `[0.0f, 1.0f]` 后写 `m_opacity`；有 SDL 实窗时 `SDL_SetWindowOpacity` 下发钳制后的值。
- getter：有 SDL 实窗且 `SDL_GetWindowOpacity` 返回 0（成功）时读系统实际值；否则返回 `m_opacity` 缓存。

#### `void set_always_on_top(bool enable)`

写 `m_always_on_top` 缓存；有 SDL 实窗时 `SDL_SetWindowAlwaysOnTop`。

#### `void set_borderless(bool enable)`

写 `m_borderless` 缓存；有 SDL 实窗时调用 `SDL_SetWindowBordered(sdl_win, enable ? SDL_FALSE : SDL_TRUE)`。SDL 语义与本接口相反：`SetWindowBordered(SDL_FALSE)` 表示无边框。

#### `void minimize()`

有 SDL 实窗时调用 `SDL_MinimizeWindow`；无外部窗口时安全空转。无返回值。

#### `uint32_t get_native_window_id() const`

```cpp
uint32_t get_native_window_id() const override;
```

- 成功值：有 SDL 实窗时返回 `SDL_GetWindowID(sdl_win)`。
- 失败值：无外部窗口或 SDL 不可用时返回 0。

### 4.5 事件分发

| 签名 | 返回 | 行为 |
|---|---|---|
| `void process_events() override` | 无 | 空实现，不拉取任何事件源 |
| `void add_event_listener(ui_event_type type, ui_event_handler handler) override` | 无 | `m_event_handlers[type] = std::move(handler)`，同类型覆盖 |
| `void remove_event_listener(ui_event_type type) override` | 无 | 按类型整体 erase |
| `void dispatch_event(const ui_event& event)` | 无 | 查表命中则调用该类型唯一 handler |

`dispatch_event` 处理流程（与实现一致）：

1. 以 `event.type` 查 `m_event_handlers`。
2. 命中则以 `event` 为参数调用 handler；未命中则静默丢弃，无日志。

### 4.6 状态查询与清屏色

#### `ui_backend_type get_backend_type() const`

```cpp
ui_backend_type get_backend_type() const override;
```

- 返回值：`m_rhi_device` 非空且其 `get_backend_type()` 为 `rhi::backend_type::directx12` 时返回 `ui_backend_type::directx12`；其余情况一律返回 `ui_backend_type::opengl`。

#### 帧统计与配置

| 签名 | 返回 | 说明 |
|---|---|---|
| `float get_frame_time() const` | `m_frame_time` | 上一帧耗时，单位毫秒 |
| `float get_fps() const` | `m_fps` | `1000.0f / m_frame_time`，`m_frame_time <= 0` 时为 0 |
| `float get_total_time() const` | `m_total_time` | 自初始化起的秒数 |
| `const ui_config& get_config() const` | `m_config` | 自建模式为 initialize 传入值；外部窗口模式保持默认构造值 |

#### `void set_clear_color(const color& c)`

```cpp
void set_clear_color(const color& c) override;
```

写 `m_clear_color` 并同步到渲染器 `m_renderer->set_clear_color(c)`（DX12 RHI-only 模式由 `flush_batch_rhi` 的 `begin_ui_render_pass` 消费，GL 路径忽略）。

### 4.7 扩展接口（基类之外）

#### `void set_external_sdl_semantics(bool is_sdl)`

```cpp
void set_external_sdl_semantics(bool is_sdl);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| is_sdl | bool | 声明 `initialize_from_native` 传入的句柄确为 `SDL_Window*` |

默认 false。只有链路能保证句柄类型时才应置 true，否则 SDL 分支永不触发，窗口属性走缓存软实现。

#### `void set_rhi_device(rhi::device* dev)`

```cpp
void set_rhi_device(rhi::device* dev);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| dev | `rhi::device*` | 外部 RHI 设备（如 DX12 适配器持有的设备），可为 `nullptr` |

- 必须在 `initialize_from_native()` 之前调用，否则本次初始化走直接 GL 路径。
- 置位后渲染器按设备后端选 GLSL/HLSL 源码，不再触碰裸 GL。
- 设备生命周期由注入方管理，本类只持裸指针引用。

## 5 行为详解

### 5.1 初始化路径对比

| 维度 | `initialize()` 自建 | `initialize_from_native()` 外部 |
|---|---|---|
| `owns_window()` | true | false |
| `begin_frame()` 清屏 | 是，用 `m_clear_color` | 否，外部负责 |
| 默认标题 | config.title | `"External Window"` |
| 默认清屏色 | config.clear_color | `{0, 0, 0, 0}` |
| 尺寸来源 | config.width/height | 构造默认 800x600，需 `set_size()` 校正 |
| 渲染器路径 | `initialize(w, h)` | 有注入设备走 `initialize(w, h, device)`，否则同左 |
| `get_config()` | 传入的 config | 默认构造的 `ui_config` |
| `present()` 交换缓冲 | 无（两条路径都不 swap） | 由外部管理 |

### 5.2 窗口属性下发矩阵

窗口属性接口统一遵循「先写缓存，条件满足再下放」：

| 条件 | setter 行为 | getter 行为 |
|---|---|---|
| 未声明 SDL 语义（默认） | 仅写缓存，空转 | 读缓存 |
| 声明 SDL 语义但未定义 `MYLIB_SDL2_FOUND` | 仅写缓存，`set_fullscreen`/`set_size` 打印警告 | 读缓存 |
| 声明 SDL 语义且 SDL 可用，但句柄为空 | 仅写缓存，`set_fullscreen`/`set_size` 打印警告 | 读缓存 |
| 声明 SDL 语义且 SDL 可用且句柄非空 | 写缓存并调用对应 SDL API | `get_position`/`get_opacity` 读系统实际值，其余读缓存 |

`external_sdl_window()` 的判定顺序（与实现一致）：`m_external_is_sdl` 为 false 直接返回 `nullptr`；编译期无 SDL 返回 `nullptr`；其余返回 `m_external_window`。任何未知类型句柄都不会被强转使用。

### 5.3 错误与异常行为

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `initialize` 渲染器初始化失败 | `false` | 渲染器自身日志 |
| `initialize_from_native` 句柄为空 | `false` | 无 |
| `initialize_from_native` 渲染器初始化失败 | `false`，渲染器 reset | 渲染器自身日志 |
| `set_fullscreen` 无 SDL 窗口或 SDL 不可用 | 无（void） | `<RHI_UI_Ctx>` 警告 |
| `set_size` 无 SDL 窗口 | 无（void） | `<RHI_UI_Ctx>` 警告 |
| `get_native_window_id` 无 SDL 窗口 | `0` | 无 |

> ⚠️ `initialize()` 在渲染器初始化失败时 `m_owns_context` 已被置为 true 且不会回滚，此时 `owns_window()` 返回 true 而 `is_initialized()` 仍为 false。判断初始化是否成功请以 `is_initialized()` 或返回值为准。

### 5.4 并发与内存

- 事件表、帧统计、窗口属性缓存均无锁，仅限单线程调用（通常在渲染线程）。
- 渲染器与设备为 `std::unique_ptr` 持有，`shutdown()` 后 `get_device()`/`get_renderer()` 返回 `nullptr`。
- 析构函数在 `m_initialized` 为 true 时自动 `shutdown()`；重复 `shutdown()` 安全（未初始化时直接返回）。
- `m_rhi_device` 为裸指针，悬垂风险由注入方保证。

## 6 旧版兼容接口

本模块无 deprecated 接口。基类 `ui_context` 的虚函数即全部契约；`set_should_close(bool)` 为基类之外的扩展接口，无历史替代写法。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

### 7.1 自建上下文的最小帧循环

```cpp
#include <UI/Window/backend/rhi/rhi_ui_context.h>

int main() {
    ui::ui_config config;
    config.width = 1280;
    config.height = 720;
    config.title = "rhi demo";

    ui::rhi_ui_context ctx;
    if (!ctx.initialize(config)) {          // ① 自建模式，begin_frame 会清屏
        return 1;
    }
    while (!ctx.should_close()) {
        ctx.begin_frame();                  // ② 计时 + 渲染器 begin_frame + 清屏
        // 在此提交绘制，事件用 ctx.dispatch_event(event) 推入
        ctx.end_frame();
        ctx.present();                      // ③ 提交命令，不 swap
    }
    ctx.shutdown();
    return 0;
}
```

### 7.2 外部窗口 + 注入 RHI 设备

```cpp
#include <UI/Window/backend/rhi/rhi_ui_context.h>
#include <rhi/device.h>

void attach_external(ui::rhi_ui_context& ctx, void* sdl_window, rhi::device* dx_device) {
    ctx.set_rhi_device(dx_device);          // ① 必须先注入设备
    ctx.set_external_sdl_semantics(true);   // ② 句柄确为 SDL_Window* 时声明语义
    if (!ctx.initialize_from_native(sdl_window)) {
        return;                             // 初始化失败
    }
    ctx.set_size(1920, 1080);               // ③ 校正真实尺寸（初始化用默认 800x600）
    ctx.set_clear_color({0, 0, 0, 255});
}
```

### 7.3 事件注册与覆盖语义

```cpp
#include <UI/Window/backend/rhi/rhi_ui_context.h>

void setup_events(ui::rhi_ui_context& ctx) {
    ctx.add_event_listener(ui::ui_event_type::mouse_button_down,
        [](const ui::ui_event& e) { /* 处理按下 */ });
    // 同类型再次注册会覆盖上一个 handler
    ctx.add_event_listener(ui::ui_event_type::mouse_button_down,
        [](const ui::ui_event& e) { /* 只有这个生效 */ });
    ctx.process_events();                   // 空实现，事件靠外部 dispatch_event 推入
}
```

## 8 常见问题

**为什么调用 `process_events()` 之后收不到任何事件？**
`process_events()` 是空实现，本类不主动拉取事件源。事件必须由外部代码（窗口适配器或宿主消息循环）构造 `ui_event` 后调用 `dispatch_event()` 推入。

**为什么 `begin_frame()` 之后背景没有被清掉？**
外部窗口模式下 `m_owns_context` 为 false，`begin_frame()` 只调用渲染器的 `begin_frame()`，清屏由外部适配器负责。自建模式（`initialize()`）才会自动 `clear(m_clear_color)`。

**窗口位置、最小化、置顶这些接口为什么不起作用？**
默认走「写缓存 + 空转」软实现。需要同时满足三个条件才下放真实窗口：调用方先 `set_external_sdl_semantics(true)`、编译期定义 `MYLIB_SDL2_FOUND`、`initialize_from_native()` 传入的句柄确为 `SDL_Window*`。任一不满足时 setter 只写缓存，getter 读缓存。

**`set_title()` 之后外部窗口标题没变？**
`set_title()` 只更新 `m_title` 缓存并供 `get_title()` 读回，不会调用 SDL 或任何窗口系统 API。改真实标题需要宿主侧自行处理。

**`set_rhi_device()` 应该在什么时候调用？**
必须在 `initialize_from_native()` 之前。初始化时若 `m_rhi_device` 已置位，渲染器走 RHI-only 路径并按设备后端选着色器源码；初始化之后再注入不会重建渲染器。

**`get_native_window_id()` 返回 0 是 bug 吗？**
不是异常。该值取自 `SDL_GetWindowID`，仅在「声明 SDL 语义 + SDL 可用 + 句柄非空」时非零，其余情况按实现返回 0。
