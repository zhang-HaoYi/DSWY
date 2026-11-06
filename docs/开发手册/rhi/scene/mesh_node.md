# mesh_node

> 模块文件：`include/rhi/scene/mesh_node.h`（声明） / 无独立 `.cpp`
> 职责：定义 mesh_node、mesh_stats 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/scene/mesh_node.h` 的职责是：定义 mesh_node、mesh_stats 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `mesh_node` | 管理网格数据、材质引用、包围盒，支持视锥体剔除 | 具体后端或调用方按接口使用 |
| `mesh_stats` | 获取网格统计信息 | 具体后端或调用方按接口使用 |

设计要点：

- `mesh_node`：管理网格数据、材质引用、包围盒，支持视锥体剔除
- `mesh_stats`：获取网格统计信息

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/scene/mesh_node.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `transform_node.h` | 由源码声明引入 |
| `#include` | `camera_node.h` | 由源码声明引入 |
| `#include` | `../asset/mesh_data.h` | 由源码声明引入 |
| `#include` | `../asset/material_data.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class mesh_node`

管理网格数据、材质引用、包围盒，支持视锥体剔除

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `node` | `return` | `见定义` | 未提供说明 |
| `mesh_stats` | `struct` | `见定义` | 获取网格统计信息 |

### `struct mesh_stats`

获取网格统计信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `vertex_count` | `size_t` | `见定义` | 未提供说明 |
| `index_count` | `size_t` | `见定义` | 未提供说明 |
| `triangle_count` | `size_t` | `见定义` | 未提供说明 |
| `sub_mesh_count` | `size_t` | `见定义` | 未提供说明 |
| `surface_area` | `float` | `见定义` | 未提供说明 |
| `volume` | `float` | `见定义` | 未提供说明 |
| `bounds` | `asset::bounding_box` | `见定义` | 未提供说明 |

## 4. API 参考

### `mesh_node`

