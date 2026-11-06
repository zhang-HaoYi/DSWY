# resource_manager

> 模块文件：`include/rhi/webui/core/resource_manager.h`（声明） / 无独立 `.cpp`
> 职责：定义 resource_info、resource_manager 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/core/resource_manager.h` 的职责是：定义 resource_info、resource_manager 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `resource_info` | resource_manager.h * @brief 资源生命周期管理器 * * 线程安全的资源注册、注销和查询 | 具体后端或调用方按接口使用 |
| `resource_manager` | resource_manager.h * @brief 资源生命周期管理器 * * 线程安全的资源注册、注销和查询 | 具体后端或调用方按接口使用 |

设计要点：

- `resource_info`：resource_manager.h * @brief 资源生命周期管理器 * * 线程安全的资源注册、注销和查询
- `resource_manager`：resource_manager.h * @brief 资源生命周期管理器 * * 线程安全的资源注册、注销和查询

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/core/resource_manager.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `webui_types.h` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `shared_mutex` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct resource_info`

resource_manager.h * @brief 资源生命周期管理器 * * 线程安全的资源注册、注销和查询

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `id` | `uint32_t` | `见定义` | 未提供说明 |
| `type` | `resource_type` | `见定义` | 未提供说明 |
| `description` | `std::string` | `见定义` | 未提供说明 |

### `class resource_manager`

resource_manager.h * @brief 资源生命周期管理器 * * 线程安全的资源注册、注销和查询

无公开字段。

## 4. API 参考

### `resource_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~resource_manager() = default` | 无 | `析构` | 未提供说明 |
| `resource_manager(const resource_manager&) = delete` | const resource_manager&: const resource_manager& | `构造` | 未提供说明 |
| `resource_manager& operator=(const resource_manager&) = delete` | 无 | `见签名` | 未提供说明 |
| `uint32_t register_resource(resource_type type, const std::string& desc = "")` | type: resource_type, desc: const std::string& = "" | `uint32_t` | 未提供说明 |
| `void unregister_resource(uint32_t id)` | id: uint32_t | `void` | 未提供说明 |
| `void clear()` | 无 | `void` | 未提供说明 |
| `public: resource_manager() = default` | 无 | `public:` | 未提供说明 |
| `std::unique_lock lock(mutex_)` | mutex_: mutex_ | `std::unique_lock` | 未提供说明 |
| `void unregister_resource(uint32_t id) { std::unique_lock lock(mutex_); resources_.erase(id); }` | id: uint32_t id) { std::unique_lock lock(mutex_); resources_.erase( | `void` | 未提供说明 |
| `resources_.erase(id)` | id: id | `resources_.` | 未提供说明 |
| `bool is_resource_valid(uint32_t id) const { std::shared_lock lock(mutex_); return resources_.find(id) != resources_.end(); }` | uint32_t id) const { std::shared_lock lock(mutex_); return resources_.find(id) !: uint32_t id) const { std::shared_lock lock(mutex_); return resources_.find(id) ! = resources_.end( | `bool` | 未提供说明 |
| `return resources_.find(id) != resources_.end()` | id) !: id) ! = resources_.end( | `return resources_.` | 未提供说明 |
| `resource_info get_resource(uint32_t id) const { std::shared_lock lock(mutex_); auto it = resources_.find(id); if (it != resources_.end()) { return it->second; } return {0, resource_type::buffer, ""}; }` | uint32_t id) const { std::shared_lock lock(mutex_); auto it = resources_.find(id); if (it !: uint32_t id) const { std::shared_lock lock(mutex_); auto it = resources_.find(id); if (it ! = resources_.end() | `resource_info` | 未提供说明 |
| `auto it = resources_.find(id)` | id: id | `auto it = resources_.` | 未提供说明 |
| `size_t get_resource_count() const { std::shared_lock lock(mutex_); return resources_.size(); }` | ) const { std::shared_lock lock(mutex_); return resources_.size(: ) const { std::shared_lock lock(mutex_); return resources_.size( | `size_t` | 未提供说明 |
| `return resources_.size()` | 无 | `return resources_.` | 未提供说明 |
| `void clear() { std::unique_lock lock(mutex_); resources_.clear(); }` | ) { std::unique_lock lock(mutex_); resources_.clear(: ) { std::unique_lock lock(mutex_); resources_.clear( | `void` | 未提供说明 |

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

