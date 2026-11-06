# mesh_data

> 模块文件：`include/rhi/asset/mesh_data.h`（声明） / 无独立 `.cpp`
> 职责：定义 vertex、bounding_box、sub_mesh、mesh_data 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/asset/mesh_data.h` 的职责是：定义 vertex、bounding_box、sub_mesh、mesh_data 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `vertex` | 顶点数据 | 具体后端或调用方按接口使用 |
| `bounding_box` | 轴对齐包围盒 | 具体后端或调用方按接口使用 |
| `sub_mesh` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `mesh_data` | 网格数据 | 具体后端或调用方按接口使用 |

设计要点：

- `vertex`：顶点数据
- `bounding_box`：轴对齐包围盒
- `mesh_data`：网格数据

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/asset/mesh_data.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `glm/glm.hpp` | 由源码声明引入 |
| `#include` | `cmath` | 由源码声明引入 |
| `#include` | `limits` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct vertex`

顶点数据

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `position` | `glm::vec3` | `见定义` | 位置 |
| `normal` | `glm::vec3` | `见定义` | 法线 |
| `tex_coord` | `glm::vec2` | `见定义` | 纹理坐标 |
| `tangent` | `glm::vec4` | `见定义` | 切线(w分量用于切线方向) |

### `struct bounding_box`

轴对齐包围盒

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `min` | `glm::vec3` | `见定义` | 最小点 |
| `max` | `glm::vec3` | `见定义` | 最大点 |
| `else` | `else` | `见定义` | 未提供说明 |

### `struct sub_mesh`

子网格

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 子网格名称 |
| `index_start` | `uint32_t` | `见定义` | 索引起始位置 |
| `index_count` | `uint32_t` | `见定义` | 索引数量 |
| `vertex_start` | `uint32_t` | `见定义` | 顶点起始位置 |
| `vertex_count` | `uint32_t` | `见定义` | 顶点数量 |
| `material_index` | `int32_t` | `见定义` | 材质索引(-1表示无材质) |
| `bounds` | `bounding_box` | `见定义` | 包围盒 |

### `struct mesh_data`

网格数据

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 网格名称 |
| `vertices` | `std::vector<vertex>` | `见定义` | 顶点数据 |
| `indices` | `std::vector<uint32_t>` | `见定义` | 索引数据 |
| `sub_meshes` | `std::vector<sub_mesh>` | `见定义` | 子网格列表 |
| `bounds` | `bounding_box` | `见定义` | 包围盒 |

## 4. API 参考

### `vertex`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `vertex() : position(0.0f) , normal(0.0f, 1.0f, 0.0f) , tex_coord(0.0f) , tangent(1.0f, 0.0f, 0.0f, 1.0f)` | f: ) : position(0.0f) , normal(0.0, f: 1.0, f: 0.0f) , tex_coord(0.0f) , tangent(1.0, f: 0.0, f: 0.0, f: 1.0 | `构造` | 默认构造 |
| `vertex(const glm::vec3& pos, const glm::vec3& norm, const glm::vec2& uv, const glm::vec4& tan) : position(pos) , normal(norm) , tex_coord(uv) , tangent(tan)` | pos: const glm::vec3&, norm: const glm::vec3&, uv: const glm::vec2&, tan: const glm::vec4& tan) : position(pos) , normal(norm) , tex_coord(uv) , tangent( | `构造` | 默认构造 |
| `vertex(const glm::vec3& pos, const glm::vec3& norm) : position(pos) , normal(norm) , tex_coord(0.0f) , tangent(1.0f, 0.0f, 0.0f, 1.0f) { }` | pos: const glm::vec3&, f: const glm::vec3& norm) : position(pos) , normal(norm) , tex_coord(0.0f) , tangent(1.0, f: 0.0, f: 0.0, f: 1.0 | `构造` | 未提供说明 |
| `static size_t get_stride() { return sizeof(vertex); }` | vertex: ) { return sizeof( | `size_t` | 计算顶点大小(字节) |

### `bounding_box`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bounding_box() : min(std::numeric_limits<float>::max()) , max(std::numeric_limits<float>::lowest())` | ) : min(std::numeric_limits<float>::max()) , max(std::numeric_limits<float>::lowest(): ) : min(std::numeric_limits<float>::max()) , max(std::numeric_limits<float>::lowest() | `构造` | 默认构造(无效包围盒) |
| `bounding_box(const glm::vec3& min_point, const glm::vec3& max_point) : min(min_point) , max(max_point)` | min_point: const glm::vec3&, max_point: const glm::vec3& max_point) : min(min_point) , max( | `构造` | 默认构造(无效包围盒) |
| `else if (size.y >= size.z)` | size.y >: size.y > = size.z | `else` | 未提供说明 |
| `bool contains(const glm::vec3& point) const` | point: const glm::vec3& | `bool` | 检查点是否在包围盒内 |
| `explicit bounding_box(const std::vector<glm::vec3>& points) { reset(); for (const auto& point : points) { expand(point); } }` | point: const std::vector<glm::vec3>& points) { reset(); for (const auto& point : points) { expand( | `构造` | 从点集构造 |
| `reset()` | 无 | `构造` | 未提供说明 |
| `expand(point)` | point: point | `构造` | 未提供说明 |
| `void reset() { min = glm::vec3(std::numeric_limits<float>::max()); max = glm::vec3(std::numeric_limits<float>::lowest()); }` | max: ) { min = glm::vec3(std::numeric_limits<float>::max()); = glm::vec3(std::numeric_limits<float>::lowest() | `void` | 重置为无效状态 |
| `min = glm::vec3(std::numeric_limits<float>::max())` | std::numeric_limits<float>::max(): std::numeric_limits<float>::max() | `min =` | 未提供说明 |
| `max = glm::vec3(std::numeric_limits<float>::lowest())` | std::numeric_limits<float>::lowest(): std::numeric_limits<float>::lowest() | `max =` | 未提供说明 |
| `void expand(const glm::vec3& point) { min = glm::min(min, point); max = glm::max(max, point); }` | min: const glm::vec3& point) { = glm::min(min, max: point); = glm::max(max, point: point | `void` | 扩展包围盒以包含点 |
| `min = glm::min(min, point)` | min: min, point: point | `min =` | 未提供说明 |
| `max = glm::max(max, point)` | max: max, point: point | `max =` | 未提供说明 |
| `void expand(const bounding_box& other) { min = glm::min(min, other.min); max = glm::max(max, other.max); }` | min: const bounding_box& other) { = glm::min(min, max: other.min); = glm::max(max, max: other. | `void` | 扩展包围盒以包含另一个包围盒 |
| `min = glm::min(min, other.min)` | min: min, min: other. | `min =` | 未提供说明 |
| `max = glm::max(max, other.max)` | max: max, max: other. | `max =` | 未提供说明 |
| `glm::vec3 get_center() const { return (min + max) * 0.5f; }` | max: ) const { return (min + | `glm::vec3` | 获取中心点 |
| `glm::vec3 get_size() const { return max - min; }` | 无 | `glm::vec3` | 获取尺寸 |
| `glm::vec3 get_half_size() const { return get_size() * 0.5f; }` | ) const { return get_size(: ) const { return get_size( | `glm::vec3` | 获取半尺寸 |
| `float get_volume() const { glm::vec3 size = get_size(); return size.x * size.y * size.z; }` | size: ) const { glm::vec3 = get_size( | `float` | 获取体积 |
| `float get_surface_area() const { glm::vec3 size = get_size(); return 2.0f * (size.x * size.y + size.y * size.z + size.z * size.x); }` | size: ) const { glm::vec3 = get_size(); return 2.0f * (size.x * size.y + size.y * size.z + size.z * size.x | `float` | 获取表面积 |
| `int get_longest_axis() const { glm::vec3 size = get_size(); if (size.x >= size.y && size.x >= size.z) { return 0; } else if (size.y >= size.z) { return 1; } else { return 2; } }` | ) const { glm::vec3 size = get_size(); if (size.x >= size.y && size.x >= size.z) { return 0; } else if (size.y >: ) const { glm::vec3 size = get_size(); if (size.x >= size.y && size.x >= size.z) { return 0; } else if (size.y > = size.z | `int` | 获取最长轴 |
| `bool is_valid() const { return min.x <= max.x && min.y <= max.y && min.z <= max.z; }` | 无 | `bool` | 检查是否有效 |
| `bool intersects(const bounding_box& other) const { return (min.x <= other.max.x && max.x >= other.min.x) && (min.y <= other.max.y && max.y >= other.min.y) && (min.z <= other.max.z && max.z >= other.min.z); }` | const bounding_box& other) const { return (min.x <= other.max.x && max.x >= other.min.x) && (min.y <= other.max.y && max.y >= other.min.y) && (min.z <= other.max.z && max.z >: const bounding_box& other) const { return (min.x <= other.max.x && max.x >= other.min.x) && (min.y <= other.max.y && max.y >= other.min.y) && (min.z <= other.max.z && max.z > = other.min.z | `bool` | 检查是否与另一个包围盒相交 |
| `bool intersects_sphere(const glm::vec3& center, float radius) const { glm::vec3 closest = glm::clamp(center, min, max); float distance_sq = glm::dot(closest - center, closest - center); return distance_sq <= radius * radius; }` | center: const glm::vec3&, closest: float radius) const { glm::vec3 = glm::clamp(center, min: min, distance_sq: max); float = glm::dot(closest - center, center: closest - | `bool` | 与球体相交测试 |
| `glm::vec3 closest = glm::clamp(center, min, max)` | center: center, min: min, max: max | `glm::vec3 closest =` | 找到包围盒上离球心最近的点 |
| `float distance_sq = glm::dot(closest - center, closest - center)` | center: closest -, center: closest - | `float distance_sq =` | 计算距离平方 |
| `bool intersects_ray(const glm::vec3& origin, const glm::vec3& direction, float& t_min, float& t_max) const { t_min = 0.0f; t_max = std::numeric_limits<float>::max(); for (int i = 0; i < 3; ++i) { if (std::abs(direction[i]) < 1e-6f) { if (origin[i] < min[i] \|\| origin[i] > max[i]) { return false; } } else { float t1 = (min[i] - origin[i]) / direction[i]; float t2 = (max[i] - origin[i]) / direction[i]; if (t1 > t2) { std::swap(t1, t2); } t_min = std::max(t_min, t1); t_max = std::min(t_max, t2); if (t_min > t_max) { return false; } } } return true; }` | origin: const glm::vec3&, direction: const glm::vec3&, t_min: float&, t_max: float& t_max) const { t_min = 0.0f; t_max = std::numeric_limits<float>::max(); for (int i = 0; i < 3; ++i) { if (std::abs(direction[i]) < 1e-6f) { if (origin[i] < min[i] \|\| origin[i] > max[i]) { return false; } } else { float t1 = (min[i] - origin[i]) / direction[i]; float t2 = (max[i] - origin[i]) / direction[i]; if (t1 > t2) { std::swap(t1, t2); } t_min = std::max(t_min, t1); = std::min(t_max, t2); if (t_min > t_max | `bool` | 与射线相交测试 |
| `t_max = std::numeric_limits<float>::max()` | 无 | `t_max =` | 未提供说明 |
| `std::swap(t1, t2)` | t1: t1, t2: t2 | `构造` | 未提供说明 |
| `t_min = std::max(t_min, t1)` | t_min: t_min, t1: t1 | `t_min =` | 未提供说明 |
| `t_max = std::min(t_max, t2)` | t_max: t_max, t2: t2 | `t_max =` | 未提供说明 |
| `bounding_box transform(const glm::mat4& matrix) const { bounding_box result; for (int i = 0; i < 8; ++i) { glm::vec3 corner( (i & 1) ? max.x : min.x, (i & 2) ? max.y : min.y, (i & 4) ? max.z : min.z ); glm::vec4 transformed = matrix * glm::vec4(corner, 1.0f); result.expand(glm::vec3(transformed)); } return result; }` | transformed: const glm::mat4& matrix) const { bounding_box result; for (int i = 0; i < 8; ++i) { glm::vec3 corner( (i & 1) ? max.x : min.x, (i & 2) ? max.y : min.y, (i & 4) ? max.z : min.z ); glm::vec4 = matrix * glm::vec4(corner, 1.0f); result.expand(glm::vec3(transformed) | `bounding_box` | 变换包围盒 |
| `glm::vec3 corner( (i & 1) ? max.x : min.x, (i & 2) ? max.y : min.y, (i & 4) ? max.z : min.z )` | x: (i & 1) ? max.x : min., y: (i & 2) ? max.y : min., z: (i & 4) ? max.z : min. | `glm::vec3` | 未提供说明 |
| `glm::vec4 transformed = matrix * glm::vec4(corner, 1.0f)` | corner: corner, f: 1.0 | `glm::vec4 transformed = matrix *` | 未提供说明 |
| `result.expand(glm::vec3(transformed))` | glm::vec3(transformed): glm::vec3(transformed) | `result.` | 未提供说明 |

### `sub_mesh`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `sub_mesh() : index_start(0) , index_count(0) , vertex_start(0) , vertex_count(0) , material_index(-1)` | ) : index_start(0) , index_count(0) , vertex_start(0) , vertex_count(0) , material_index(-1: ) : index_start(0) , index_count(0) , vertex_start(0) , vertex_count(0) , material_index(-1 | `构造` | 未提供说明 |

### `mesh_data`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `mesh_data() = default` | 无 | `构造` | 默认构造 |
| `explicit mesh_data(const std::string& mesh_name) : name(mesh_name)` | mesh_name: const std::string& mesh_name) : name( | `构造` | 默认构造 |
| `void calculate_bounds()` | 无 | `void` | 计算包围盒 |
| `size_t get_index_count() const` | 无 | `size_t` | 获取索引数量 |
| `void calculate_bounds() { bounds.reset(); for (const auto& vertex : vertices) { bounds.expand(vertex.position); } for (auto& sub : sub_meshes) { sub.bounds.reset(); for (uint32_t i = 0; i < sub.index_count; ++i) { uint32_t idx = sub.index_start + i; if (idx < indices.size() && indices[idx] < vertices.size()) { sub.bounds.expand(vertices[indices[idx]].position); } } } }` | idx: ) { bounds.reset(); for (const auto& vertex : vertices) { bounds.expand(vertex.position); } for (auto& sub : sub_meshes) { sub.bounds.reset(); for (uint32_t i = 0; i < sub.index_count; ++i) { uint32_t = sub.index_start + i; if (idx < indices.size() && indices[idx] < vertices.size()) { sub.bounds.expand(vertices[indices[idx]].position | `void` | 计算包围盒 |
| `bounds.reset()` | 无 | `bounds.` | 未提供说明 |
| `bounds.expand(vertex.position)` | position: vertex. | `bounds.` | 未提供说明 |
| `sub.bounds.expand(vertices[indices[idx]].position)` | position: vertices[indices[idx]]. | `sub.bounds.` | 未提供说明 |
| `void calculate_tangents() { for (size_t i = 0; i + 2 < indices.size(); i += 3) { uint32_t i0 = indices[i]; uint32_t i1 = indices[i + 1]; uint32_t i2 = indices[i + 2]; if (i0 >= vertices.size() \|\| i1 >= vertices.size() \|\| i2 >= vertices.size()) { continue; } vertex& v0 = vertices[i0]; vertex& v1 = vertices[i1]; vertex& v2 = vertices[i2]; glm::vec3 edge1 = v1.position - v0.position; glm::vec3 edge2 = v2.position - v0.position; glm::vec2 delta_uv1 = v1.tex_coord - v0.tex_coord; glm::vec2 delta_uv2 = v2.tex_coord - v0.tex_coord; float f = 1.0f / (delta_uv1.x * delta_uv2.y - delta_uv2.x * delta_uv1.y); glm::vec3 tangent; tangent.x = f * (delta_uv2.y * edge1.x - delta_uv1.y * edge2.x); tangent.y = f * (delta_uv2.y * edge1.y - delta_uv1.y * edge2.y); tangent.z = f * (delta_uv2.y * edge1.z - delta_uv1.y * edge2.z); v0.tangent = glm::vec4(glm::normalize(tangent), 1.0f); v1.tangent = glm::vec4(glm::normalize(tangent), 1.0f); v2.tangent = glm::vec4(glm::normalize(tangent), 1.0f); } }` | tangent: ) { for (size_t i = 0; i + 2 < indices.size(); i += 3) { uint32_t i0 = indices[i]; uint32_t i1 = indices[i + 1]; uint32_t i2 = indices[i + 2]; if (i0 >= vertices.size() \|\| i1 >= vertices.size() \|\| i2 >= vertices.size()) { continue; } vertex& v0 = vertices[i0]; vertex& v1 = vertices[i1]; vertex& v2 = vertices[i2]; glm::vec3 edge1 = v1.position - v0.position; glm::vec3 edge2 = v2.position - v0.position; glm::vec2 delta_uv1 = v1.tex_coord - v0.tex_coord; glm::vec2 delta_uv2 = v2.tex_coord - v0.tex_coord; float f = 1.0f / (delta_uv1.x * delta_uv2.y - delta_uv2.x * delta_uv1.y); glm::vec3 tangent; tangent.x = f * (delta_uv2.y * edge1.x - delta_uv1.y * edge2.x); tangent.y = f * (delta_uv2.y * edge1.y - delta_uv1.y * edge2.y); tangent.z = f * (delta_uv2.y * edge1.z - delta_uv1.y * edge2.z); v0.tangent = glm::vec4(glm::normalize(tangent), 1.0f); v1.tangent = glm::vec4(glm::normalize(tangent), 1.0f); v2. = glm::vec4(glm::normalize(tangent), 1.0f | `void` | 计算切线(如果缺失) |
| `i + 2 < indices.size()` | 无 | `i + 2 < indices.` | 遍历所有三角形 |
| `v0.tangent = glm::vec4(glm::normalize(tangent), 1.0f)` | glm::normalize(tangent): glm::normalize(tangent), f: 1.0 | `v0.tangent =` | 累加切线到顶点 |
| `void calculate_normals() { for (auto& vertex : vertices) { vertex.normal = glm::vec3(0.0f); } for (size_t i = 0; i + 2 < indices.size(); i += 3) { uint32_t i0 = indices[i]; uint32_t i1 = indices[i + 1]; uint32_t i2 = indices[i + 2]; if (i0 >= vertices.size() \|\| i1 >= vertices.size() \|\| i2 >= vertices.size()) { continue; } const glm::vec3& p0 = vertices[i0].position; const glm::vec3& p1 = vertices[i1].position; const glm::vec3& p2 = vertices[i2].position; glm::vec3 edge1 = p1 - p0; glm::vec3 edge2 = p2 - p0; glm::vec3 normal = glm::cross(edge1, edge2); vertices[i0].normal += normal; vertices[i1].normal += normal; vertices[i2].normal += normal; } for (auto& vertex : vertices) { vertex.normal = glm::normalize(vertex.normal); } }` | normal: ) { for (auto& vertex : vertices) { vertex.normal = glm::vec3(0.0f); } for (size_t i = 0; i + 2 < indices.size(); i += 3) { uint32_t i0 = indices[i]; uint32_t i1 = indices[i + 1]; uint32_t i2 = indices[i + 2]; if (i0 >= vertices.size() \|\| i1 >= vertices.size() \|\| i2 >= vertices.size()) { continue; } const glm::vec3& p0 = vertices[i0].position; const glm::vec3& p1 = vertices[i1].position; const glm::vec3& p2 = vertices[i2].position; glm::vec3 edge1 = p1 - p0; glm::vec3 edge2 = p2 - p0; glm::vec3 normal = glm::cross(edge1, edge2); vertices[i0].normal += normal; vertices[i1].normal += normal; vertices[i2].normal += normal; } for (auto& vertex : vertices) { vertex. = glm::normalize(vertex.normal | `void` | 计算法线(如果缺失) |
| `vertex.normal = glm::vec3(0.0f)` | f: 0.0 | `vertex.normal =` | 未提供说明 |
| `glm::vec3 normal = glm::cross(edge1, edge2)` | edge1: edge1, edge2: edge2 | `glm::vec3 normal =` | 未提供说明 |
| `vertex.normal = glm::normalize(vertex.normal)` | normal: vertex. | `vertex.normal =` | 未提供说明 |
| `size_t get_vertex_count() const { return vertices.size(); }` | ) const { return vertices.size(: ) const { return vertices.size( | `size_t` | 获取顶点数量 |
| `size_t get_index_count() const { return indices.size(); }` | ) const { return indices.size(: ) const { return indices.size( | `size_t` | 获取索引数量 |
| `size_t get_triangle_count() const { return indices.size() / 3; }` | ) const { return indices.size(: ) const { return indices.size( | `size_t` | 获取三角形数量 |
| `size_t get_vertex_data_size() const { return vertices.size() * sizeof(vertex); }` | vertex: ) const { return vertices.size() * sizeof( | `size_t` | 获取顶点数据大小(字节) |
| `size_t get_index_data_size() const { return indices.size() * sizeof(uint32_t); }` | uint32_t: ) const { return indices.size() * sizeof( | `size_t` | 获取索引数据大小(字节) |
| `bool is_valid() const { return !vertices.empty() && !indices.empty(); }` | ) const { return !vertices.empty() && !indices.empty(: ) const { return !vertices.empty() && !indices.empty( | `bool` | 检查是否有效 |
| `return !vertices.empty() && !indices.empty()` | ) && !indices.empty(: ) && !indices.empty( | `return !vertices.` | 未提供说明 |
| `void merge(const mesh_data& other) { uint32_t vertex_offset = static_cast<uint32_t>(vertices.size()); uint32_t index_offset = static_cast<uint32_t>(indices.size()); vertices.insert(vertices.end(), other.vertices.begin(), other.vertices.end()); for (uint32_t index : other.indices) { indices.push_back(index + vertex_offset); } for (auto sub : other.sub_meshes) { sub.index_start += index_offset; sub.vertex_start += vertex_offset; sub_meshes.push_back(sub); } bounds.expand(other.bounds); }` | index_offset: const mesh_data& other) { uint32_t vertex_offset = static_cast<uint32_t>(vertices.size()); uint32_t = static_cast<uint32_t>(indices.size()); vertices.insert(vertices.end(), other.vertices.begin(): other.vertices.begin(), other.vertices.end()); for (uint32_t index : other.indices) { indices.push_back(index + vertex_offset); } for (auto sub : other.sub_meshes) { sub.index_start += index_offset; sub.vertex_start +: other.vertices.end()); for (uint32_t index : other.indices) { indices.push_back(index + vertex_offset); } for (auto sub : other.sub_meshes) { sub.index_start += index_offset; sub.vertex_start + = vertex_offset; sub_meshes.push_back(sub); } bounds.expand(other.bounds | `void` | 合并另一个网格 |
| `vertices.insert(vertices.end(), other.vertices.begin(), other.vertices.end())` | vertices.end(): vertices.end(), other.vertices.begin(): other.vertices.begin(), other.vertices.end(): other.vertices.end() | `vertices.` | 合并顶点 |
| `indices.push_back(index + vertex_offset)` | vertex_offset: index + | `indices.` | 未提供说明 |
| `sub_meshes.push_back(sub)` | sub: sub | `sub_meshes.` | 未提供说明 |
| `bounds.expand(other.bounds)` | bounds: other. | `bounds.` | 扩展包围盒 |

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

