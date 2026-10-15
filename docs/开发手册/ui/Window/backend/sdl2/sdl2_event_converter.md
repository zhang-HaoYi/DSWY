# sdl2_event_converter 模块手册

> 模块文件：include/UI/Window/backend/sdl2/sdl2_event_converter.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：把 SDL_Event 转换为 ui_event，从 window_manager.cpp 提取而来的独立转换器（P3-2）。
> 交叉链接：[core/event_converter.md §4](../../core/event_converter.md)、[core/ui_event.md §3](../../core/ui_event.md)、[sdl2_context.md §5](sdl2_context.md)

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
> 1. `SDL_TEXTINPUT` 在 `convert()` 中返回 false，文本输入走 `handle_special_event()` 特殊路由，事件归属 `focused_window` 参数指定的窗口，不归属事件自带的窗口 ID。
> 2. 滚轮事件（`SDL_MOUSEWHEEL`）的坐标取自 `SDL_GetMouseState()` 的当前鼠标位置，SDL 滚轮事件本身不携带坐标。
> 3. `SDL_KEYDOWN` 会填 modifiers（Shift/Control/Alt/CapsLock/NumLock），`SDL_KEYUP` 不填。
> 4. `extract_window_id_impl()` 中处理 TEXTINPUT 返回 0 的分支位于范围判断之后，对 TEXTINPUT 不可达；TEXTINPUT 实际走 `e.type >= SDL_KEYDOWN && e.type <= SDL_MOUSEWHEEL` 分支读 `e.key.windowID`。
> 5. `convert_window_event()` 同时认 `RESIZED` 与 `SIZE_CHANGED`（问题 3 修复注释），重复触发由 `scene::on_resize` 的幂等重排吸收。

## 1 模块定位

`sdl2_event_converter` 实现 [core/event_converter.md §4](../../core/event_converter.md) 的 `event_converter` 接口，只做一件事：把 SDL 事件翻译成 `ui_event`。窗口路由、焦点判定、控件命中都不在本模块，由 window_manager 与 window_context 负责。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/event_converter.md](../../core/event_converter.md) | 转换器接口 `event_converter` | 继承并实现全部虚函数 |
| [core/ui_event.md](../../core/ui_event.md) | `ui_event` 与工厂函数 | 输出目标，调用 `ui_event::mouse_down` 等工厂 |
| [sdl2_context.md](sdl2_context.md) | SDL2 上下文与事件循环 | 在事件循环中调用本转换器 |
| window_manager（window_manager.md） | 窗口路由 | 本类代码即从 window_manager.cpp 提取（P3-2） |

设计要点：

1. 转换器无状态。全部函数为 const 或静态，不保存任何 SDL 上下文。
2. 特殊路由与常规转换分离。`needs_special_routing()` 标记的事件由 `handle_special_event()` 单独处理，避免 `convert()` 在窗口归属上做错误假设。
3. 键码转换公开静态。`convert_keycode()` 是 public static，供测试与其他组件复用。

## 2 引入方式与依赖

```cpp
#include <UI/Window/backend/sdl2/sdl2_event_converter.h>
```

头文件内部引入树：

```text
sdl2_event_converter.h
├── #include "../../core/event_converter.h"   → include/UI/Window/core/event_converter.h（基类）
└── <SDL2/SDL.h>                               → SDL2 事件定义（前置定义 SDL_MAIN_HANDLED）
```

| 依赖 | 用途 |
|---|---|
| SDL2 | `SDL_Event`、`SDL_GetMouseState`、`SDLK_*`、`KMOD_*` |
| include/UI/Window/core/ | `event_converter`、`ui_event`、`ui_key_code`、`ui_key_mod`、`window_id` |
| mylib_ui_sdl2 | 链接目标（构建目标 mylib_ui_sdl2） |

## 3 类型定义

本模块不定义新类型。修饰键映射由私有静态函数 `convert_sdl_modifiers(uint16_t)` 完成：

