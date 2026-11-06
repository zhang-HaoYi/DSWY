# scene_node

> 模块文件：`include/rhi/scene/scene_node.h`（声明） / 无独立 `.cpp`
> 职责：定义 scene_node 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/scene/scene_node.h` 的职责是：定义 scene_node 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `scene_node` | 提供节点层级管理、变换矩阵计算、父子关系管理等功能 | 具体后端或调用方按接口使用 |

设计要点：

- `scene_node`：提供节点层级管理、变换矩阵计算、父子关系管理等功能

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/scene/scene_node.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `glm/glm.hpp` | 由源码声明引入 |
| `#include` | `glm/gtc/quaternion.hpp` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `node_type`

场景节点类型枚举

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `empty` | `0` | 空节点 |
| `transform` | `1` | 变换节点 |
| `camera` | `2` | 相机节点 |
| `light` | `3` | 灯光节点 |
| `mesh` | `4` | 网格节点 |
| `bone` | `5` | 骨骼节点 |

### `class scene_node`

提供节点层级管理、变换矩阵计算、父子关系管理等功能

无公开字段。

## 4. API 参考

### `scene_node`

继承关系：`public std::enable_shared_from_this<scene_node>`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit scene_node(const std::string& name = "unnamed_node", node_type type = node_type::empty) : m_name(name) , m_type(type) , m_local_transform(1.0f) , m_world_transform(1.0f) , m_dirty(true) , m_visible(true) , m_user_data(nullptr)` | name: const std::string& = "unnamed_node", type: node_type = node_type::empty) : m_name(name) , m_type(type) , m_local_transform(1.0f) , m_world_transform(1.0f) , m_dirty(true) , m_visible(true) , m_user_data(nullptr | `构造` | 构造函数 |
| `virtual ~scene_node() = default; scene_node(const scene_node&) = delete; scene_node& operator=(const scene_node&) = delete; scene_node(scene_node&&) noexcept = default; scene_node& operator=(scene_node&&) noexcept = default; const std::string& get_name() const` | 无 | `析构` | 构造函数 |
| `if (it != m_children.end())` | it !: it ! = m_children.end() | `构造` | 未提供说明 |
| `} void remove_all_children()` | 无 | `} void` | 移除所有子节点 |
| `ptr get_parent() const` | 无 | `ptr` | 如果子节点已有父节点,先从原父节点移除 |
| `} ptr find_child_by_id(size_t id) const { for (const auto& child : m_children) { if (child->get_id() == id) { return child; } if (auto found = child->find_child_by_id(id)) { return found; } }` | found: size_t id) const { for (const auto& child : m_children) { if (child->get_id() == id) { return child; } if (auto = child->find_child_by_id(id) | `} ptr` | 根据ID查找子节点(深度搜索) |
| `return nullptr; } const glm::mat4& get_local_transform() const` | 无 | `return nullptr; } const glm::mat4&` | 获取本地变换矩阵 |
| `void set_local_transform(const glm::mat4& transform)` | transform: const glm::mat4& | `void` | 设置本地变换矩阵 |
| `bool is_dirty() const` | 无 | `bool` | 检查是否需要更新 |
| `void traverse_post_order(const std::function<void(ptr)>& visitor)` | visitor: const std::function<void(ptr)>& | `void` | 深度优先遍历(后序) |
| `size_t get_depth() const` | 无 | `size_t` | 获取节点深度(根节点深度为0) |
| `virtual ptr clone() const { auto node = std::make_shared<scene_node>(m_name, m_type); node->m_local_transform = m_local_transform; node->m_visible = m_visible` | node: ) const { auto = std::make_shared<scene_node>(m_name, m_type: m_type | `ptr` | 克隆节点(浅拷贝,不包含子节点) |
| `node->m_user_data = m_user_data; return node; } ptr clone_with_children() const` | 无 | `node->m_user_data = m_user_data; return node; } ptr` | 克隆节点及其子节点(深拷贝) |
| `scene_node(scene_node&&) noexcept = default` | scene_node&&: scene_node&& | `构造` | 允许移动 |
| `const std::string& get_name() const { return m_name; }` | 无 | `const std::string&` | 获取节点名称 |
| `void set_name(const std::string& name) { m_name = name; }` | name: const std::string& | `void` | 设置节点名称 |
| `node_type get_type() const { return m_type; }` | 无 | `node_type` | 获取节点类型 |
| `size_t get_id() const { return m_id; }` | 无 | `size_t` | 获取节点唯一ID |
| `void* get_user_data() const { return m_user_data; }` | 无 | `void*` | 获取用户数据 |
| `void set_user_data(void* data) { m_user_data = data; }` | data: void* | `void` | 设置用户数据 |
| `void add_child(ptr child) { if (!child) return; if (auto parent = child->get_parent()) { parent->remove_child(child); } child->m_parent = weak_from_this(); m_children.push_back(std::move(child)); mark_dirty(); }` | m_parent: ptr child) { if (!child) return; if (auto parent = child->get_parent()) { parent->remove_child(child); } child-> = weak_from_this(); m_children.push_back(std::move(child)); mark_dirty( | `void` | 添加子节点 |
| `parent->remove_child(child)` | child: child | `parent->` | 未提供说明 |
| `child->m_parent = weak_from_this()` | 无 | `child->m_parent =` | 未提供说明 |
| `m_children.push_back(std::move(child))` | std::move(child): std::move(child) | `m_children.` | 未提供说明 |
| `mark_dirty()` | 无 | `构造` | 未提供说明 |
| `void remove_child(const ptr& child) { if (!child) return; auto it = std::find_if(m_children.begin(), m_children.end(), [&child](const ptr& c) { return c.get() == child.get(); }); if (it != m_children.end()) { (*it)->m_parent.reset(); m_children.erase(it); mark_dirty(); } }` | it: const ptr& child) { if (!child) return; auto = std::find_if(m_children.begin(), m_children.end(): m_children.end(), [&child](const ptr& c) { return c.get() == child.get(); }); if (it !: [&child](const ptr& c) { return c.get() == child.get(); }); if (it ! = m_children.end()) { (*it)->m_parent.reset(); m_children.erase(it); mark_dirty( | `void` | 移除子节点 |
| `auto it = std::find_if(m_children.begin(), m_children.end(), [&child](const ptr& c) { return c.get() == child.get(); })` | m_children.begin(): m_children.begin(), m_children.end(): m_children.end(), [&child](const ptr& c) { return c.get() =: [&child](const ptr& c) { return c.get() = = child.get(); } | `auto it =` | 未提供说明 |
| `return c.get() == child.get()` | ) =: ) = = child.get( | `return c.` | 未提供说明 |
| `(*it)->m_parent.reset()` | 无 | `(*it)->m_parent.` | 未提供说明 |
| `m_children.erase(it)` | it: it | `m_children.` | 未提供说明 |
| `void remove_all_children() { for (auto& child : m_children) { child->m_parent.reset(); } m_children.clear(); mark_dirty(); }` | ) { for (auto& child : m_children) { child->m_parent.reset(); } m_children.clear(); mark_dirty(: ) { for (auto& child : m_children) { child->m_parent.reset(); } m_children.clear(); mark_dirty( | `void` | 移除所有子节点 |
| `m_children.clear()` | 无 | `m_children.` | 未提供说明 |
| `ptr get_parent() const { return m_parent.lock(); }` | ) const { return m_parent.lock(: ) const { return m_parent.lock( | `ptr` | 获取父节点 |
| `return m_parent.lock()` | 无 | `return m_parent.` | 未提供说明 |
| `const children_container& get_children() const { return m_children; }` | 无 | `const children_container&` | 获取所有子节点 |
| `size_t get_child_count() const { return m_children.size(); }` | ) const { return m_children.size(: ) const { return m_children.size( | `size_t` | 获取子节点数量 |
| `return m_children.size()` | 无 | `return m_children.` | 未提供说明 |
| `ptr find_child(const std::string& name) const { for (const auto& child : m_children) { if (child->get_name() == name) { return child; } if (auto found = child->find_child(name)) { return found; } } return nullptr; }` | found: const std::string& name) const { for (const auto& child : m_children) { if (child->get_name() == name) { return child; } if (auto = child->find_child(name) | `ptr` | 根据名称查找子节点(深度搜索) |
| `void set_local_transform(const glm::mat4& transform) { m_local_transform = transform; mark_dirty(); }` | m_local_transform: const glm::mat4& transform) { = transform; mark_dirty( | `void` | 设置本地变换矩阵 |
| `const glm::mat4& get_world_transform() const { return m_world_transform; }` | 无 | `const glm::mat4&` | 获取世界变换矩阵 |
| `virtual void update_world_transform(const glm::mat4& parent_world = glm::mat4(1.0f)) { if (m_dirty) { m_world_transform = parent_world * m_local_transform; m_dirty = false; } for (auto& child : m_children) { child->update_world_transform(m_world_transform); } }` | m_dirty: const glm::mat4& parent_world = glm::mat4(1.0f)) { if (m_dirty) { m_world_transform = parent_world * m_local_transform; = false; } for (auto& child : m_children) { child->update_world_transform(m_world_transform | `void` | 更新世界变换矩阵(递归更新所有子节点) |
| `child->update_world_transform(m_world_transform)` | m_world_transform: m_world_transform | `child->` | 未提供说明 |
| `void mark_dirty() { m_dirty = true; for (auto& child : m_children) { child->mark_dirty(); } }` | m_dirty: ) { = true; for (auto& child : m_children) { child->mark_dirty( | `void` | 标记为脏(需要更新) |
| `bool is_visible() const { return m_visible; }` | 无 | `bool` | 获取可见性 |
| `void set_visible(bool visible) { m_visible = visible; }` | visible: bool | `void` | 设置可见性 |
| `bool is_visible_in_hierarchy() const { if (!m_visible) return false; if (auto parent = get_parent()) { return parent->is_visible_in_hierarchy(); } return true; }` | parent: ) const { if (!m_visible) return false; if (auto = get_parent()) { return parent->is_visible_in_hierarchy( | `bool` | 检查是否在世界中可见(考虑父节点可见性) |
| `return parent->is_visible_in_hierarchy()` | 无 | `return parent->` | 未提供说明 |
| `void traverse(const std::function<void(ptr)>& visitor) { if (!visitor) return; visitor(shared_from_this()); for (auto& child : m_children) { child->traverse(visitor); } }` | visitor: const std::function<void(ptr)>& visitor) { if (!visitor) return; visitor(shared_from_this()); for (auto& child : m_children) { child->traverse( | `void` | 深度优先遍历(前序) |
| `visitor(shared_from_this())` | shared_from_this(): shared_from_this() | `构造` | 未提供说明 |
| `child->traverse(visitor)` | visitor: visitor | `child->` | 未提供说明 |
| `void traverse_post_order(const std::function<void(ptr)>& visitor) { if (!visitor) return; for (auto& child : m_children) { child->traverse_post_order(visitor); } visitor(shared_from_this()); }` | const std::function<void(ptr)>& visitor) { if (!visitor) return; for (auto& child : m_children) { child->traverse_post_order(visitor); } visitor(shared_from_this(): const std::function<void(ptr)>& visitor) { if (!visitor) return; for (auto& child : m_children) { child->traverse_post_order(visitor); } visitor(shared_from_this() | `void` | 深度优先遍历(后序) |
| `child->traverse_post_order(visitor)` | visitor: visitor | `child->` | 未提供说明 |
| `void traverse_if(const std::function<bool(ptr)>& visitor) { if (!visitor) return; if (!visitor(shared_from_this())) { return; } for (auto& child : m_children) { child->traverse_if(visitor); } }` | visitor: const std::function<bool(ptr)>& visitor) { if (!visitor) return; if (!visitor(shared_from_this())) { return; } for (auto& child : m_children) { child->traverse_if( | `void` | 条件遍历(返回false停止遍历) |
| `child->traverse_if(visitor)` | visitor: visitor | `child->` | 未提供说明 |
| `size_t get_depth() const { size_t depth = 0; auto parent = get_parent(); while (parent) { depth++; parent = parent->get_parent(); } return depth; }` | parent: ) const { size_t depth = 0; auto parent = get_parent(); while (parent) { depth++; = parent->get_parent( | `size_t` | 获取节点深度(根节点深度为0) |
| `std::string get_path() const { std::string path = "/" + m_name; auto parent = get_parent(); while (parent) { path = "/" + parent->get_name() + path; parent = parent->get_parent(); } return path; }` | parent: ) const { std::string path = "/" + m_name; auto parent = get_parent(); while (parent) { path = "/" + parent->get_name() + path; = parent->get_parent( | `std::string` | 获取节点路径(从根节点到当前节点的路径) |
| `ptr clone_with_children() const { auto node = clone(); for (const auto& child : m_children) { node->add_child(child->clone_with_children()); } return node; }` | node: ) const { auto = clone(); for (const auto& child : m_children) { node->add_child(child->clone_with_children() | `ptr` | 克隆节点及其子节点(深拷贝) |
| `auto node = clone()` | 无 | `auto node =` | 未提供说明 |
| `node->add_child(child->clone_with_children())` | child->clone_with_children(): child->clone_with_children() | `node->` | 未提供说明 |
| `static size_t generate_id() { static std::atomic<size_t> counter{0}; return counter++; }` | 无 | `size_t` | 生成唯一ID |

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

