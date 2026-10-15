# sdl2_context 模块手册

> 模块文件：include/UI/Window/backend/sdl2/sdl2_context.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：SDL2 UI 上下文，管理窗口、渲染器、设备的生命周期，驱动事件循环与帧循环。
> 交叉链接：[core/ui_context.md §4](../../core/ui_context.md)、[sdl2_device.md §1](sdl2_device.md)、[sdl2_renderer.md §1](sdl2_renderer.md)、[sdl2_event_converter.md §1](sdl2_event_converter.md)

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
> 1. `initialize()` 的失败路径全部抛 `ui_error`（SDL_Init、IMG_Init、TTF_Init、SDL_CreateWindow、SDL_CreateRenderer），返回值恒为 true。`initialize_from_native()` 才用 false 表示失败。
> 2. `initialize()` 进程级初始化 SDL/IMG/TTF；`shutdown()` 在 `m_owns_window` 为 true 时调用 `TTF_Quit`/`IMG_Quit`/`SDL_Quit`，会波及同进程其他 SDL 使用方。
> 3. `initialize_from_native()` 不调用 `SDL_Init`/`IMG_Init`/`TTF_Init`，宿主必须保证 SDL 环境已就绪。
> 4. `handle_sdl_event()` 只认 `SDL_WINDOWEVENT_RESIZED`，不认 `SDL_WINDOWEVENT_SIZE_CHANGED`，与 [sdl2_event_converter.md §5](sdl2_event_converter.md) 的双事件处理不一致，最大化/全屏回投 SIZE_CHANGED 时不触发重排。
> 5. `set_vsync()` 只写 `m_config.vsync`，运行时对交换链无效；`set_always_on_top()` 只记录状态，不下发。
> 6. `set_borderless()` 仅当 `m_owns_window && m_owns_renderer` 才重建窗口；宿主模式拒绝执行并向 stderr 打印 `[WARN]`。重建的新渲染器只带 `SDL_RENDERER_ACCELERATED`，不带 vsync 标志。
> 7. 渲染器创建无软件回退，`SDL_RENDERER_ACCELERATED` 失败即抛异常。

## 1 模块定位

`sdl2_context` 继承 [core/ui_context.md §4](../../core/ui_context.md) 的 `ui_context` 契约，是 SDL2 后端的窗口与渲染入口。它持有 `SDL_Window*` 与 `SDL_Renderer*`，内建 [sdl2_device.md](sdl2_device.md)（其内再建 [sdl2_renderer.md](sdl2_renderer.md)），事件从 `SDL_PollEvent` 拉取并翻译后派发给注册的 handler。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_context.md](../../core/ui_context.md) | 上下文基类契约 | 继承并 override 全部虚函数 |
| [sdl2_device.md](sdl2_device.md) | 资源工厂 | `std::unique_ptr<sdl2_device>` 持有 |
| [sdl2_renderer.md](sdl2_renderer.md) | 绘制 | 经 `m_device->get_renderer()` 访问 |
| [sdl2_event_converter.md](sdl2_event_converter.md) | 独立事件转换器 | 本类内另有私有 `handle_sdl_event` 翻译逻辑，两套规则不完全一致 |

设计要点：

1. 所有权显式标记。`m_owns_window` 与 `m_owns_renderer` 决定 shutdown 时销毁哪些句柄，宿主共享的资源一律不销毁（W1/W2 修复注释）。
2. 失败即抛。初始化链路任何一步失败都抛 `ui_error` 并回滚已初始化的子系统。
3. 事件翻译内嵌。`handle_sdl_event` 直接把 SDL 事件翻成 `ui_event` 后走单 handler 表派发。

## 2 引入方式与依赖

```cpp
#include <UI/Window/backend/sdl2/sdl2_context.h>
```

头文件内部引入树：