| SDL 修饰位 | 映射到 `ui_key_mod` |
|---|---|
| `KMOD_SHIFT` | `ui_key_mod::shift` |
| `KMOD_CTRL` | `ui_key_mod::ctrl` |
| `KMOD_ALT` | `ui_key_mod::alt` |
| `KMOD_CAPS` | `ui_key_mod::caps_lock` |
| `KMOD_NUM` | `ui_key_mod::num_lock` |

结果为按位或的 int。其余 KMOD 位（GUI、模式等）不映射。

## 4 API 参考

### 4.1 核心接口

#### `bool convert(const void* native_event, ui_event& out_event, uint32_t& out_native_id)`

```cpp
bool convert(const void* native_event, ui_event& out_event, uint32_t& out_native_id) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| native_event | `const void*` | 实际为 `const SDL_Event*`，内部 `static_cast` 解引用 |
| out_event | `ui_event&` | 输出的 UI 事件 |
| out_native_id | `uint32_t&` | 输出窗口 ID（`extract_window_id_impl` 的结果） |

- 成功值：`true`，且 out_event 为转换后的事件。
- 失败值：`false`，表示不处理（TEXTINPUT 走特殊路由，其余 SDL 事件类型不支持）。
- 处理流程（与实现一致）：
  1. 先写 `out_native_id = extract_window_id_impl(e)`。
  2. 按 `e.type` 分派（见下表），命中即构造 `ui_event` 并返回 true。
  3. `SDL_TEXTINPUT` 与 default 分支返回 false。

| SDL 事件 | 构造的 ui_event | 备注 |
|---|---|---|
| `SDL_QUIT` | `ui_event(ui_event_type::window_close)`，`source_window_id = 0` | 全局退出 |
| `SDL_WINDOWEVENT` | 转 `convert_window_event()` | 只认 RESIZED/SIZE_CHANGED/CLOSE |
| `SDL_MOUSEBUTTONDOWN` | `ui_event::mouse_down(x, y, button, out_native_id)` | button 为 `e.button.button` |
| `SDL_MOUSEBUTTONUP` | `ui_event::mouse_up(x, y, button, out_native_id)` | 同上 |
| `SDL_MOUSEMOTION` | `ui_event::mouse_move(x, y, out_native_id)` | `e.motion.x/y` |
| `SDL_MOUSEWHEEL` | `ui_event::mouse_wheel(mx, my, e.wheel.x, e.wheel.y, out_native_id)` | 坐标取 `SDL_GetMouseState` |
| `SDL_KEYDOWN` | `ui_event::key_down(key, e.key.repeat != 0, out_native_id)` + modifiers | 见下 |
| `SDL_KEYUP` | `ui_event::key_up(key, out_native_id)` | 不填 modifiers |
| `SDL_TEXTINPUT` | 返回 false | 走 `handle_special_event` |

KEYDOWN 分支在构造后取出 `out_event.key()`，非空时写入 `convert_sdl_modifiers(e.key.keysym.mod)`。

#### `ui_event handle_special_event(const void* native_event, window_id focused_window) const`

```cpp
ui_event handle_special_event(const void* native_event, window_id focused_window) const override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| native_event | `const void*` | `const SDL_Event*` |
| focused_window | `window_id` | 当前焦点窗口，事件归属此窗口 |

- 成功值：`SDL_TEXTINPUT` 且 `focused_window.is_valid()` 时返回 `ui_event::text_input(e.text.text, 0)` 并把 `source_window_id` 置为 `focused_window.value()`。
- 失败值：其余情况返回 `ui_event(ui_event_type::none)`。

#### 其余接口

| 签名 | 返回 | 说明 |
|---|---|---|
| `uint32_t get_event_type(const void* native_event) const` | `SDL_Event::type` | 原生事件类型号 |
| `bool has_window_id(uint32_t event_type) const` | false 当 `SDL_QUIT` 或 `SDL_TEXTINPUT` | 其余为 true |
| `uint32_t extract_window_id(const void* native_event) const` | 窗口 ID | 转发 `extract_window_id_impl` |
| `bool is_quit_event(uint32_t event_type) const` | `event_type == SDL_QUIT` | 退出判定 |
| `bool is_text_input_event(uint32_t event_type) const` | `event_type == SDL_TEXTINPUT` | 文本输入判定 |
| `bool needs_special_routing(uint32_t event_type) const` | `event_type == SDL_TEXTINPUT` | 需要特殊路由的类型 |
| `const char* name() const` | `"SDL2"` | 转换器名称 |

