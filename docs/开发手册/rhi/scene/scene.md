# scene

> 模块文件：`include/rhi/scene/scene.h`（声明） / 无独立 `.cpp`
> 职责：定义 render_queue_item、scene、scene_statistics 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/scene/scene.h` 的职责是：定义 render_queue_item、scene、scene_statistics 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `render_queue_item` | 渲染队列项 | 具体后端或调用方按接口使用 |
| `scene` | 提供场景根节点管理、更新遍历、渲染队列生成等功能 | 具体后端或调用方按接口使用 |
| `scene_statistics` | 获取场景统计信息 | 具体后端或调用方按接口使用 |

设计要点：

- `render_queue_item`：渲染队列项
- `scene`：提供场景根节点管理、更新遍历、渲染队列生成等功能
- `scene_statistics`：获取场景统计信息

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/scene/scene.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `scene_node.h` | 由源码声明引入 |
| `#include` | `camera_node.h` | 由源码声明引入 |
| `#include` | `light_node.h` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `unordered_set` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct render_queue_item`

渲染队列项

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `node` | `scene_node::ptr` | `见定义` | 场景节点 |
| `distance_to_camera` | `float` | `见定义` | 到相机的距离(用于排序) |
| `transparent` | `bool` | `见定义` | 是否透明 |

### `class scene`

提供场景根节点管理、更新遍历、渲染队列生成等功能

无公开字段。

### `struct scene_statistics`

获取场景统计信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `total_nodes` | `size_t` | `见定义` | 未提供说明 |
| `visible_nodes` | `size_t` | `见定义` | 未提供说明 |
| `camera_count` | `size_t` | `见定义` | 未提供说明 |
| `light_count` | `size_t` | `见定义` | 未提供说明 |
| `max_depth` | `size_t` | `见定义` | 未提供说明 |

## 4. API 参考

### `render_queue_item`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool operator<(const render_queue_item& other) const` | other: const render_queue_item& | `bool` | 排序比较器(不透明物体从近到远,透明物体从远到近) |