```text
sdl2_context.h
├── 宏：SDL_MAIN_HANDLED（防止 SDL2 重定义 main，Linux 上否则会崩溃）
├── #include "../../core/ui_context.h"   → include/UI/Window/core/ui_context.h
├── #include "sdl2_device.h"             → include/UI/Window/backend/sdl2/sdl2_device.h
├── #include "sdl2_renderer.h"           → include/UI/Window/backend/sdl2/sdl2_renderer.h
├── <SDL2/SDL.h> <SDL2/SDL_image.h> <SDL2/SDL_ttf.h>
└── 标准库：<algorithm> <chrono> <cstdio> <unordered_map> <vector>
```

| 依赖 | 用途 |
|---|---|
| SDL2 / SDL_image / SDL_ttf | 窗口、渲染器、图片与字体子系统 |
| mylib_ui_sdl2 | 链接目标（构建目标 mylib_ui_sdl2） |

## 3 类型定义

本模块不定义新类型。成员字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_initialized` | bool | false | 是否已初始化 |
| `m_owns_window` | bool | true | 自建窗口标志，外部窗口模式置 false |
| `m_should_close` | bool | false | 关闭请求 |
| `m_config` | `ui_config` | 默认构造 | 配置缓存 |
| `m_clear_color` | `color` | `color::from_hex(0x1E1E1E)` | 清屏色 |
| `m_window` | `SDL_Window*` | `nullptr` | 窗口句柄 |
| `m_renderer` | `SDL_Renderer*` | `nullptr` | 渲染器句柄 |
| `m_owns_renderer` | bool | true | 渲染器是否自建（W2 修复字段） |
| `m_device` | `std::unique_ptr<sdl2_device>` | 空 | 内建设备 |
| `m_always_on_top` | bool | false | 置顶状态缓存 |
| `m_event_handlers` | `std::unordered_map<ui_event_type, ui_event_handler>` | 空 | 一类型一 handler |
| `m_frame_time` | float | 0.0f | 上一帧毫秒数 |

## 4 API 参考

### 4.1 初始化与生命周期

#### `bool initialize(const ui_config& config)`

```cpp
bool initialize(const ui_config& config) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| config | `const ui_config&` | 窗口与渲染配置，整体存入 `m_config` |

- 成功值：`true`（已初始化时重复调用直接返回 true）。
- 失败值：无，失败一律抛 `ui_error`。
- 处理流程（与实现一致）：
  1. `SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS)`，失败抛 `"SDL_Init failed: ..."`。
  2. `IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG)`，返回 0 时 `SDL_Quit()` 后抛 `"IMG_Init failed: ..."`。
  3. `TTF_Init()`，非 0 时 `IMG_Quit(); SDL_Quit();` 后抛 `"TTF_Init failed: ..."`。
  4. 组装窗口标志：`SDL_WINDOW_SHOWN` 基础上按 config 追加 `RESIZABLE`、`ALLOW_HIGHDPI`、`BORDERLESS`、`FULLSCREEN_DESKTOP`、`ALWAYS_ON_TOP`；`config.x/y == -1` 映射 `SDL_WINDOWPOS_CENTERED`。
  5. `SDL_CreateWindow`，失败回滚 TTF/IMG/SDL 后抛 `"SDL_CreateWindow failed: ..."`。
  6. 渲染器标志 `SDL_RENDERER_ACCELERATED`，`config.vsync` 为 true 时追加 `SDL_RENDERER_PRESENTVSYNC`；`SDL_CreateRenderer` 失败时销毁窗口并回滚后抛 `"SDL_CreateRenderer failed: ..."`。
  7. 置 `m_owns_renderer = true`（W2 修复），创建 `sdl2_device`。
  8. Phase 1 窗口属性：`config.min_width/min_height` 或 `max_width/max_height` 大于 0 时调用 `SDL_SetWindowMinimumSize`/`MaximumSize`；`config.opacity < 1.0f` 时 `SDL_SetWindowOpacity`。
  9. 记录起始时间，置 `m_initialized = true`、`m_owns_window = true`。