### 4.2 键码转换

```cpp
static ui_key_code convert_keycode(int sdl_keycode);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| sdl_keycode | int | SDL 键码（`SDLK_*`） |

- 返回值：对应 `ui_key_code`；未收录的键码返回 `ui_key_code::unknown`。
- 映射表：

| SDL 键码 | ui_key_code |
|---|---|
| `SDLK_RETURN` / `SDLK_ESCAPE` / `SDLK_BACKSPACE` / `SDLK_TAB` / `SDLK_SPACE` | `enter` / `escape` / `backspace` / `tab` / `space` |
| `SDLK_UP` / `SDLK_DOWN` / `SDLK_LEFT` / `SDLK_RIGHT` | `up` / `down` / `left` / `right` |
| `SDLK_INSERT` / `SDLK_DELETE` / `SDLK_HOME` / `SDLK_END` | `insert` / `delete_key` / `home` / `end` |
| `SDLK_PAGEUP` / `SDLK_PAGEDOWN` | `page_up` / `page_down` |
| `SDLK_a` 至 `SDLK_z` | `a` 至 `z` |
| `SDLK_0` 至 `SDLK_9` | `num0` 至 `num9` |
| `SDLK_F1` 至 `SDLK_F12` | `f1` 至 `f12` |
| `SDLK_LSHIFT` / `SDLK_RSHIFT` | `left_shift` / `right_shift` |
| `SDLK_LCTRL` / `SDLK_RCTRL` | `left_control` / `right_control` |
| `SDLK_LALT` / `SDLK_RALT` | `left_alt` / `right_alt` |
| 其余 | `unknown` |

## 5 行为详解

### 5.1 窗口 ID 提取规则

`extract_window_id_impl(const SDL_Event& e)` 的分支顺序（与实现一致）：

| 顺序 | 条件 | 返回 |
|---|---|---|
| 1 | `e.type == SDL_WINDOWEVENT` | `e.window.windowID` |
| 2 | `e.type` 在 `[SDL_KEYDOWN, SDL_MOUSEWHEEL]` 范围 | `e.key.windowID` |
| 3 | `e.type == SDL_TEXTINPUT` | 0（对 TEXTINPUT 不可达，见下） |
| 4 | 其余 | 0 |

> ⚠️ 分支 3 位于分支 2 之后，而 `SDL_TEXTINPUT` 的类型值落在 `[SDL_KEYDOWN, SDL_MOUSEWHEEL]` 范围内，TEXTINPUT 会先命中分支 2。分支 2 读的是 `e.key.windowID`；SDL 各事件结构体的 windowID 字段位置一致，读出的值通常是该事件的真实窗口 ID，与注释「无 windowID 返回 0」的意图不符。`convert()` 仍会把该值写进 `out_native_id`，而 `handle_special_event()` 忽略它并改用 `focused_window`。

### 5.2 窗口事件转换

`convert_window_event()` 只处理三类：

| SDL 窗口事件 | ui_event | 说明 |
|---|---|---|
| `SDL_WINDOWEVENT_RESIZED` | `ui_event::window_resize(data1, data2, native_id)` | 用户拖拽或 API 改尺寸 |
| `SDL_WINDOWEVENT_SIZE_CHANGED` | 同上 | 与 RESIZED 并列，修复注释：RHI 后端最大化（`SDL_SetWindowFullscreen`）在 Windows 上常只回投 SIZE_CHANGED |
| `SDL_WINDOWEVENT_CLOSE` | `ui_event::window_close(native_id)` | 关闭请求 |
| 其余 | 返回 false | 转换器不处理 |

两个尺寸事件重复触发无害，`scene::on_resize` 的重排是幂等的。

### 5.3 键盘事件差异

| 事件 | key 内容 | modifiers |
|---|---|---|
| `SDL_KEYDOWN` | `convert_keycode(e.key.keysym.sym)`，repeat 为 `e.key.repeat != 0` | 填 `convert_sdl_modifiers(e.key.keysym.mod)` |
| `SDL_KEYUP` | `convert_keycode(e.key.keysym.sym)` | 不填（保持默认 0） |

上层若在 KEYUP 阶段依赖修饰键状态，需要自行缓存 KEYDOWN 的 modifiers 或调用 `SDL_GetModState`。

## 6 旧版兼容接口

无 deprecated 接口。类注释标注本实现来自 window_manager.cpp 的提取（P3-2），旧的内联转换逻辑不在本模块保留。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

### 7.1 转换一个鼠标事件

```cpp
#include <UI/Window/backend/sdl2/sdl2_event_converter.h>

