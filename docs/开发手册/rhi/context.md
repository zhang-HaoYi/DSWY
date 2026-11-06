# context

> 模块文件：`include/rhi/context.h`（声明） / 无独立 `.cpp`
> 职责：定义 context、context_factory 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/context.h` 的职责是：定义 context、context_factory 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `context` | RHI 渲染上下文（抽象基类） * * 代表一个渲染上下文，负责设备初始化和窗口关联 | 具体后端或调用方按接口使用 |
| `context_factory` | 上下文工厂 * * 根据后端类型自动创建对应的 context 实例 | 具体后端或调用方按接口使用 |

设计要点：

- `context`：RHI 渲染上下文（抽象基类） * * 代表一个渲染上下文，负责设备初始化和窗口关联
- `context_factory`：上下文工厂 * * 根据后端类型自动创建对应的 context 实例

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/context.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `device.h` | 由源码声明引入 |
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `backend_registry.h` | 由源码声明引入 |
| `#include` | `../message/print.hpp` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class context`

RHI 渲染上下文（抽象基类） * * 代表一个渲染上下文，负责设备初始化和窗口关联

无公开字段。

### `class context_factory`

上下文工厂 * * 根据后端类型自动创建对应的 context 实例

无公开字段。

## 4. API 参考

### `context`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~context() = default` | 无 | `析构` | 未提供说明 |
| `virtual bool initialize() = 0` | 无 | `bool` | 初始化渲染上下文 |
| `virtual void shutdown() = 0` | 无 | `void` | 关闭渲染上下文，释放 GPU 资源 |
| `virtual std::unique_ptr<device> get_device() = 0` | 无 | `std::unique_ptr<device>` | 获取 GPU 设备对象 |
| `virtual backend_type get_backend_type() const = 0` | 无 | `backend_type` | 获取当前上下文的后端类型 |
| `virtual bool is_valid() const = 0` | 无 | `bool` | 检查上下文是否已初始化且有效 |
| `virtual bool attach_to_window(void* native_window_handle, uint32_t width, uint32_t height)` | native_window_handle: void*, width: uint32_t, height: uint32_t | `bool` | 将上下文关联到原生窗口 |
| `virtual bool make_current_on_thread()` | 无 | `bool` | 将 GPU 上下文 make_current 到当前线程（GL 上下文线程亲和） |
| `public: context() = default` | 无 | `public:` | 未提供说明 |