#### `bool initialize_from_native(void* window_handle, void* context_handle)`

```cpp
bool initialize_from_native(void* window_handle, void* context_handle) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| window_handle | `void*` | `SDL_Window*`，不可为空 |
| context_handle | `void*` | 可选的 `SDL_Renderer*`；为空则自建渲染器 |

- 成功值：`true`（已初始化时直接返回 true）。
- 失败值：`window_handle` 为空返回 false；自建渲染器失败返回 false。
- 处理流程（与实现一致）：
  1. 置 `m_owns_window = false`，保存窗口句柄。
  2. `context_handle` 非空：复用宿主渲染器，`m_owns_renderer = false`（shutdown 不销毁）。为空：`SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED)`，`m_owns_renderer = true`，失败时清空 `m_window` 返回 false。
  3. `SDL_GetWindowSize` 读真实尺寸写入 `m_config.width/height`，`m_config.title = "External Window"`。
  4. 创建 `sdl2_device`，记录起始时间，置 `m_initialized = true`。

> ⚠️ 本函数不做 `SDL_Init`/`IMG_Init`/`TTF_Init`，也不处理 `config` 其余字段。宿主负责 SDL 子系统初始化。

#### `void shutdown()`

- 未初始化时直接返回。处理流程（与实现一致）：
  1. `m_device.reset()`。
  2. `m_renderer` 非空且 `m_owns_renderer` 时 `SDL_DestroyRenderer` 并置空。
  3. `m_window` 非空且 `m_owns_window` 时 `SDL_DestroyWindow` 并置空。
  4. `m_owns_window` 为 true 时 `TTF_Quit(); IMG_Quit(); SDL_Quit();`。
  5. 三个标志复位（`m_owns_window`/`m_owns_renderer` 置 false，`m_initialized` 置 false）。
- 析构函数无条件调用 `shutdown()`。

#### 状态查询

| 签名 | 返回 | 说明 |
|---|---|---|
| `bool is_initialized() const` | `m_initialized` | 是否已初始化 |
| `bool owns_window() const` | `m_owns_window` | 自建窗口 true，外部窗口 false |

### 4.2 帧循环

| 签名 | 行为 |
|---|---|
| `void begin_frame()` | 未初始化直接返回。计算 `m_frame_time`（毫秒），`SDL_SetRenderDrawColor` + `SDL_RenderClear` 清屏，最后 `m_device->get_renderer()->reset_stats()` |
| `void end_frame()` | 未初始化直接返回。`m_device->get_renderer()->flush()` |
| `void present()` | 未初始化直接返回。`SDL_RenderPresent(m_renderer)` |

外部窗口模式同样在 `begin_frame()` 清屏，清屏色为 `m_clear_color`。

### 4.3 窗口与配置

| 签名 | 返回 | 行为 |
|---|---|---|
| `int get_width() const` | 宽 | 有窗口 `SDL_GetWindowSize` 取实时值，否则 `m_config.width` |
| `int get_height() const` | 高 | 同上 |
| `float get_scale_factor() const` | 缩放比 | `SDL_GetRendererOutputSize` 宽 / `SDL_GetWindowSize` 宽；无窗口或渲染器返回 1.0f |
| `const std::string& get_title() const` | 标题 | `m_config.title` |
| `void set_title(const std::string& title)` | 无 | 写 `m_config.title` 并 `SDL_SetWindowTitle` |
| `void set_size(int width, int height)` | 无 | 写 config 并 `SDL_SetWindowSize` |
| `void set_vsync(bool enabled)` | 无 | 只写 `m_config.vsync`，运行时无效 |
| `bool should_close() const` | `m_should_close` | 关闭请求 |
| `const ui_config& get_config() const` | `m_config` | 配置缓存 |
| `void set_clear_color(const color& c)` | 无 | 只写 `m_clear_color`，`begin_frame` 消费 |
| `color get_clear_color() const` | `m_clear_color` | 清屏色 |

### 4.4 窗口属性（Phase 1）

以下接口直接调用 SDL，不检查 `m_window` 是否为空：

| 签名 | 行为 |
|---|---|
| `void set_position(int x, int y)` | x/y 为 -1 映射 `SDL_WINDOWPOS_CENTERED`，然后 `SDL_SetWindowPosition` |
| `void get_position(int& x, int& y) const` | `SDL_GetWindowPosition` |
| `void set_min_size(int w, int h)` | `SDL_SetWindowMinimumSize` |
| `void set_max_size(int w, int h)` | `SDL_SetWindowMaximumSize` |
| `void set_fullscreen(bool enable)` | `SDL_SetWindowFullscreen(enable ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0)` |
| `void set_opacity(float opacity)` | `SDL_SetWindowOpacity(m_window, std::clamp(opacity, 0.0f, 1.0f))` |
| `float get_opacity() const` | `SDL_GetWindowOpacity`，失败保持返回 1.0f 初值 |
| `void set_always_on_top(bool enable)` | 只写 `m_always_on_top`，SDL2 不支持运行时切换 |
| `void minimize()` | 有窗口时 `SDL_MinimizeWindow` |
| `uint32_t get_native_window_id() const` | `SDL_GetWindowID(m_window)` |

#### `void set_borderless(bool enable)`

- 处理流程（与实现一致）：
  1. `m_owns_window && m_owns_renderer` 不同时为 true：向 stderr 打印 `[WARN] sdl2_context::set_borderless 拒绝重建：窗口/渲染器由宿主持有（owns_window=%d owns_renderer=%d），不释放或重建任何宿主资源`，直接返回，状态不变。
  2. 记录旧窗口标题、位置、尺寸、标志位，按 enable 增删 `SDL_WINDOW_BORDERLESS`。
  3. `m_device.reset()` 后 `SDL_DestroyRenderer`、`SDL_DestroyWindow`。
  4. `SDL_CreateWindow` 重建窗口，`SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED)` 重建渲染器，再 `make_unique<sdl2_device>` 绑定。

> ⚠️ 重建的渲染器不带 `SDL_RENDERER_PRESENTVSYNC`，即使 `m_config.vsync` 为 true，切换边框后 vsync 丢失。窗口标志中其余位从旧窗口 `SDL_GetWindowFlags` 继承。

### 4.5 事件

| 签名 | 行为 |
|---|---|
| `void process_events()` | 未初始化直接返回；`while (SDL_PollEvent(&event)) handle_sdl_event(event)` |
| `void add_event_listener(ui_event_type type, ui_event_handler handler)` | `m_event_handlers[type] = std::move(handler)`，同类型覆盖 |
| `void remove_event_listener(ui_event_type type)` | 按类型 erase |

#### `void handle_sdl_event(const SDL_Event& sdl_event)`（私有）

| SDL 事件 | ui_event | 附加处理 |
|---|---|---|
| `SDL_QUIT` | `window_close` | `m_should_close = true` |
| `SDL_WINDOWEVENT`（RESIZED） | `window_resize(data1, data2)` | 无 |
| `SDL_WINDOWEVENT`（CLOSE） | `window_close` | `m_should_close = true` |
| `SDL_WINDOWEVENT`（其余） | 默认构造事件（type none） | 仍会派发 |
| `SDL_MOUSEBUTTONDOWN` / `UP` | `mouse_down` / `mouse_up`（x, y, button） | 无 |
| `SDL_MOUSEMOTION` | `mouse_move(x, y)` | 无 |
| `SDL_MOUSEWHEEL` | `mouse_wheel(mx, my, wheel.x, wheel.y)` | 坐标取 `SDL_GetMouseState` |
| `SDL_KEYDOWN` | `key_down(key, repeat != 0)` | 填 `scan_code` 与 `convert_sdl_modifiers` |
| `SDL_KEYUP` | `key_up(key)` | 同样填 `scan_code` 与 modifiers |
| `SDL_TEXTINPUT` | `text_input(text)` | 无窗口 ID |
| 其余 | 不派发，直接 return | 无 |

派发经 `dispatch_ui_event()`：按 `event.type` 查表，命中调用唯一 handler，未命中静默丢弃。

### 4.6 静态工具与访问器

```cpp
static ui_key_code convert_sdl_keycode(int sdl_keycode);
static int convert_sdl_modifiers(uint16_t sdl_mod);
SDL_Window* get_sdl_window() const;
SDL_Renderer* get_sdl_renderer() const;
```

| 接口 | 说明 |
|---|---|
| `convert_sdl_keycode` | SDLK_* 到 `ui_key_code` 的映射，未收录返回 `unknown`（映射表同 [sdl2_event_converter.md §4.2](sdl2_event_converter.md)） |
| `convert_sdl_modifiers` | KMOD_* 到 `ui_key_mod` 位标志：SHIFT/CTRL/ALT/CAPS/NUM 五种 |
| `get_sdl_window` / `get_sdl_renderer` | 底层句柄访问 |

### 4.7 帧统计

| 签名 | 返回 | 说明 |
|---|---|---|
| `float get_frame_time() const` | `m_frame_time` | 上一帧毫秒 |
| `float get_fps() const` | `1000.0f / m_frame_time` | `m_frame_time <= 0` 时 0.0f |
| `float get_total_time() const` | 实时秒数 | 每次调用现算 `now - m_start_time` |
| `ui_backend_type get_backend_type() const` | `ui_backend_type::sdl2` | 后端标识 |

## 5 行为详解

### 5.1 所有权与 shutdown 矩阵

| 场景 | m_owns_window | m_owns_renderer | shutdown 行为 |
|---|---|---|---|
| `initialize()` | true | true | 销毁渲染器、销毁窗口、`TTF_Quit`/`IMG_Quit`/`SDL_Quit` |
| `initialize_from_native` 传入 renderer | false | false | 只 `m_device.reset()`，宿主句柄不动 |
| `initialize_from_native` 未传 renderer | false | true | 销毁自建渲染器，窗口与 SDL 子系统不动 |

### 5.2 错误对照

| 失败点 | initialize | initialize_from_native |
|---|---|---|
| `SDL_Init` | 抛 `ui_error` | 不涉及（宿主负责） |
| `IMG_Init` | 抛 `ui_error`（先 `SDL_Quit`） | 不涉及 |
| `TTF_Init` | 抛 `ui_error`（先 `IMG_Quit`/`SDL_Quit`） | 不涉及 |
| `SDL_CreateWindow` | 抛 `ui_error`（回滚三个子系统） | 不涉及 |
| `SDL_CreateRenderer` | 抛 `ui_error`（销毁窗口并回滚） | 返回 false |

### 5.3 事件翻译的两套实现差异

| 规则 | `handle_sdl_event`（本类） | [sdl2_event_converter.md](sdl2_event_converter.md) |
|---|---|---|
| 尺寸事件 | 只认 RESIZED | RESIZED 与 SIZE_CHANGED 都认 |
| KEYUP modifiers | 填 scan_code 与 modifiers | 不填 |
| TEXTINPUT | 直接转 `text_input` 派发 | 返回 false 走特殊路由，归属焦点窗口 |
| 窗口 ID | 工厂不传 native id | 传 `out_native_id` |

同一应用混用两条事件链时行为会不一致，选择其一并保持。

### 5.4 并发与内存

- 无锁设计，全部接口假定在同一线程调用（通常为主线程）。
- `m_event_handlers` 单 handler 语义，重复注册覆盖。
- `set_borderless` 重建期间 device 被 reset 再重建，旧渲染器引用随之失效，重建前取过的 `ui_renderer*` 外部指针不可跨重建保存。

## 6 旧版兼容接口

无 deprecated 接口。`m_owns_renderer`（W2）与 `set_borderless` 的宿主保护（W1）是对旧缺陷的修复注释，不提供兼容开关。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

### 7.1 自建窗口的最小循环

```cpp
#include <UI/Window/backend/sdl2/sdl2_context.h>
#include <cstdio>