### `scene`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit scene(const std::string& name = "scene") : m_name(name) , m_root(std::make_shared<scene_node>("root", node_type::empty)) , m_active_camera(nullptr) , m_ambient_light(0.1f)` | name: const std::string& = "scene") : m_name(name) , m_root(std::make_shared<scene_node>("root", node_type::empty)) , m_active_camera(nullptr) , m_ambient_light(0.1f | `构造` | 构造函数 |
| `virtual ~scene() = default; const std::string& get_name() const` | 无 | `析构` | 构造函数 |
| `return m_root->find_child(name); } scene_node::ptr find_node_by_id(size_t id) const` | id: name); } scene_node::ptr find_node_by_id(size_t | `return m_root->` | 未提供说明 |
| `} }); return result; } std::vector<camera_node::ptr> get_all_cameras() const` | 无 | `} }); return result; } std::vector<camera_node::ptr>` | 获取所有相机 |
| `const std::string& get_name() const { return m_name; }` | 无 | `const std::string&` | 获取场景名称 |
| `void set_name(const std::string& name) { m_name = name; }` | name: const std::string& | `void` | 设置场景名称 |
| `scene_node::ptr get_root() const { return m_root; }` | 无 | `scene_node::ptr` | 获取根节点 |
| `camera_node::ptr get_active_camera() const { return m_active_camera; }` | 无 | `camera_node::ptr` | 获取活动相机 |
| `void set_active_camera(camera_node::ptr camera) { m_active_camera = camera; }` | camera: camera_node::ptr | `void` | 设置活动相机 |
| `const glm::vec3& get_ambient_light() const { return m_ambient_light; }` | 无 | `const glm::vec3&` | 获取环境光 |
| `void set_ambient_light(const glm::vec3& ambient) { m_ambient_light = ambient; }` | ambient: const glm::vec3& | `void` | 设置环境光 |
| `void update() { if (!m_root) return; m_root->update_world_transform(); if (m_active_camera) { m_active_camera->get_frustum(); } }` | ) { if (!m_root) return; m_root->update_world_transform(); if (m_active_camera) { m_active_camera->get_frustum(: ) { if (!m_root) return; m_root->update_world_transform(); if (m_active_camera) { m_active_camera->get_frustum( | `void` | 更新整个场景(更新变换矩阵、剔除等) |
| `m_root->update_world_transform()` | 无 | `m_root->` | 更新所有节点的世界变换矩阵 |
| `m_active_camera->get_frustum()` | 无 | `m_active_camera->` | 未提供说明 |
| `scene_node::ptr find_node(const std::string& name) const { if (!m_root) return nullptr; return m_root->find_child(name); }` | name: const std::string& name) const { if (!m_root) return nullptr; return m_root->find_child( | `scene_node::ptr` | 根据名称查找节点 |
| `return m_root->find_child(name)` | name: name | `return m_root->` | 未提供说明 |
| `scene_node::ptr find_node_by_id(size_t id) const { if (!m_root) return nullptr; return m_root->find_child_by_id(id); }` | id: size_t id) const { if (!m_root) return nullptr; return m_root->find_child_by_id( | `scene_node::ptr` | 根据ID查找节点 |
| `return m_root->find_child_by_id(id)` | id: id | `return m_root->` | 未提供说明 |
| `template<typename T> std::vector<std::shared_ptr<T>> find_all_nodes_of_type() const { std::vector<std::shared_ptr<T>> result; if (!m_root) return result; m_root->traverse([&result](scene_node::ptr node) { if (auto typed_node = std::dynamic_pointer_cast<T>(node)) { result.push_back(typed_node); } }); return result; }` | typed_node: ) const { std::vector<std::shared_ptr<T>> result; if (!m_root) return result; m_root->traverse([&result](scene_node::ptr node) { if (auto = std::dynamic_pointer_cast<T>(node)) { result.push_back(typed_node); } } | `template<typename T> std::vector<std::shared_ptr<T>>` | 未提供说明 |
| `m_root->traverse([&result](scene_node::ptr node) { if (auto typed_node = std::dynamic_pointer_cast<T>(node)) { result.push_back(typed_node); } })` | typed_node: [&result](scene_node::ptr node) { if (auto = std::dynamic_pointer_cast<T>(node)) { result.push_back(typed_node); } } | `m_root->` | 未提供说明 |
| `result.push_back(typed_node)` | typed_node: typed_node | `result.` | 未提供说明 |
| `std::vector<camera_node::ptr> get_all_cameras() const { return find_all_nodes_of_type<camera_node>(); }` | ) const { return find_all_nodes_of_type<camera_node>(: ) const { return find_all_nodes_of_type<camera_node>( | `std::vector<camera_node::ptr>` | 获取所有相机 |
| `std::vector<light_node::ptr> get_all_lights() const { return find_all_nodes_of_type<light_node>(); }` | ) const { return find_all_nodes_of_type<light_node>(: ) const { return find_all_nodes_of_type<light_node>( | `std::vector<light_node::ptr>` | 获取所有灯光 |
| `std::vector<light_node::ptr> get_visible_lights() const { auto all_lights = get_all_lights(); std::vector<light_node::ptr> visible_lights; for (auto& light : all_lights) { if (!light->is_visible_in_hierarchy()) { continue; } if (m_active_camera && light->get_light_type() != light_type::directional) { float distance = glm::distance( light->get_world_position(), m_active_camera->get_world_position() ); if (distance > light->get_range() * 2.0f) { continue; } } visible_lights.push_back(light); } return visible_lights; }` | distance: ) const { auto all_lights = get_all_lights(); std::vector<light_node::ptr> visible_lights; for (auto& light : all_lights) { if (!light->is_visible_in_hierarchy()) { continue; } if (m_active_camera && light->get_light_type() != light_type::directional) { float = glm::distance( light->get_world_position(), m_active_camera->get_world_position() ); if (distance > light->get_range() * 2.0f) { continue; } } visible_lights.push_back(light | `std::vector<light_node::ptr>` | 获取可见灯光(考虑可见性和距离) |
| `auto all_lights = get_all_lights()` | 无 | `auto all_lights =` | 未提供说明 |
| `float distance = glm::distance( light->get_world_position(), m_active_camera->get_world_position() )` | light->get_world_position(), m_active_camera->get_world_position(): light->get_world_position(), m_active_camera->get_world_position() | `float distance =` | 未提供说明 |
| `visible_lights.push_back(light)` | light: light | `visible_lights.` | 未提供说明 |
| `std::vector<render_queue_item> generate_render_queue(camera_node::ptr camera = nullptr) { std::vector<render_queue_item> queue; if (!camera) { camera = m_active_camera; } if (!camera \|\| !m_root) { return queue; } m_root->traverse([&](scene_node::ptr node) { if (!node->is_visible_in_hierarchy()) { return; } render_queue_item item; item.node = node; glm::vec3 node_pos = glm::vec3(node->get_world_transform()[3]); glm::vec3 camera_pos = camera->get_world_position(); item.distance_to_camera = glm::length(node_pos - camera_pos); item.transparent = false; queue.push_back(item); }); std::sort(queue.begin(), queue.end()); return queue; }` | transparent: camera_node::ptr camera = nullptr) { std::vector<render_queue_item> queue; if (!camera) { camera = m_active_camera; } if (!camera \|\| !m_root) { return queue; } m_root->traverse([&](scene_node::ptr node) { if (!node->is_visible_in_hierarchy()) { return; } render_queue_item item; item.node = node; glm::vec3 node_pos = glm::vec3(node->get_world_transform()[3]); glm::vec3 camera_pos = camera->get_world_position(); item.distance_to_camera = glm::length(node_pos - camera_pos); item. = false; queue.push_back(item); }); std::sort(queue.begin(), queue.end() | `std::vector<render_queue_item>` | 生成渲染队列(根据相机视锥体剔除) |
| `m_root->traverse([&](scene_node::ptr node) { if (!node->is_visible_in_hierarchy()) { return; } render_queue_item item; item.node = node; glm::vec3 node_pos = glm::vec3(node->get_world_transform()[3]); glm::vec3 camera_pos = camera->get_world_position(); item.distance_to_camera = glm::length(node_pos - camera_pos); item.transparent = false; queue.push_back(item); })` | transparent: [&](scene_node::ptr node) { if (!node->is_visible_in_hierarchy()) { return; } render_queue_item item; item.node = node; glm::vec3 node_pos = glm::vec3(node->get_world_transform()[3]); glm::vec3 camera_pos = camera->get_world_position(); item.distance_to_camera = glm::length(node_pos - camera_pos); item. = false; queue.push_back(item); } | `m_root->` | 遍历所有节点,进行视锥体剔除 |
| `glm::vec3 node_pos = glm::vec3(node->get_world_transform()[3])` | node->get_world_transform()[3]: node->get_world_transform()[3] | `glm::vec3 node_pos =` | 未提供说明 |
| `glm::vec3 camera_pos = camera->get_world_position()` | 无 | `glm::vec3 camera_pos = camera->` | 未提供说明 |
| `item.distance_to_camera = glm::length(node_pos - camera_pos)` | camera_pos: node_pos - | `item.distance_to_camera =` | 未提供说明 |
| `queue.push_back(item)` | item: item | `queue.` | 未提供说明 |
| `std::sort(queue.begin(), queue.end())` | queue.begin(): queue.begin(), queue.end(): queue.end() | `构造` | 排序渲染队列 |
| `bool is_node_visible(scene_node::ptr node, camera_node::ptr camera = nullptr) const { if (!camera) { camera = m_active_camera; } if (!camera) { return true; } glm::vec3 position = glm::vec3(node->get_world_transform()[3]); return camera->is_point_visible(position); }` | node: scene_node::ptr, position: camera_node::ptr camera = nullptr) const { if (!camera) { camera = m_active_camera; } if (!camera) { return true; } glm::vec3 = glm::vec3(node->get_world_transform()[3]); return camera->is_point_visible(position | `bool` | 检查节点是否在视锥体内 |
| `return camera->is_point_visible(position)` | position: position | `return camera->` | 未提供说明 |
| `std::vector<scene_node::ptr> cull_nodes( const std::vector<scene_node::ptr>& nodes, camera_node::ptr camera = nullptr ) const { std::vector<scene_node::ptr> visible_nodes; for (auto& node : nodes) { if (is_node_visible(node, camera)) { visible_nodes.push_back(node); } } return visible_nodes; }` | nodes: const std::vector<scene_node::ptr>&, camera: camera_node::ptr = nullptr ) const { std::vector<scene_node::ptr> visible_nodes; for (auto& node : nodes) { if (is_node_visible(node, camera)) { visible_nodes.push_back(node | `std::vector<scene_node::ptr>` | 剔除不可见节点 |
| `visible_nodes.push_back(node)` | node: node | `visible_nodes.` | 未提供说明 |
| `size_t get_node_count() const { size_t count = 0; if (m_root) { m_root->traverse([&count](scene_node::ptr) { count++; }); } return count; }` | count: ) const { size_t = 0; if (m_root) { m_root->traverse([&count](scene_node::ptr) { count++; } | `size_t` | 获取节点总数 |
| `m_root->traverse([&count](scene_node::ptr) { count++; })` | [&count](scene_node::ptr) { count++; }: [&count](scene_node::ptr) { count++; } | `m_root->` | 未提供说明 |
| `size_t get_visible_node_count() const { size_t count = 0; if (m_root) { m_root->traverse([&count](scene_node::ptr node) { if (node->is_visible_in_hierarchy()) { count++; } }); } return count; }` | count: ) const { size_t = 0; if (m_root) { m_root->traverse([&count](scene_node::ptr node) { if (node->is_visible_in_hierarchy()) { count++; } } | `size_t` | 获取可见节点数量 |
| `m_root->traverse([&count](scene_node::ptr node) { if (node->is_visible_in_hierarchy()) { count++; } })` | [&count](scene_node::ptr node) { if (node->is_visible_in_hierarchy()) { count++; } }: [&count](scene_node::ptr node) { if (node->is_visible_in_hierarchy()) { count++; } } | `m_root->` | 未提供说明 |
| `scene_statistics get_statistics() const { scene_statistics stats{}; stats.total_nodes = get_node_count(); stats.visible_nodes = get_visible_node_count(); stats.camera_count = get_all_cameras().size(); stats.light_count = get_all_lights().size(); stats.max_depth = 0; if (m_root) { m_root->traverse([&stats](scene_node::ptr node) { size_t depth = node->get_depth(); if (depth > stats.max_depth) { stats.max_depth = depth; } }); } return stats; }` | max_depth: ) const { scene_statistics stats{}; stats.total_nodes = get_node_count(); stats.visible_nodes = get_visible_node_count(); stats.camera_count = get_all_cameras().size(); stats.light_count = get_all_lights().size(); stats.max_depth = 0; if (m_root) { m_root->traverse([&stats](scene_node::ptr node) { size_t depth = node->get_depth(); if (depth > stats.max_depth) { stats. = depth; } } | `scene_statistics` | 未提供说明 |
| `stats.total_nodes = get_node_count()` | 无 | `stats.total_nodes =` | 未提供说明 |
| `stats.visible_nodes = get_visible_node_count()` | 无 | `stats.visible_nodes =` | 未提供说明 |
| `stats.camera_count = get_all_cameras().size()` | ).size(: ).size( | `stats.camera_count =` | 未提供说明 |
| `stats.light_count = get_all_lights().size()` | ).size(: ).size( | `stats.light_count =` | 未提供说明 |
| `m_root->traverse([&stats](scene_node::ptr node) { size_t depth = node->get_depth(); if (depth > stats.max_depth) { stats.max_depth = depth; } })` | max_depth: [&stats](scene_node::ptr node) { size_t depth = node->get_depth(); if (depth > stats.max_depth) { stats. = depth; } } | `m_root->` | 未提供说明 |
| `size_t depth = node->get_depth()` | 无 | `size_t depth = node->` | 未提供说明 |
| `void clear() { if (m_root) { m_root->remove_all_children(); } m_active_camera = nullptr; }` | ) { if (m_root) { m_root->remove_all_children(: ) { if (m_root) { m_root->remove_all_children( | `void` | 清空场景 |
| `m_root->remove_all_children()` | 无 | `m_root->` | 未提供说明 |
| `void add_node(scene_node::ptr node) { if (m_root && node) { m_root->add_child(node); } }` | node: scene_node::ptr node) { if (m_root && node) { m_root->add_child( | `void` | 添加节点到根节点 |
| `m_root->add_child(node)` | node: node | `m_root->` | 未提供说明 |
| `void remove_node(scene_node::ptr node) { if (node) { if (auto parent = node->get_parent()) { parent->remove_child(node); } } }` | parent: scene_node::ptr node) { if (node) { if (auto = node->get_parent()) { parent->remove_child(node | `void` | 移除节点 |
| `parent->remove_child(node)` | node: node | `parent->` | 未提供说明 |
| `ptr clone() const { auto new_scene = std::make_shared<scene>(m_name + "_clone"); if (m_root) { new_scene->m_root = m_root->clone_with_children(); } new_scene->m_ambient_light = m_ambient_light; if (m_active_camera) { auto cameras = new_scene->get_all_cameras(); for (auto& camera : cameras) { if (camera->get_name() == m_active_camera->get_name()) { new_scene->set_active_camera(camera); break; } } } return new_scene; }` | ) const { auto new_scene = std::make_shared<scene>(m_name + "_clone"); if (m_root) { new_scene->m_root = m_root->clone_with_children(); } new_scene->m_ambient_light = m_ambient_light; if (m_active_camera) { auto cameras = new_scene->get_all_cameras(); for (auto& camera : cameras) { if (camera->get_name() =: ) const { auto new_scene = std::make_shared<scene>(m_name + "_clone"); if (m_root) { new_scene->m_root = m_root->clone_with_children(); } new_scene->m_ambient_light = m_ambient_light; if (m_active_camera) { auto cameras = new_scene->get_all_cameras(); for (auto& camera : cameras) { if (camera->get_name() = = m_active_camera->get_name()) { new_scene->set_active_camera(camera | `ptr` | 克隆场景 |
| `new_scene->m_root = m_root->clone_with_children()` | 无 | `new_scene->m_root = m_root->` | 未提供说明 |
| `new_scene->set_active_camera(camera)` | camera: camera | `new_scene->` | 未提供说明 |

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

