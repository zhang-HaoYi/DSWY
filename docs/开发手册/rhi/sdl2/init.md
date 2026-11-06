# init

> 模块文件：`include/rhi/sdl2/init.h`（声明） / 无独立 `.cpp`
> 职责：定义 sdl2_init 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/sdl2/init.h` 的职责是：定义 sdl2_init 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `sdl2_init` | 采用 RAII 设计，构造时初始化，析构时清理 | 具体后端或调用方按接口使用 |

设计要点：

- `sdl2_init`：采用 RAII 设计，构造时初始化，析构时清理

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/sdl2/init.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `SDL2/SDL.h` | 由源码声明引入 |
| `#include` | `SDL2/SDL_image.h` | 由源码声明引入 |
| `#include` | `SDL2/SDL_ttf.h` | 由源码声明引入 |
| `#include` | `stdexcept` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class sdl2_init`

采用 RAII 设计，构造时初始化，析构时清理

无公开字段。

## 4. API 参考

### `sdl2_init`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~sdl2_init()` | 无 | `析构` | SDL2初始化(默认视频与音频) |
| `public: sdl2_init(Uint32 flags = SDL_INIT_VIDEO\| SDL_INIT_AUDIO) { print(MES::_inf, "<SDL2> SDL2 开始初始化"); if (SDL_Init(flags) != 0) { print(MES::_err, "<SDL2> SDL2 初始化失败: " + std::string(SDL_GetError())); throw std::runtime_error("Failed to initialize SDL2: " + std::string(SDL_GetError())); } int imgFlags = IMG_INIT_JPG \| IMG_INIT_PNG; int imgInited = IMG_Init(imgFlags); if ((imgInited & imgFlags) != imgFlags) { print(MES::_war, "<SDL2> SDL_image 初始化不完整: " + std::string(IMG_GetError())); } if (TTF_Init() != 0) { print(MES::_war, "<SDL2> SDL_ttf 初始化失败: " + std::string(TTF_GetError())); } print(MES::_inf, "<SDL2> SDL2 初始化成功"); }` | flags: Uint32 = SDL_INIT_VIDEO\| SDL_INIT_AUDIO) { print(MES::_inf, "<SDL2> SDL2 开始初始化"); if (SDL_Init(flags) !: "<SDL2> SDL2 开始初始化"); if (SDL_Init(flags) ! = 0) { print(MES::_err, "<SDL2> SDL2 初始化失败: " + std::string(SDL_GetError())); throw std::runtime_error("Failed to initialize SDL2: " + std::string(SDL_GetError())); } int imgFlags = IMG_INIT_JPG \| IMG_INIT_PNG; int imgInited = IMG_Init(imgFlags); if ((imgInited & imgFlags) !: "<SDL2> SDL2 初始化失败: " + std::string(SDL_GetError())); throw std::runtime_error("Failed to initialize SDL2: " + std::string(SDL_GetError())); } int imgFlags = IMG_INIT_JPG \| IMG_INIT_PNG; int imgInited = IMG_Init(imgFlags); if ((imgInited & imgFlags) ! = imgFlags) { print(MES::_war, "<SDL2> SDL_image 初始化不完整: " + std::string(IMG_GetError())); } if (TTF_Init() !: "<SDL2> SDL_image 初始化不完整: " + std::string(IMG_GetError())); } if (TTF_Init() ! = 0) { print(MES::_war, _inf: "<SDL2> SDL_ttf 初始化失败: " + std::string(TTF_GetError())); } print(MES::, "<SDL2> SDL2 初始化成功": "<SDL2> SDL2 初始化成功" | `public:` | SDL2初始化(默认视频与音频) |
| `print(MES::_inf, "<SDL2> SDL2 开始初始化")` | _inf: MES::, "<SDL2> SDL2 开始初始化": "<SDL2> SDL2 开始初始化" | `构造` | 未提供说明 |
| `print(MES::_err, "<SDL2> SDL2 初始化失败: " + std::string(SDL_GetError()))` | _err: MES::, "<SDL2> SDL2 初始化失败: " + std::string(SDL_GetError()): "<SDL2> SDL2 初始化失败: " + std::string(SDL_GetError()) | `构造` | 未提供说明 |
| `throw std::runtime_error("Failed to initialize SDL2: " + std::string(SDL_GetError()))` | "Failed to initialize SDL2: " + std::string(SDL_GetError()): "Failed to initialize SDL2: " + std::string(SDL_GetError()) | `throw` | 未提供说明 |
| `int imgInited = IMG_Init(imgFlags)` | imgFlags: imgFlags | `int imgInited =` | 未提供说明 |
| `print(MES::_war, "<SDL2> SDL_image 初始化不完整: " + std::string(IMG_GetError()))` | _war: MES::, "<SDL2> SDL_image 初始化不完整: " + std::string(IMG_GetError()): "<SDL2> SDL_image 初始化不完整: " + std::string(IMG_GetError()) | `构造` | 未提供说明 |
| `print(MES::_war, "<SDL2> SDL_ttf 初始化失败: " + std::string(TTF_GetError()))` | _war: MES::, "<SDL2> SDL_ttf 初始化失败: " + std::string(TTF_GetError()): "<SDL2> SDL_ttf 初始化失败: " + std::string(TTF_GetError()) | `构造` | 未提供说明 |
| `print(MES::_inf, "<SDL2> SDL2 初始化成功")` | _inf: MES::, "<SDL2> SDL2 初始化成功": "<SDL2> SDL2 初始化成功" | `构造` | 未提供说明 |
| `TTF_Quit()` | 无 | `构造` | 未提供说明 |
| `IMG_Quit()` | 无 | `构造` | 未提供说明 |
| `SDL_Quit()` | 无 | `构造` | 未提供说明 |
| `print(MES::_inf, "<SDL2> SDL2 析构")` | _inf: MES::, "<SDL2> SDL2 析构": "<SDL2> SDL2 析构" | `构造` | 未提供说明 |
| `bool is_initialized() const { return SDL_WasInit(0) != 0; }` | ) const { return SDL_WasInit(0: ) const { return SDL_WasInit(0 | `bool` | 检查是否初始化成功 |
| `static void get_version(SDL_version* ver) { SDL_GetVersion(ver); }` | ver: SDL_version* ver) { SDL_GetVersion( | `void` | 获取 SDL2 版本信息 |
| `SDL_GetVersion(ver)` | ver: ver | `构造` | 未提供说明 |
| `static void get_linked_version(SDL_version* ver) { SDL_VERSION(ver); }` | ver: SDL_version* ver) { SDL_VERSION( | `void` | 获取 SDL2 链接版本信息 |
| `SDL_VERSION(ver)` | ver: ver | `构造` | 未提供说明 |
| `static const char* get_platform() { return SDL_GetPlatform(); }` | ) { return SDL_GetPlatform(: ) { return SDL_GetPlatform( | `const char*` | 获取平台信息 |
| `return SDL_GetPlatform()` | 无 | `return` | 未提供说明 |
| `static void delay(Uint32 ms) { SDL_Delay(ms); }` | ms: Uint32 ms) { SDL_Delay( | `void` | 延迟执行（毫秒） |
| `SDL_Delay(ms)` | ms: ms | `构造` | 未提供说明 |
| `static Uint64 get_performance_counter() { return SDL_GetPerformanceCounter(); }` | ) { return SDL_GetPerformanceCounter(: ) { return SDL_GetPerformanceCounter( | `Uint64` | 获取性能计数器 |
| `return SDL_GetPerformanceCounter()` | 无 | `return` | 未提供说明 |
| `static Uint64 get_performance_frequency() { return SDL_GetPerformanceFrequency(); }` | ) { return SDL_GetPerformanceFrequency(: ) { return SDL_GetPerformanceFrequency( | `Uint64` | 获取性能频率 |
| `return SDL_GetPerformanceFrequency()` | 无 | `return` | 未提供说明 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