int main() {
    ui::ui_config config;
    config.width = 800;
    config.height = 600;
    config.title = "sdl2 demo";
    config.vsync = true;

    ui::sdl2_context ctx;
    try {
        ctx.initialize(config);              // ① 失败抛 ui_error
    } catch (const ui::ui_error& e) {
        std::printf("%s\n", e.what());
        return 1;
    }
    ctx.add_event_listener(ui::ui_event_type::window_close,
        [&ctx](const ui::ui_event&) { /* 关闭请求已置 should_close */ });
    while (!ctx.should_close()) {
        ctx.process_events();                // ② SDL_PollEvent 拉取并派发
        ctx.begin_frame();                   // ③ 清屏
        ctx.end_frame();                     // flush
        ctx.present();                       // SDL_RenderPresent
    }
    ctx.shutdown();                          // 销毁窗口并 SDL_Quit
    return 0;
}
```

### 7.2 接入宿主窗口

```cpp
#include <UI/Window/backend/sdl2/sdl2_context.h>

bool attach(ui::sdl2_context& ctx, SDL_Window* win, SDL_Renderer* renderer) {
    // 宿主已 SDL_Init/IMG_Init/TTF_Init
    return ctx.initialize_from_native(win, renderer);   // ① 复用宿主渲染器
    // shutdown 时 ctx 不销毁 win/renderer，也不调用 SDL_Quit
}
```

### 7.3 切换无边框（自建模式）

```cpp
#include <UI/Window/backend/sdl2/sdl2_context.h>

