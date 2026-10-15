# event_converter 模块手册

> 模块文件：include/UI/Window/core/event_converter.h
> 职责：定义平台原生事件到 ui_event 的转换器接口，隔离核心层与具体窗口库
> 交叉链接：[ui_event.md §4](ui_event.md)、[ui_context.md §4](ui_context.md)、[../window_id.md §4](../window_id.md)

event_converter.h 是 P3-2 阶段的抽象层。各后端实现这个接口，把 SDL_Event、Win32 MSG 等原生事件翻成统一的 ui_event，window_manager 只面向接口调用，不包含任何平台头文件。设计原则是后端实现者只需提供转换函数，测试可注入 mock 转换器。

> ⚠️ 使用前须知：接口签名用到 window_id 类型，但本头文件既不包含 ../window_id.h 也不做前置声明，单独 include 会编译失败，必须先让 window_id 可见；win32 与 glfw 转换器只在注释里出现，属未实现的规划。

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

平台事件的形状千差万别：SDL 的事件带 windowID，Win32 的消息经 lParam 携带坐标，文本输入事件甚至没有窗口标识。event_converter 把这些差异收敛成一组查询加一个主转换函数。window_manager 拿着原生事件问它类型、路由和窗口归属，再决定把 ui_event 发给哪个窗口上下文。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/event_converter.h"
```

依赖 ui_event.h 与 cstdint、functional。注意 window_id 定义在 include/UI/Window/window_id.h，本文件未包含它，使用前需自行包含：

```cpp
#include "UI/Window/window_id.h"
#include "UI/Window/core/event_converter.h"
```

## 3 类型定义

只有一个纯虚接口 event_converter。实现方分布在各后端目录（如 sdl2_event_converter），头注释列出的 win32_event_converter 与 glfw_event_converter 标注为未来计划。

## 4 API 参考

| 函数 | 说明 |
|------|------|
| `bool convert(const void* native_event, ui_event& out_event, uint32_t& out_native_id)` | 主转换。成功返回 true，不识别的事件类型返回 false。 |
| `uint32_t get_event_type(const void*) const` | 取原生事件类型码，供快速分类。 |
| `bool has_window_id(uint32_t event_type) const` | 该类型事件是否携带窗口 ID。 |
| `uint32_t extract_window_id(const void*) const` | 从事件中提取原生窗口 ID。 |
| `bool is_quit_event(uint32_t event_type) const` | 是否为退出事件。 |
| `bool is_text_input_event(uint32_t event_type) const` | 是否为文本输入事件。 |
| `bool needs_special_routing(uint32_t event_type) const` | 是否需要特殊路由（如 SDL_TEXTINPUT 没有 windowID）。 |
| `ui_event handle_special_event(const void*, window_id focused_window) const` | 对需特殊路由的事件直接转换并归属到焦点窗口；无需处理时返回空 event。 |
| `const char* name() const` | 转换器名称，用于日志。 |

## 5 行为详解

转换流水线分两路。常规事件走 convert：填好 out_event（含 source_window_id）与 out_native_id，调用方按窗口 ID 路由。非常规事件走特殊路由：先用 get_event_type 分类，needs_special_routing 命中时调 handle_special_event，把事件挂到 focused_window（window_id 类型，见 [../window_id.md](../window_id.md)），返回的 ui_event 已带好类型与负载。

has_window_id 与 extract_window_id 按事件类型码工作，类型码是各后端的原生枚举值（如 SDL 的 Uint32 type），本层不解释其含义。is_quit_event 与 is_text_input_event 同理，是给 window_manager 的快速分类钩子。

接口把 native_event 声明成 const void*，实现方按自己平台的结构还原。convert 返回 false 表示不识别，调用方应跳过该事件而不是当错误处理。空 event 的约定是 type 为 ui_event_type::none（默认构造），handle_special_event 的调用方以此判断无需处理。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例展示 window_manager 视角的事件转换流程（伪代码）。示例未编译运行。

```cpp
#include "UI/Window/window_id.h"
#include "UI/Window/core/event_converter.h"

void pump(event_converter& conv, const void* native_evt,
          window_id focused) {
    uint32_t type = conv.get_event_type(native_evt);

    if (conv.is_quit_event(type)) {
        // 通知所有窗口关闭
        return;
    }

    if (conv.needs_special_routing(type)) {
        ui_event e = conv.handle_special_event(native_evt, focused);
        if (e.type != ui_event_type::none) {
            // 派发给焦点窗口
        }
        return;
    }

    ui_event e;
    uint32_t native_id = 0;
    if (conv.convert(native_evt, e, native_id)) {
        // 按 native_id 路由到对应窗口
    }
}
```

## 8 常见问题

**单独 include event_converter.h 编译报 window_id 未定义？** 本头文件不自带 window_id 的定义。先 include "UI/Window/window_id.h" 再 include 本头，或从已包含 window_id.h 的上层头间接引入。

**win32_event_converter 在哪里？** 只存在于头注释的规划里，当前没有实现。实际可用的是 sdl2 后端的转换器。

**convert 返回 false 该怎么处理？** 表示事件类型不被识别，跳过即可，不应视为错误。真正的问题会在转换器内部以其他方式暴露。

**handle_special_event 返回的空 event 怎么判断？** 看 type 是否为 ui_event_type::none，默认构造的 ui_event 即为空。
