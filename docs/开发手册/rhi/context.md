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
| `static backend_type select_backend(backend_type preferred = backend_type::none)` | preferred: backend_type = backend_type::none | `backend_type` | 自动后端选择：preferred 非 none 原样返回；否则按平台优先级查注册表（Win `directx12 → vulkan → opengl`，其他平台 `vulkan → opengl`），全未注册返回 `none`（只查注册表，不试 initialize） |
| `static backend_attempt probe_backend(backend_type type)` | type: backend_type | `backend_attempt` | 注册≠可用：真实执行 create → initialize → shutdown，逐段记录 registered/created/initialized 与失败 `reason`；`available() = registered && created && initialized`。有副作用与耗时，仅供诊断与用例 |
| `static std::vector<backend_attempt> probe_backends()` | 无 | `std::vector<backend_attempt>` | 按 auto 候选顺序逐候选探测（见 `build_candidates`） |
| `static std::unique_ptr<context> create_with_fallback(backend_type preferred = backend_type::none, const std::vector<backend_type>& excluded = {})` | preferred: backend_type = none；excluded: 显式排除的后端列表 | `std::unique_ptr<context>` | 逐候选 create → initialize；失败候选 shutdown 后**继续下一候选**；全部失败返回 `nullptr`（不抛） |
| `static std::unique_ptr<context> create_with_fallback_or_throw(backend_type preferred = backend_type::none, const std::vector<backend_type>& excluded = {})` | 同上 | `std::unique_ptr<context>` | 同上，但全部候选失败时抛 `rhi_error`，文案含候选链与逐候选原因 |
| `static backend_selection select_with_report(backend_type preferred = backend_type::none, const std::vector<backend_type>& excluded = {}, bool log = true)` | preferred / excluded / log | `backend_selection` | T10.2 单一实现（上面三条共用）：excluded ⇒ 记 `excluded by caller` 跳过 → 未注册 ⇒ 记原因跳过 → create try/catch → initialize try/catch（失败 shutdown 后 continue）；成功返回已 initialize 的 context；按 `log` 打印结构化选择日志 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::atomic<std::shared_ptr<const context_provider>>& context_provider_slot()` | 无 | `std::atomic<std::shared_ptr<const context_provider>>&` | 上下文宿主提供器槽位（全进程唯一 |
| `std::shared_ptr<const context_provider> get_context_provider()` | 无 | `std::shared_ptr<const context_provider>` | 快照读取当前提供器（线程安全） |
| `void set_context_provider(context_provider provider)` | provider: context_provider | `void` | 快照读取当前提供器（线程安全） |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

### 后端回退（C9：逐候选回退，无按后端特判）

- **候选链**（`build_candidates`，`include/rhi/context.h:516`）：`preferred=directx12` ⇒ `{directx12, opengl}`（不含 vk）；`preferred=none`（auto）⇒ 平台优先级列表（Win `{dx12, vulkan, opengl}`）+ 已注册但未覆盖的后端按注册顺序追加尾部；其他 preferred ⇒ `{preferred}`（不回退）。
- **逐候选回退**（`select_with_report`，`include/rhi/context.h:437`）：每个候选依次判断 excluded / 未注册 / create 异常 / 空上下文 / initialize 异常或 false；失败候选一律 `shutdown()` 释放资源后 `continue`——**不抛穿、不阻断后续候选**。旧版「已注册 vk 失败即抛 `rhi_error`、不回退」特判（`vk_no_fallback`）已删除。
- **出口**：`create_with_fallback` 全部失败返回 `nullptr`（旧契约）；`create_with_fallback_or_throw` 用 `build_failure_message`（`include/rhi/context.h:546`）抛出含「候选链 + 逐候选原因」的 `rhi_error`；`log_selection`（`include/rhi/context.h:565`）在成功/失败路径各打印一行结构化日志（backend / candidates / failures / caps）。
- **调用方边界**：`compute_context::initialize` 传 `excluded={vulkan}` 并在选择期 try/catch，降级 `available()==false`，不把异常抛给 AI 调用方。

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

