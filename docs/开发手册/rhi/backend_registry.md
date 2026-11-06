# backend_registry

> 模块文件：`include/rhi/backend_registry.h`（声明） / 无独立 `.cpp`
> 职责：定义 reenter_guard、backend_registry、backend_auto_register 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/backend_registry.h` 的职责是：定义 reenter_guard、backend_registry、backend_auto_register 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `reenter_guard` | 标志随析构复位，不残留为 true 导致该线程兜底注册永久失效 | 具体后端或调用方按接口使用 |
| `backend_registry` | 后端注册中心（单例） * * 管理渲染后端的注册与创建 | 具体后端或调用方按接口使用 |
| `backend_auto_register` | 后端自动注册辅助类（遗留兼容，非 RHI 后端注册路径） * * @deprecated RHI 后端已收敛为显式注册（force_register_all / * register_backend 纯函数 + instance() 首用防御）：静态全局实例可能 * 被链接器剥离（已知事故），且与"先调用后可用"语义冲突 | 具体后端或调用方按接口使用 |

设计要点：

- `reenter_guard`：标志随析构复位，不残留为 true 导致该线程兜底注册永久失效
- `backend_registry`：后端注册中心（单例） * * 管理渲染后端的注册与创建
- `backend_auto_register`：后端自动注册辅助类（遗留兼容，非 RHI 后端注册路径） * * @deprecated RHI 后端已收敛为显式注册（force_register_all / * register_backend 纯函数 + instance() 首用防御）：静态全局实例可能 * 被链接器剥离（已知事故），且与"先调用后可用"语义冲突

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/backend_registry.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct reenter_guard`

标志随析构复位，不残留为 true 导致该线程兜底注册永久失效

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `flag` | `bool&` | `见定义` | 未提供说明 |

### `class backend_registry`

后端注册中心（单例） * * 管理渲染后端的注册与创建

无公开字段。

### `class backend_auto_register`

后端自动注册辅助类（遗留兼容，非 RHI 后端注册路径） * * @deprecated RHI 后端已收敛为显式注册（force_register_all / * register_backend 纯函数 + instance() 首用防御）：静态全局实例可能 * 被链接器剥离（已知事故），且与"先调用后可用"语义冲突

无公开字段。

## 4. API 参考

### `reenter_guard`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit reenter_guard(bool& f) : flag(f)` | f: bool& f) : flag( | `构造` | 未提供说明 |
| `~reenter_guard()` | 无 | `析构` | 未提供说明 |

### `backend_registry`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static backend_registry& instance()` | 无 | `backend_registry&` | 未提供说明 |
| `void register_backend(backend_type type, context_creator creator)` | type: backend_type, creator: context_creator | `void` | 注册一个渲染后端工厂（幂等） |
| `void clear()` | 无 | `void` | 清空所有已注册的后端工厂 |
| `static backend_registry& instance() { static backend_registry registry; ensure_backends_registered(); return registry; }` | ) { static backend_registry registry; ensure_backends_registered(: ) { static backend_registry registry; ensure_backends_registered( | `backend_registry&` | 未提供说明 |
| `ensure_backends_registered()` | 无 | `构造` | 防御性注册（兜底口径）：registry 构造完成后再触发，即使调用方 忘记 force_register_all() 也能在此补齐——注册符号引用本身把 各后端 register TU 拉进最终链接，不依赖静态对象/WHOLE_ARCHIVE |
| `void register_backend(backend_type type, context_creator creator) { m_creators.emplace(type, std::move(creator)); }` | type: backend_type, type: context_creator creator) { m_creators.emplace(, std::move(creator): std::move(creator) | `void` | 注册一个渲染后端工厂（幂等） |
| `m_creators.emplace(type, std::move(creator))` | type: type, std::move(creator): std::move(creator) | `m_creators.` | 注册一个渲染后端工厂（幂等） |
| `bool is_backend_registered(backend_type type) const { return m_creators.find(type) != m_creators.end(); }` | backend_type type) const { return m_creators.find(type) !: backend_type type) const { return m_creators.find(type) ! = m_creators.end( | `bool` | 检查指定后端是否已注册 |
| `return m_creators.find(type) != m_creators.end()` | type) !: type) ! = m_creators.end( | `return m_creators.` | 检查指定后端是否已注册 |
| `std::unique_ptr<context> create_context(backend_type type) { auto it = m_creators.find(type); if (it != m_creators.end()) { return it->second(); } throw rhi_error("未注册的渲染后端类型"); }` | backend_type type) { auto it = m_creators.find(type); if (it !: backend_type type) { auto it = m_creators.find(type); if (it ! = m_creators.end()) { return it->second(); } throw rhi_error("未注册的渲染后端类型" | `std::unique_ptr<context>` | 创建指定后端的渲染上下文 |
| `auto it = m_creators.find(type)` | type: type | `auto it = m_creators.` | 创建指定后端的渲染上下文 |
| `return it->second()` | 无 | `return it->` | 创建指定后端的渲染上下文 |
| `throw rhi_error("未注册的渲染后端类型")` | "未注册的渲染后端类型": "未注册的渲染后端类型" | `throw` | 创建指定后端的渲染上下文 |
| `std::vector<backend_type> get_registered_types() const { std::vector<backend_type> types; types.reserve(m_creators.size()); for (const auto& pair : m_creators) { types.push_back(pair.first); } return types; }` | first: ) const { std::vector<backend_type> types; types.reserve(m_creators.size()); for (const auto& pair : m_creators) { types.push_back(pair. | `std::vector<backend_type>` | 获取所有已注册的后端类型列表 |
| `types.reserve(m_creators.size())` | m_creators.size(): m_creators.size() | `types.` | 获取所有已注册的后端类型列表 |
| `types.push_back(pair.first)` | first: pair. | `types.` | 获取所有已注册的后端类型列表 |
| `void clear() { m_creators.clear(); }` | ) { m_creators.clear(: ) { m_creators.clear( | `void` | 清空所有已注册的后端工厂 |
| `private: backend_registry() = default` | 无 | `private:` | 清空所有已注册的后端工厂 |
| `~backend_registry() = default` | 无 | `析构` | 清空所有已注册的后端工厂 |

### `backend_auto_register`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `public: backend_auto_register(backend_type type, backend_registry::context_creator creator) { backend_registry::instance().register_backend(type, std::move(creator)); }` | type: backend_type, type: backend_registry::context_creator creator) { backend_registry::instance().register_backend(, std::move(creator): std::move(creator) | `public:` | 未提供说明 |
| `backend_registry::instance().register_backend(type, std::move(creator))` | type: ).register_backend(, std::move(creator): std::move(creator) | `构造` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void ensure_backends_registered()` | 无 | `void` | 防御性注册全部已编译进本构建的 RHI 后端（幂等） |
| `std::lock_guard<std::mutex> lock(reg_mutex)` | reg_mutex: reg_mutex | `std::lock_guard<std::mutex>` | 防御性注册全部已编译进本构建的 RHI 后端（幂等） |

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