void toggle_borderless(ui::sdl2_context& ctx) {
    ctx.set_borderless(true);   // ① 自建窗口+渲染器时就地重建
    // 宿主模式下不生效，stderr 有 [WARN] 拒绝重建
    // 重建后 vsync 标志丢失，需要时重新评估
}
```

## 8 常见问题

**`initialize()` 失败为什么是异常而不是 false？**
本实现的失败路径全部 `throw ui_error`，函数只有成功一条返回路径。调用方用 try/catch 处理初始化失败；`initialize_from_native()` 才按 false 表示失败。

**shutdown 之后同进程其他 SDL 窗口为什么出问题？**
`m_owns_window` 为 true 时 shutdown 会执行 `TTF_Quit`/`IMG_Quit`/`SDL_Quit`，这些是进程级操作。多上下文共存时只有其中一个应当是「自建」上下文，其余用 `initialize_from_native()`。

**窗口最大化后控件没有重排？**
`handle_sdl_event()` 只认 `SDL_WINDOWEVENT_RESIZED`。Windows 上全屏/最大化可能只回投 `SIZE_CHANGED`，该事件被忽略。需要兼容时改用 [sdl2_event_converter.md §5](sdl2_event_converter.md) 的双事件规则。

**`set_vsync()` 调用后为什么没有效果？**
它只更新 `m_config.vsync`。vsync 由 `SDL_CreateRenderer` 的 `SDL_RENDERER_PRESENTVSYNC` 标志决定，运行时无法切换；`set_borderless` 重建的渲染器也不带该标志。

**`set_borderless()` 为什么拒绝执行并打 WARN？**
窗口或渲染器来自宿主（`initialize_from_native`）时就地重建会释放宿主句柄，宿主随后的二次释放会崩溃。W1 修复选择拒绝重建并保持现状，只在双自有时才重建。

**事件 handler 为什么只有一个生效？**
`add_event_listener` 按 `ui_event_type` 存进 map，同类型后注册的覆盖先注册的。需要多播时在自己的 handler 里分发。
