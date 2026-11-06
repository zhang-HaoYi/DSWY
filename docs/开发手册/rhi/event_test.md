# event_test

> 模块文件：`include/rhi/event_test.h`（声明） / 无独立 `.cpp`
> 职责：提供 run_event_test_sdl2、window、run_event_test_glfw、run_event_test、print 等函数。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/event_test.h` 的职责是：提供 run_event_test_sdl2、window、run_event_test_glfw、run_event_test、print 等函数。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| 类型 / 函数 | 声明、常量与轻量辅助逻辑 | 具体行为由实现文件或后端实现 |

设计要点：

- 以头文件声明为主，未引入额外运行时状态。

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/event_test.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `sdl2/window.h` | 由源码声明引入 |
| `#include` | `glfw/window.h` | 由源码声明引入 |
| `#include` | `window/input.h` | 由源码声明引入 |
| `#include` | `../message/print.hpp` | 由源码声明引入 |
| `#include` | `thread` | 由源码声明引入 |
| `#include` | `chrono` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

本文件未定义公开枚举、结构体或常量。

## 4. API 参考

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void run_event_test_sdl2()` | 无 | `void` | 未提供说明 |
| `sdl2::window window("Event System Test (SDL2)", 800, 600, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SDL_WINDOW_SHOWN \| SDL_WINDOW_RESIZABLE, win::backend_rendering::sdl2)` | "Event System Test (SDL2)": "Event System Test (SDL2)", 800: 800, 600: 600, SDL_WINDOWPOS_CENTERED: SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED: SDL_WINDOWPOS_CENTERED, SDL_WINDOW_RESIZABLE: SDL_WINDOW_SHOWN \|, sdl2: win::backend_rendering:: | `sdl2::window` | 创建SDL2窗口 |
| `void run_event_test_glfw()` | 无 | `void` | 未提供说明 |
| `glfw::window window("Event System Test (GLFW)", 800, 600)` | "Event System Test (GLFW)": "Event System Test (GLFW)", 800: 800, 600: 600 | `glfw::window` | 创建GLFW窗口 |
| `void run_event_test()` | 无 | `void` | 未提供说明 |
| `case 1: run_event_test_sdl2()` | 无 | `case 1:` | 未提供说明 |
| `case 2: run_event_test_glfw()` | 无 | `case 2:` | 未提供说明 |
| `case 0: print(MES::_inf, "返回主菜单")` | _inf: MES::, "返回主菜单": "返回主菜单" | `case 0:` | 未提供说明 |
| `default: print(MES::_err, "无效的选择，请重新输入！")` | _err: MES::, "无效的选择，请重新输入！": "无效的选择，请重新输入！" | `default:` | 未提供说明 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**接口返回值如何理解？**  
按 API 表中的返回类型读取；源码未提供统一错误码。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