继承关系：`public transform_node`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit mesh_node(const std::string& name = "mesh_node") : transform_node(name) , m_mesh(nullptr) , m_material(nullptr) , m_cast_shadows(true) , m_receive_shadows(true) , m_visible_in_frustum(true)` | name: const std::string& = "mesh_node") : transform_node(name) , m_mesh(nullptr) , m_material(nullptr) , m_cast_shadows(true) , m_receive_shadows(true) , m_visible_in_frustum(true | `构造` | 构造函数 |
| `static ptr create(const std::string& name = "mesh_node")` | name: const std::string& = "mesh_node" | `ptr` | 工厂方法 |
| `} ~mesh_node() override = default; std::shared_ptr<asset::mesh_data> get_mesh() const { return m_mesh` | override: ) = default; std::shared_ptr<asset::mesh_data> get_mesh( | `} ~` | 构造函数 |
| `} void set_mesh(std::shared_ptr<asset::mesh_data> mesh) { m_mesh = mesh` | mesh: std::shared_ptr<asset::mesh_data> | `} void` | 未提供说明 |
| `update_bounds_from_mesh()` | 无 | `构造` | 未提供说明 |
| `} bool has_mesh() const` | 无 | `} bool` | 检查是否有网格 |
| `return m_material; } void set_sub_mesh_material(size_t index, std::shared_ptr<asset::material_data> material)` | index: size_t, material: std::shared_ptr<asset::material_data> | `return m_material; } void` | 设置子网格材质 |
| `const asset::bounding_box& get_local_bounds() const` | 无 | `const asset::bounding_box&` | 获取本地包围盒 |
| `size_t get_triangle_count() const` | 无 | `size_t` | 获取三角形数量 |
| `size_t get_batch_count() const` | 无 | `size_t` | 获取渲染批次数量（按材质分组） |
| `float calculate_surface_area() const { if (!has_mesh()) return 0.0f; float area = 0.0f; const auto& vertices = m_mesh->vertices; const auto& indices = m_mesh->indices` | ) const { if (!has_mesh(): ) const { if (!has_mesh() | `float` | 计算网格表面积 |
| `for (size_t i = 0; i < indices.size(); i += 3)` | size_t i = 0; i < indices.size(); i +: size_t i = 0; i < indices.size(); i + = 3 | `构造` | 未提供说明 |
| `static ptr create_from_mesh( const std::string& name, std::shared_ptr<asset::mesh_data> mesh, std::shared_ptr<asset::material_data> material = nullptr ) { auto node = std::make_shared<mesh_node>(name); node->set_mesh(mesh); node->set_material(material); return node; }` | name: const std::string&, mesh: std::shared_ptr<asset::mesh_data>, node: std::shared_ptr<asset::material_data> material = nullptr ) { auto = std::make_shared<mesh_node>(name); node->set_mesh(mesh); node->set_material(material | `ptr` | 从网格数据创建 |
| `node->set_mesh(mesh)` | mesh: mesh | `node->` | 未提供说明 |
| `node->set_material(material)` | material: material | `node->` | 未提供说明 |
| `~mesh_node() override = default` | 无 | `析构` | 虚析构函数 |
| `std::shared_ptr<asset::mesh_data> get_mesh() const { return m_mesh; }` | 无 | `std::shared_ptr<asset::mesh_data>` | 获取网格数据 |
| `void set_mesh(std::shared_ptr<asset::mesh_data> mesh) { m_mesh = mesh; update_bounds_from_mesh(); }` | m_mesh: std::shared_ptr<asset::mesh_data> mesh) { = mesh; update_bounds_from_mesh( | `void` | 设置网格数据 |
| `bool has_mesh() const { return m_mesh != nullptr && m_mesh->is_valid(); }` | ) const { return m_mesh !: ) const { return m_mesh ! = nullptr && m_mesh->is_valid( | `bool` | 检查是否有网格 |
| `return m_mesh != nullptr && m_mesh->is_valid()` | 无 | `return m_mesh != nullptr && m_mesh->` | 未提供说明 |
| `std::shared_ptr<asset::material_data> get_material() const { return m_material; }` | 无 | `std::shared_ptr<asset::material_data>` | 获取材质 |
| `void set_material(std::shared_ptr<asset::material_data> material) { m_material = material; }` | material: std::shared_ptr<asset::material_data> | `void` | 设置材质 |
| `bool has_material() const { return m_material != nullptr; }` | 无 | `bool` | 检查是否有材质 |
| `std::shared_ptr<asset::material_data> get_sub_mesh_material(size_t index) const { if (index < m_sub_mesh_materials.size()) { return m_sub_mesh_materials[index]; } return m_material; }` | size_t index) const { if (index < m_sub_mesh_materials.size(): size_t index) const { if (index < m_sub_mesh_materials.size() | `std::shared_ptr<asset::material_data>` | 获取子网格材质（支持多材质） |
| `void set_sub_mesh_material(size_t index, std::shared_ptr<asset::material_data> material) { if (m_mesh && index < m_mesh->sub_meshes.size()) { if (index >= m_sub_mesh_materials.size()) { m_sub_mesh_materials.resize(index + 1); } m_sub_mesh_materials[index] = material; } }` | index: size_t, std::shared_ptr<asset::material_data> material) { if (m_mesh && index < m_mesh->sub_meshes.size()) { if (index >: std::shared_ptr<asset::material_data> material) { if (m_mesh && index < m_mesh->sub_meshes.size()) { if (index > = m_sub_mesh_materials.size()) { m_sub_mesh_materials.resize(index + 1 | `void` | 设置子网格材质 |
| `m_sub_mesh_materials.resize(index + 1)` | index + 1: index + 1 | `m_sub_mesh_materials.` | 未提供说明 |
| `asset::bounding_box get_world_bounds() const { if (!m_local_bounds.is_valid()) { return asset::bounding_box(); } return m_local_bounds.transform(get_world_transform()); }` | ) const { if (!m_local_bounds.is_valid()) { return asset::bounding_box(); } return m_local_bounds.transform(get_world_transform(): ) const { if (!m_local_bounds.is_valid()) { return asset::bounding_box(); } return m_local_bounds.transform(get_world_transform() | `asset::bounding_box` | 获取世界包围盒 |
| `return asset::bounding_box()` | 无 | `return` | 未提供说明 |
| `return m_local_bounds.transform(get_world_transform())` | get_world_transform(): get_world_transform() | `return m_local_bounds.` | 未提供说明 |
| `std::pair<glm::vec3, float> get_bounding_sphere() const { asset::bounding_box world_bounds = get_world_bounds(); glm::vec3 center = world_bounds.get_center(); float radius = glm::length(world_bounds.get_half_size()); return { center, radius }; }` | radius: ) const { asset::bounding_box world_bounds = get_world_bounds(); glm::vec3 center = world_bounds.get_center(); float = glm::length(world_bounds.get_half_size() | `std::pair<glm::vec3, float>` | 获取包围球（用于快速剔除） |
| `asset::bounding_box world_bounds = get_world_bounds()` | 无 | `asset::bounding_box world_bounds =` | 未提供说明 |
| `glm::vec3 center = world_bounds.get_center()` | 无 | `glm::vec3 center = world_bounds.` | 未提供说明 |
| `float radius = glm::length(world_bounds.get_half_size())` | world_bounds.get_half_size(): world_bounds.get_half_size() | `float radius =` | 未提供说明 |
| `bool is_visible_in_frustum(const frustum& f) const { if (!is_visible_in_hierarchy() \|\| !has_mesh()) { return false; } auto [center, radius] = get_bounding_sphere(); if (!f.is_sphere_inside(center, radius)) { return false; } asset::bounding_box world_bounds = get_world_bounds(); return f.is_aabb_inside(world_bounds.min, world_bounds.max); }` | center: const frustum& f) const { if (!is_visible_in_hierarchy() \|\| !has_mesh()) { return false; } auto [, world_bounds: radius] = get_bounding_sphere(); if (!f.is_sphere_inside(center, radius)) { return false; } asset::bounding_box = get_world_bounds(); return f.is_aabb_inside(world_bounds.min, max: world_bounds. | `bool` | 检查是否在视锥体内 |
| `auto [center, radius] = get_bounding_sphere()` | 无 | `auto [center, radius] =` | 先用包围球快速测试 |
| `return f.is_aabb_inside(world_bounds.min, world_bounds.max)` | min: world_bounds., max: world_bounds. | `return f.` | 未提供说明 |
| `void update_frustum_visibility(const frustum& f) { m_visible_in_frustum = is_visible_in_frustum(f); }` | m_visible_in_frustum: const frustum& f) { = is_visible_in_frustum(f | `void` | 更新可见性状态（由渲染器调用） |
| `m_visible_in_frustum = is_visible_in_frustum(f)` | f: f | `m_visible_in_frustum =` | 未提供说明 |
| `bool is_visible_in_frustum_cached() const { return m_visible_in_frustum; }` | 无 | `bool` | 获取视锥体可见性 |
| `bool get_cast_shadows() const { return m_cast_shadows; }` | 无 | `bool` | 是否投射阴影 |
| `void set_cast_shadows(bool cast) { m_cast_shadows = cast; }` | cast: bool | `void` | 未提供说明 |
| `bool get_receive_shadows() const { return m_receive_shadows; }` | 无 | `bool` | 是否接收阴影 |
| `void set_receive_shadows(bool receive) { m_receive_shadows = receive; }` | receive: bool | `void` | 未提供说明 |
| `size_t get_vertex_count() const { return m_mesh ? m_mesh->get_vertex_count() : 0; }` | ) const { return m_mesh ? m_mesh->get_vertex_count(: ) const { return m_mesh ? m_mesh->get_vertex_count( | `size_t` | 获取顶点数量 |
| `size_t get_index_count() const { return m_mesh ? m_mesh->get_index_count() : 0; }` | ) const { return m_mesh ? m_mesh->get_index_count(: ) const { return m_mesh ? m_mesh->get_index_count( | `size_t` | 获取索引数量 |
| `size_t get_triangle_count() const { return m_mesh ? m_mesh->get_triangle_count() : 0; }` | ) const { return m_mesh ? m_mesh->get_triangle_count(: ) const { return m_mesh ? m_mesh->get_triangle_count( | `size_t` | 获取三角形数量 |
| `size_t get_sub_mesh_count() const { return m_mesh ? m_mesh->sub_meshes.size() : 0; }` | ) const { return m_mesh ? m_mesh->sub_meshes.size(: ) const { return m_mesh ? m_mesh->sub_meshes.size( | `size_t` | 获取子网格数量 |
| `size_t get_batch_count() const { if (!has_mesh()) return 0; return m_mesh->sub_meshes.size(); }` | ) const { if (!has_mesh()) return 0; return m_mesh->sub_meshes.size(: ) const { if (!has_mesh()) return 0; return m_mesh->sub_meshes.size( | `size_t` | 获取渲染批次数量（按材质分组） |
| `return m_mesh->sub_meshes.size()` | 无 | `return m_mesh->sub_meshes.` | 未提供说明 |
| `scene_node::ptr clone() const override { auto node = std::make_shared<mesh_node>(get_name()); node->m_mesh = m_mesh; node->m_material = m_material; node->m_sub_mesh_materials = m_sub_mesh_materials; node->m_local_bounds = m_local_bounds; node->m_cast_shadows = m_cast_shadows; node->m_receive_shadows = m_receive_shadows; node->set_position(get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data()); return node; }` | m_receive_shadows: ) const override { auto node = std::make_shared<mesh_node>(get_name()); node->m_mesh = m_mesh; node->m_material = m_material; node->m_sub_mesh_materials = m_sub_mesh_materials; node->m_local_bounds = m_local_bounds; node->m_cast_shadows = m_cast_shadows; node-> = m_receive_shadows; node->set_position(get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data() | `scene_node::ptr` | 克隆节点 |
| `node->set_position(get_position())` | get_position(): get_position() | `node->` | 未提供说明 |
| `node->set_rotation(get_rotation())` | get_rotation(): get_rotation() | `node->` | 未提供说明 |
| `node->set_scale(get_scale())` | get_scale(): get_scale() | `node->` | 未提供说明 |
| `node->set_visible(is_visible())` | is_visible(): is_visible() | `node->` | 未提供说明 |
| `node->set_user_data(get_user_data())` | get_user_data(): get_user_data() | `node->` | 未提供说明 |
| `float calculate_surface_area() const { if (!has_mesh()) return 0.0f; float area = 0.0f; const auto& vertices = m_mesh->vertices; const auto& indices = m_mesh->indices; for (size_t i = 0; i < indices.size(); i += 3) { const auto& v0 = vertices[indices[i]]; const auto& v1 = vertices[indices[i + 1]]; const auto& v2 = vertices[indices[i + 2]]; glm::vec3 edge1 = v1.position - v0.position; glm::vec3 edge2 = v2.position - v0.position; area += glm::length(glm::cross(edge1, edge2)) * 0.5f; } return area; }` | ) const { if (!has_mesh()) return 0.0f; float area = 0.0f; const auto& vertices = m_mesh->vertices; const auto& indices = m_mesh->indices; for (size_t i = 0; i < indices.size(); i += 3) { const auto& v0 = vertices[indices[i]]; const auto& v1 = vertices[indices[i + 1]]; const auto& v2 = vertices[indices[i + 2]]; glm::vec3 edge1 = v1.position - v0.position; glm::vec3 edge2 = v2.position - v0.position; area +: ) const { if (!has_mesh()) return 0.0f; float area = 0.0f; const auto& vertices = m_mesh->vertices; const auto& indices = m_mesh->indices; for (size_t i = 0; i < indices.size(); i += 3) { const auto& v0 = vertices[indices[i]]; const auto& v1 = vertices[indices[i + 1]]; const auto& v2 = vertices[indices[i + 2]]; glm::vec3 edge1 = v1.position - v0.position; glm::vec3 edge2 = v2.position - v0.position; area + = glm::length(glm::cross(edge1, edge2): edge2) | `float` | 计算网格表面积 |
| `float calculate_volume() const { if (!has_mesh()) return 0.0f; float volume = 0.0f; const auto& vertices = m_mesh->vertices; const auto& indices = m_mesh->indices; for (size_t i = 0; i < indices.size(); i += 3) { const auto& v0 = vertices[indices[i]]; const auto& v1 = vertices[indices[i + 1]]; const auto& v2 = vertices[indices[i + 2]]; volume += glm::dot(v0.position, glm::cross(v1.position, v2.position)) / 6.0f; } return std::abs(volume); }` | ) const { if (!has_mesh()) return 0.0f; float volume = 0.0f; const auto& vertices = m_mesh->vertices; const auto& indices = m_mesh->indices; for (size_t i = 0; i < indices.size(); i += 3) { const auto& v0 = vertices[indices[i]]; const auto& v1 = vertices[indices[i + 1]]; const auto& v2 = vertices[indices[i + 2]]; volume +: ) const { if (!has_mesh()) return 0.0f; float volume = 0.0f; const auto& vertices = m_mesh->vertices; const auto& indices = m_mesh->indices; for (size_t i = 0; i < indices.size(); i += 3) { const auto& v0 = vertices[indices[i]]; const auto& v1 = vertices[indices[i + 1]]; const auto& v2 = vertices[indices[i + 2]]; volume + = glm::dot(v0.position, glm::cross(v1.position, volume: v2.position)) / 6.0f; } return std::abs( | `float` | 计算网格体积（仅适用于封闭网格） |
| `return std::abs(volume)` | volume: volume | `return` | 未提供说明 |
| `mesh_stats get_stats() const { mesh_stats stats{}; stats.vertex_count = get_vertex_count(); stats.index_count = get_index_count(); stats.triangle_count = get_triangle_count(); stats.sub_mesh_count = get_sub_mesh_count(); stats.surface_area = calculate_surface_area(); stats.volume = calculate_volume(); stats.bounds = m_local_bounds; return stats; }` | volume: ) const { mesh_stats stats{}; stats.vertex_count = get_vertex_count(); stats.index_count = get_index_count(); stats.triangle_count = get_triangle_count(); stats.sub_mesh_count = get_sub_mesh_count(); stats.surface_area = calculate_surface_area(); stats. = calculate_volume( | `mesh_stats` | 未提供说明 |
| `stats.vertex_count = get_vertex_count()` | 无 | `stats.vertex_count =` | 未提供说明 |
| `stats.index_count = get_index_count()` | 无 | `stats.index_count =` | 未提供说明 |
| `stats.sub_mesh_count = get_sub_mesh_count()` | 无 | `stats.sub_mesh_count =` | 未提供说明 |
| `stats.surface_area = calculate_surface_area()` | 无 | `stats.surface_area =` | 未提供说明 |
| `stats.volume = calculate_volume()` | 无 | `stats.volume =` | 未提供说明 |
| `void update_bounds_from_mesh() { if (m_mesh && m_mesh->is_valid()) { m_local_bounds = m_mesh->bounds; } else { m_local_bounds.reset(); } }` | m_local_bounds: ) { if (m_mesh && m_mesh->is_valid()) { = m_mesh->bounds; } else { m_local_bounds.reset( | `void` | 从网格更新包围盒 |
| `m_local_bounds.reset()` | 无 | `m_local_bounds.` | 未提供说明 |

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