int main() {
    ui::sdl2_event_converter conv;
    SDL_Event e{};
    e.type = SDL_MOUSEBUTTONDOWN;
    e.button.x = 100;
    e.button.y = 50;
    e.button.button = SDL_BUTTON_LEFT;

    ui::ui_event out;
    uint32_t native_id = 0;
    if (conv.convert(&e, out, native_id)) {   // ① true 表示已转换
        // out 为 mouse_down(100, 50, SDL_BUTTON_LEFT, native_id)
    }
    return 0;
}
```

### 7.2 文本输入走特殊路由

```cpp
#include <UI/Window/backend/sdl2/sdl2_event_converter.h>

ui::ui_event route_text_input(const ui::sdl2_event_converter& conv,
                              const SDL_Event& e,
                              ui::window_id focused) {
    if (conv.needs_special_routing(e.type)) {       // ① TEXTINPUT 判定
        return conv.handle_special_event(&e, focused);  // ② 归属焦点窗口
    }
    return ui::ui_event(ui::ui_event_type::none);
}
```

### 7.3 键码映射与修饰键

```cpp
#include <UI/Window/backend/sdl2/sdl2_event_converter.h>

int main() {
    ui::ui_key_code k = ui::sdl2_event_converter::convert_keycode(SDLK_a);  // a
    (void)k;

    SDL_Event e{};
    e.type = SDL_KEYDOWN;
    e.key.keysym.sym = SDLK_c;
    e.key.keysym.mod = KMOD_CTRL;
    e.key.repeat = 0;

    ui::ui_event out;
    uint32_t id = 0;
    ui::sdl2_event_converter conv;
    conv.convert(&e, out, id);
    // out.key()->modifiers 含 ui_key_mod::ctrl
    return 0;
}
```

## 8 常见问题

**为什么 `convert()` 对文本输入返回 false？**
SDL_TEXTINPUT 事件不按事件自带窗口 ID 路由，统一交给 `handle_special_event()` 归属到 `focused_window`。返回 false 是在告诉调用方：这不是常规转换结果，请走特殊路由。

**滚轮事件里的鼠标坐标为什么和滚轮位置不一致？**
`convert()` 用 `SDL_GetMouseState()` 取转换时刻的全局鼠标位置，SDL 的滚轮事件结构不携带坐标。窗口相对坐标与屏幕坐标的换算由调用方负责。

**为什么 KEYUP 事件里看不到 Shift/Control 状态？**
只有 KEYDOWN 分支调用 `convert_sdl_modifiers()` 填充 modifiers，KEYUP 分支保持默认值 0。需要持续跟踪修饰键时缓存 KEYDOWN 状态。

**窗口最大化后控件没有重排怎么办？**
确认使用的实现已包含「问题 3 修复」：`convert_window_event()` 同时认 `SDL_WINDOWEVENT_RESIZED` 与 `SDL_WINDOWEVENT_SIZE_CHANGED`。只认 RESIZED 的旧写法会丢掉 Windows 上最大化的尺寸事件。
