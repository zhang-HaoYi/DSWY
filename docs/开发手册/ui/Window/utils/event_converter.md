# event_converter 模块手册（utils）

> 模块文件：include/UI/Window/utils/event_converter.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：把 RHI 层 `win::event` 系列事件转换为 UI 层 `ui_event` 的静态工具类。
> 交叉链接：[core/ui_event.md §4](../core/ui_event.md)、[core/event_converter.md §1](../core/event_converter.md)、[backend/sdl2/sdl2_event_converter.md §1](../backend/sdl2/sdl2_event_converter.md)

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
> 1. `rhi_event_converter` 是纯静态工具类，与 [core/event_converter.md §1](../core/event_converter.md) 的 `event_converter` 基类没有继承关系，也不实现其虚接口。
> 2. `convert()` 对未收录的 `win::event_type` 返回默认构造的 `ui_event()`，调用方需自行过滤。
> 3. `convert()` 内部用 `static_cast` 把基类引用转到具体派生事件类，依赖 `get_type()` 与对象真实类型一致；类型不符时是未定义行为，无 RTTI 校验。
> 4. `convert_batch()` 对 `std::unique_ptr<win::event>` 元素直接解引用，空指针元素会导致崩溃，调用方保证元素非空。
> 5. 转换出的 `ui_event` 不携带窗口 ID（`ui_event::create_*` 工厂无窗口参数），多窗口场景需调用方补填 `source_window_id`。
> 6. 头文件使用 `std::vector`/`std::unique_ptr` 但未直接 include `<vector>`/`<memory>`，依赖传递包含，单独使用时建议自行补 include。

## 1 模块定位

`rhi_event_converter` 把 RHI 窗口层（include/rhi/window/event.h 的 `win::event` 家族）的事件翻译成 [core/ui_event.md §4](../core/ui_event.md) 的 `ui_event`，服务于 RHI 后端接入 UI 的事件链路。它与 [backend/sdl2/sdl2_event_converter.md](../backend/sdl2/sdl2_event_converter.md) 是两条并行的转换路径，前者吃 RHI 事件，后者吃 SDL_Event。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_event.md](../core/ui_event.md) | `ui_event` 与 `create_*` 工厂 | 输出目标 |
| [core/event_converter.md](../core/event_converter.md) | 转换器抽象基类 | 无继承关系，仅主题相关 |
| include/rhi/window/event.h | `win::event` 家族 | 输入源 |
| [backend/rhi/rhi_ui_context.md §4.5](../backend/rhi/rhi_ui_context.md) | 事件派发 | 转换结果经 `dispatch_event` 推入 |

设计要点：

1. 全静态函数，无实例状态。
2. 一对一映射。每个 win 事件类型对应一个 `convert_*` 静态函数，`convert()` 只做分派。
3. 批量接口。`convert_batch()` 一次转换整个事件队列。

## 2 引入方式与依赖

```cpp
#include <UI/Window/utils/event_converter.h>
```

头文件内部引入树：

```text
event_converter.h
├── #include "../core/ui_event.h"            → include/UI/Window/core/ui_event.h（ui_event 与工厂）
└── #include "../../../rhi/window/event.h"   → include/rhi/window/event.h（win::event 家族）
```

| 依赖 | 用途 |
|---|---|
| include/rhi/window/ | RHI 窗口事件类型 |
| `std::vector` / `std::unique_ptr` | `convert_batch` 签名（传递包含） |

## 3 类型定义

本模块不定义新类型。输入的 `win::event_type` 与 `convert()` 的对应关系：

| `win::event_type` | 处理函数 | 输出 ui_event |
|---|---|---|
| `mouse_button_down` | `convert_mouse_down` | `create_mouse_down` |
| `mouse_button_up` | `convert_mouse_up` | `create_mouse_up` |
| `mouse_motion` | `convert_mouse_move` | `create_mouse_move` |
| `mouse_wheel` | `convert_mouse_wheel` | `create_mouse_wheel` |
| `key_down` | `convert_key_down` | `create_key_down` |
| `key_up` | `convert_key_up` | `create_key_up` |
| `text_input` | `convert_text_input` | `create_text_input` |
| `window_resized` | `convert_window_resize` | `create_window_resize` |
| 其余 | 无 | 默认构造 `ui_event()` |

## 4 API 参考

全部接口为 `public static`。

### 4.1 鼠标事件

| 签名 | 取值来源 | 输出 |
|---|---|---|
| `static ui_event convert_mouse_down(const win::mouse_button_down_event& e)` | `e.get_x()`, `e.get_y()`, `static_cast<int>(e.get_button())` | `ui_event::create_mouse_down(x, y, button)` |
| `static ui_event convert_mouse_up(const win::mouse_button_up_event& e)` | 同上 | `ui_event::create_mouse_up(x, y, button)` |
| `static ui_event convert_mouse_move(const win::mouse_motion_event& e)` | `e.get_x()`, `e.get_y()` | `ui_event::create_mouse_move(x, y)` |
| `static ui_event convert_mouse_wheel(const win::mouse_wheel_event& e)` | `e.get_x()`, `e.get_y()`, `e.get_wheel_x()`, `e.get_wheel_y()` | `ui_event::create_mouse_wheel(x, y, wheel_x, wheel_y)` |