### `context_factory`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static backend_type select_backend(backend_type preferred = backend_type::none)` | preferred: backend_type = backend_type::none | `backend_type` | 自动后端选择：preferred 非 none 原样返回 |
| `} static const char* backend_name(backend_type bt) { switch (bt) { case backend_type::opengl: return "OpenGL"; case backend_type::directx12: return "DirectX12"; case backend_type::vulkan: return "Vulkan"; case backend_type::metal: return "Metal"; case backend_type::webui: return "WebUI"; default: return "none"; }` | bt: backend_type bt) { switch ( | `} static const char*` | 带回退的上下文创建（不抛异常） |
| `public: static std::unique_ptr<context> create(backend_type type) { if (!backend_registry::instance().is_backend_registered(type)) { throw rhi_error("后端未注册，请确保链接了对应后端的注册代码"); } if (auto provider = get_context_provider(); provider) { return (*provider)(type); } return backend_registry::instance().create_context(type); }` | provider: backend_type type) { if (!backend_registry::instance().is_backend_registered(type)) { throw rhi_error("后端未注册，请确保链接了对应后端的注册代码"); } if (auto = get_context_provider(); provider) { return (*provider)(type); } return backend_registry::instance().create_context(type | `public: static std::unique_ptr<context>` | 创建指定类型的渲染上下文 |
| `throw rhi_error("后端未注册，请确保链接了对应后端的注册代码")` | "后端未注册，请确保链接了对应后端的注册代码": "后端未注册，请确保链接了对应后端的注册代码" | `throw` | 创建指定类型的渲染上下文 |
| `if (auto provider = get_context_provider()` | provider: auto = get_context_provider( | `构造` | 创建指定类型的渲染上下文 |
| `return backend_registry::instance().create_context(type)` | type: ).create_context( | `return` | 创建指定类型的渲染上下文 |
| `static backend_type select_backend(backend_type preferred = backend_type::none) { if (preferred != backend_type::none) return preferred; const auto& reg = backend_registry::instance(); #if defined(_WIN32) \|\| defined(_WIN64) const backend_type priority[] = { backend_type::directx12, backend_type::opengl }; #else const backend_type priority[] = { backend_type::opengl }; #endif for (auto bt : priority) { if (reg.is_backend_registered(bt)) return bt; } return backend_type::none; }` | priority: backend_type preferred = backend_type::none) { if (preferred != backend_type::none) return preferred; const auto& reg = backend_registry::instance(); #if defined(_WIN32) \|\| defined(_WIN64) const backend_type priority[] = { backend_type::directx12, backend_type::opengl }; #else const backend_type priority[] = { backend_type::opengl }; #endif for (auto bt : priority) { if (reg.is_backend_registered(bt) | `backend_type` | 自动后端选择：preferred 非 none 原样返回 |
| `const auto& reg = backend_registry::instance()` | 无 | `const auto& reg =` | 自动后端选择：preferred 非 none 原样返回 |
| `static std::unique_ptr<context> create_with_fallback( backend_type preferred = backend_type::none) { const auto& reg = backend_registry::instance(); std::vector<backend_type> candidates; candidates.reserve(8); if (preferred == backend_type::none) { #if defined(_WIN32) \|\| defined(_WIN64) candidates = { backend_type::directx12, backend_type::opengl }; #else candidates = { backend_type::opengl }; #endif for (auto bt : reg.get_registered_types()) { bool covered = false; for (auto c : candidates) { if (c == bt) { covered = true; break; } } if (!covered) candidates.push_back(bt); } } else if (preferred == backend_type::directx12) { candidates = { backend_type::directx12, backend_type::opengl }; } else { candidates = { preferred }; } for (auto bt : candidates) { if (!reg.is_backend_registered(bt)) { continue; } std::unique_ptr<context> ctx; try { ctx = create(bt); } catch (const std::exception& e) { print(MES::_war, "<RHI> 后端 ", backend_name(bt), " 创建失败，继续尝试下一个候选: ", e.what()); continue; } if (!ctx) { print(MES::_war, "<RHI> 后端 ", backend_name(bt), " 返回空上下文，继续尝试下一个候选"); continue; } if (!ctx->initialize()) { print(MES::_war, "<RHI> 后端 ", backend_name(bt), " initialize 失败，继续尝试下一个候选"); ctx->shutdown(); ctx.reset(); continue; } return ctx; } return nullptr; }` | ctx: backend_type preferred = backend_type::none) { const auto& reg = backend_registry::instance(); std::vector<backend_type> candidates; candidates.reserve(8); if (preferred == backend_type::none) { #if defined(_WIN32) \|\| defined(_WIN64) candidates = { backend_type::directx12, backend_type::opengl }; #else candidates = { backend_type::opengl }; #endif for (auto bt : reg.get_registered_types()) { bool covered = false; for (auto c : candidates) { if (c == bt) { covered = true; break; } } if (!covered) candidates.push_back(bt); } } else if (preferred == backend_type::directx12) { candidates = { backend_type::directx12, backend_type::opengl }; } else { candidates = { preferred }; } for (auto bt : candidates) { if (!reg.is_backend_registered(bt)) { continue; } std::unique_ptr<context> ctx; try { = create(bt); } catch (const std::exception& e) { print(MES::_war, "<RHI> 后端 ": "<RHI> 后端 ", backend_name(bt): backend_name(bt), " 创建失败，继续尝试下一个候选: ": " 创建失败，继续尝试下一个候选: ", _war: e.what()); continue; } if (!ctx) { print(MES::, "<RHI> 后端 ": "<RHI> 后端 ", backend_name(bt): backend_name(bt), " 返回空上下文，继续尝试下一个候选"); continue; } if (!ctx->initialize()) { print(MES::_war, "<RHI> 后端 ", backend_name(bt), " initialize 失败，继续尝试下一个候选"); ctx->shutdown(); ctx.reset(: " 返回空上下文，继续尝试下一个候选"); continue; } if (!ctx->initialize()) { print(MES::_war, "<RHI> 后端 ", backend_name(bt), " initialize 失败，继续尝试下一个候选"); ctx->shutdown(); ctx.reset( | `std::unique_ptr<context>` | 带回退的上下文创建（不抛异常） |
| `candidates.reserve(8)` | 8: 8 | `candidates.` | 带回退的上下文创建（不抛异常） |
| `if (!covered) candidates.push_back(bt)` | bt: !covered) candidates.push_back( | `构造` | 带回退的上下文创建（不抛异常） |
| `ctx = create(bt)` | bt: bt | `ctx =` | 带回退的上下文创建（不抛异常） |
| `print(MES::_war, "<RHI> 后端 ", backend_name(bt), " 创建失败，继续尝试下一个候选: ", e.what())` | _war: MES::, "<RHI> 后端 ": "<RHI> 后端 ", backend_name(bt): backend_name(bt), " 创建失败，继续尝试下一个候选: ": " 创建失败，继续尝试下一个候选: ", e.what(): e.what() | `构造` | 带回退的上下文创建（不抛异常） |
| `print(MES::_war, "<RHI> 后端 ", backend_name(bt), " 返回空上下文，继续尝试下一个候选")` | _war: MES::, "<RHI> 后端 ": "<RHI> 后端 ", backend_name(bt): backend_name(bt), " 返回空上下文，继续尝试下一个候选": " 返回空上下文，继续尝试下一个候选" | `构造` | 带回退的上下文创建（不抛异常） |
| `print(MES::_war, "<RHI> 后端 ", backend_name(bt), " initialize 失败，继续尝试下一个候选")` | _war: MES::, "<RHI> 后端 ": "<RHI> 后端 ", backend_name(bt): backend_name(bt), " initialize 失败，继续尝试下一个候选": " initialize 失败，继续尝试下一个候选" | `构造` | 带回退的上下文创建（不抛异常） |
| `ctx->shutdown()` | 无 | `ctx->` | 带回退的上下文创建（不抛异常） |
| `ctx.reset()` | 无 | `ctx.` | 带回退的上下文创建（不抛异常） |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::atomic<std::shared_ptr<const context_provider>>& context_provider_slot()` | 无 | `std::atomic<std::shared_ptr<const context_provider>>&` | 上下文宿主提供器槽位（全进程唯一 |
| `std::shared_ptr<const context_provider> get_context_provider()` | 无 | `std::shared_ptr<const context_provider>` | 快照读取当前提供器（线程安全） |
| `void set_context_provider(context_provider provider)` | provider: context_provider | `void` | 快照读取当前提供器（线程安全） |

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