### 4.2 键盘与文本

| 签名 | 取值来源 | 输出 |
|---|---|---|
| `static ui_event convert_key_down(const win::key_down_event& e)` | `e.get_keycode()`, `e.get_scancode()`, `e.get_mod()`, `e.is_repeat()` | `ui_event::create_key_down(keycode, scancode, mod, repeat)` |
| `static ui_event convert_key_up(const win::key_up_event& e)` | `e.get_keycode()`, `e.get_scancode()`, `e.get_mod()` | `ui_event::create_key_up(keycode, scancode, mod)` |
| `static ui_event convert_text_input(const win::text_input_event& e)` | `e.get_text()` | `ui_event::create_text_input(text)` |

键盘事件保留扫描码、修饰键与重复标志，语义比 [backend/sdl2/sdl2_event_converter.md §5.3](../backend/sdl2/sdl2_event_converter.md) 的 KEYUP 分支更完整。

### 4.3 窗口事件

| 签名 | 取值来源 | 输出 |
|---|---|---|
| `static ui_event convert_window_resize(const win::window_resize_event& e)` | `e.get_width()`, `e.get_height()` | `ui_event::create_window_resize(width, height)` |

### 4.4 分派与批量

#### `static ui_event convert(const win:: event& e)`

| 参数 | 类型 | 说明 |
|---|---|---|
| e | `const win::event&` | RHI 事件基类引用 |

- 成功值：对应类型的 `ui_event`。
- 失败值：未收录类型返回默认构造 `ui_event()`。
- 处理流程（与实现一致）：
  1. `switch (e.get_type())` 命中八个已知类型之一。
  2. `static_cast` 到对应派生类引用，调用 `convert_*`。
  3. default 返回 `ui_event()`。

#### `static std::vector<ui_event> convert_batch(const std::vector<std::unique_ptr<win::event>>& rhi_events)`

| 参数 | 类型 | 说明 |
|---|---|---|
| rhi_events | `const std::vector<std::unique_ptr<win::event>>&` | 事件指针队列，元素须非空 |

- 返回值：与输入等长的 `std::vector<ui_event>`（`reserve` 后逐个 `push_back`）。
- 未收录类型的事件在结果中表现为默认构造的 `ui_event()`。

## 5 行为详解

### 5.1 与其他转换路径的差异

| 维度 | 本模块（RHI 事件） | [sdl2_event_converter.md](../backend/sdl2/sdl2_event_converter.md) |
|---|---|---|
| 输入 | `win::event` | `SDL_Event` |
| 接口形态 | 静态函数集 | 继承 `event_converter` 的实例 |
| 窗口 ID | 不填 | 填 `out_native_id` |
| 文本输入 | 直接转换 | 特殊路由，归属焦点窗口 |
| 尺寸事件 | `window_resized` | RESIZED 与 SIZE_CHANGED |
| 未支持类型 | 默认 `ui_event()` | `convert()` 返回 false |

### 5.2 失败与边界

| 情况 | 行为 |
|---|---|
| `e.get_type()` 不在八个已知类型中 | `convert()` 返回默认 `ui_event()` |
| `static_cast` 与真实类型不符 | 未定义行为，无检查 |
| `convert_batch` 遇到空 `unique_ptr` | 解引用崩溃 |
| win 事件 getter 返回异常值 | 原样进入 `create_*` 工厂，无校验 |

## 6 旧版兼容接口

无 deprecated 接口。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

```cpp
#include <UI/Window/utils/event_converter.h>
#include <vector>
#include <memory>

void handle(const win::event& e, ui::rhi_ui_context& ctx) {
    ui::ui_event out = ui::rhi_event_converter::convert(e);   // ① 单事件转换
    if (out.type == ui::ui_event_type::none) return;           // ② 过滤未收录类型
    ctx.dispatch_event(out);
}

std::vector<ui::ui_event> drain(std::vector<std::unique_ptr<win::event>>& queue) {
    auto out = ui::rhi_event_converter::convert_batch(queue);  // ③ 批量转换
    queue.clear();
    return out;
}
```

## 8 常见问题

**`convert()` 返回的事件怎么判断有效性？**
检查 `type` 是否为 `ui_event_type::none`。未收录的 win 事件类型统一返回默认构造的事件，不能用空指针或异常表达。

**转换出的事件为什么没有窗口 ID？**
`ui_event::create_*` 工厂不带窗口参数，`source_window_id` 保持默认。多窗口应用在派发前自行补填。

**能用这个类替换 sdl2_event_converter 吗？**
不能直接替换。两者输入类型不同（`win::event` 与 `SDL_Event`），且本类不实现 `event_converter` 的虚接口。按事件来源选其一。

**`convert_batch` 里混入了 null 会怎样？**
解引用空 `unique_ptr` 是未定义行为，通常直接崩溃。入队前保证元素非空。
