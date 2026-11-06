# camera_node

> 模块文件：`include/rhi/scene/camera_node.h`（声明） / 无独立 `.cpp`
> 职责：定义 frustum_plane、frustum、camera_node 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/scene/camera_node.h` 的职责是：定义 frustum_plane、frustum、camera_node 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `frustum_plane` | 视锥体平面 | 具体后端或调用方按接口使用 |
| `frustum` | 视锥体(6个平面) | 具体后端或调用方按接口使用 |
| `camera_node` | 提供视图矩阵、投影矩阵、视锥体剔除等功能 | 具体后端或调用方按接口使用 |

设计要点：

- `frustum_plane`：视锥体平面
- `frustum`：视锥体(6个平面)
- `camera_node`：提供视图矩阵、投影矩阵、视锥体剔除等功能

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/scene/camera_node.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `transform_node.h` | 由源码声明引入 |
| `#include` | `glm/gtc/matrix_transform.hpp` | 由源码声明引入 |
| `#include` | `array` | 由源码声明引入 |
| `#include` | `cmath` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `projection_type`

投影类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `perspective` | `0` | 透视投影 |
| `orthographic` | `1` | 正交投影 |

### `plane_index`

平面索引

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `left` | `0` | 未提供说明 |
| `right` | `1` | 未提供说明 |
| `top` | `2` | 未提供说明 |
| `bottom` | `3` | 未提供说明 |
| `near_plane` | `4` | 未提供说明 |
| `far_plane` | `5` | 未提供说明 |

### `struct frustum_plane`

视锥体平面

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `normal` | `glm::vec3` | `见定义` | 平面法线 |
| `distance` | `float` | `见定义` | 平面距离 |

### `class frustum`

视锥体(6个平面)

无公开字段。

### `class camera_node`

提供视图矩阵、投影矩阵、视锥体剔除等功能

无公开字段。

## 4. API 参考

### `frustum_plane`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `float distance_to_point(const glm::vec3& point) const` | point: const glm::vec3& | `float` | 计算点到平面的距离 |
| `bool is_point_in_front(const glm::vec3& point) const` | point: const glm::vec3& | `bool` | 判断点是否在平面的正方向 |
| `float distance_to_point(const glm::vec3& point) const { return glm::dot(normal, point) + distance; }` | normal: const glm::vec3& point) const { return glm::dot(, point: point | `float` | 计算点到平面的距离 |
| `bool is_point_in_front(const glm::vec3& point) const { return distance_to_point(point) >= 0.0f; }` | point: const glm::vec3& point) const { return distance_to_point( | `bool` | 判断点是否在平面的正方向 |

### `frustum`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void extract_from_matrix(const glm::mat4& view_projection) { glm::mat4 m = glm::transpose(view_projection); m_planes[left] = extract_plane(m[3] + m[0]); m_planes[right] = extract_plane(m[3] - m[0]); m_planes[bottom] = extract_plane(m[3] + m[1]); m_planes[top] = extract_plane(m[3] - m[1]); m_planes[near_plane] = extract_plane(m[3] + m[2]); m_planes[far_plane] = extract_plane(m[3] - m[2]); }` | m_planes: const glm::mat4& view_projection) { glm::mat4 m = glm::transpose(view_projection); m_planes[left] = extract_plane(m[3] + m[0]); m_planes[right] = extract_plane(m[3] - m[0]); m_planes[bottom] = extract_plane(m[3] + m[1]); m_planes[top] = extract_plane(m[3] - m[1]); m_planes[near_plane] = extract_plane(m[3] + m[2]); m_planes[far_plane] = extract_plane(m[3] - m[2] | `void` | 从视图投影矩阵提取视锥体平面 |
| `glm::mat4 m = glm::transpose(view_projection)` | view_projection: view_projection | `glm::mat4 m =` | 转置矩阵以便按列访问 |
| `m_planes[left] = extract_plane(m[3] + m[0])` | m: m[3] + m[0] | `m_planes[left] =` | 提取6个裁剪平面 |
| `m_planes[right] = extract_plane(m[3] - m[0])` | m: m[3] - m[0] | `m_planes[right] =` | 未提供说明 |
| `m_planes[bottom] = extract_plane(m[3] + m[1])` | m: m[3] + m[1] | `m_planes[bottom] =` | 未提供说明 |
| `m_planes[top] = extract_plane(m[3] - m[1])` | m: m[3] - m[1] | `m_planes[top] =` | 未提供说明 |
| `m_planes[near_plane] = extract_plane(m[3] + m[2])` | m: m[3] + m[2] | `m_planes[near_plane] =` | 未提供说明 |
| `m_planes[far_plane] = extract_plane(m[3] - m[2])` | m: m[3] - m[2] | `m_planes[far_plane] =` | 未提供说明 |
| `bool is_point_inside(const glm::vec3& point) const { for (const auto& plane : m_planes) { if (plane.distance_to_point(point) < 0.0f) { return false; } } return true; }` | f: const glm::vec3& point) const { for (const auto& plane : m_planes) { if (plane.distance_to_point(point) < 0.0 | `bool` | 测试点是否在视锥体内 |
| `bool is_sphere_inside(const glm::vec3& center, float radius) const { for (const auto& plane : m_planes) { if (plane.distance_to_point(center) < -radius) { return false; } } return true; }` | center: const glm::vec3&, radius: float radius) const { for (const auto& plane : m_planes) { if (plane.distance_to_point(center) < - | `bool` | 测试球体是否在视锥体内 |
| `bool is_aabb_inside(const glm::vec3& min, const glm::vec3& max) const { std::array<glm::vec3, 8> corners = { glm::vec3(min.x, min.y, min.z), glm::vec3(min.x, min.y, max.z), glm::vec3(min.x, max.y, min.z), glm::vec3(min.x, max.y, max.z), glm::vec3(max.x, min.y, min.z), glm::vec3(max.x, min.y, max.z), glm::vec3(max.x, max.y, min.z), glm::vec3(max.x, max.y, max.z) }; for (const auto& plane : m_planes) { bool all_outside = true; for (const auto& corner : corners) { if (plane.is_point_in_front(corner)) { all_outside = false; break; } } if (all_outside) { return false; } } return true; }` | min: const glm::vec3&, vec3: const glm::vec3& max) const { std::array<glm::, corners: 8> = { glm::vec3(min.x, y: min., x: min.z), glm::vec3(min., y: min., x: max.z), glm::vec3(min., y: max., x: min.z), glm::vec3(min., y: max., x: max.z), glm::vec3(max., y: min., x: min.z), glm::vec3(max., y: min., x: max.z), glm::vec3(max., y: max., x: min.z), glm::vec3(max., y: max., all_outside: max.z) }; for (const auto& plane : m_planes) { bool all_outside = true; for (const auto& corner : corners) { if (plane.is_point_in_front(corner)) { = false; break; } } if (all_outside | `bool` | 测试轴对齐包围盒是否在视锥体内 |
| `const frustum_plane& get_plane(plane_index index) const { return m_planes[index]; }` | index: plane_index | `const frustum_plane&` | 获取平面 |
| `frustum_plane extract_plane(const glm::vec4& plane_equation) const { float length = glm::length(glm::vec3(plane_equation)); return { glm::vec3(plane_equation) / length, plane_equation.w / length }; }` | length: const glm::vec4& plane_equation) const { float = glm::length(glm::vec3(plane_equation)); return { glm::vec3(plane_equation | `frustum_plane` | 从平面方程提取归一化平面 |
| `float length = glm::length(glm::vec3(plane_equation))` | glm::vec3(plane_equation): glm::vec3(plane_equation) | `float length =` | 未提供说明 |

### `camera_node`

继承关系：`public transform_node`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit camera_node(const std::string& name = "camera_node") : transform_node(name) , m_projection_type(projection_type::perspective) , m_fov(45.0f) , m_aspect_ratio(16.0f / 9.0f) , m_near_plane(0.1f) , m_far_plane(100.0f) , m_orthographic_size(10.0f) , m_view_matrix_dirty(true) , m_projection_matrix_dirty(true)` | name: const std::string& = "camera_node") : transform_node(name) , m_projection_type(projection_type::perspective) , m_fov(45.0f) , m_aspect_ratio(16.0f / 9.0f) , m_near_plane(0.1f) , m_far_plane(100.0f) , m_orthographic_size(10.0f) , m_view_matrix_dirty(true) , m_projection_matrix_dirty(true | `构造` | 构造函数 |
| `static ptr create(const std::string& name = "camera_node")` | name: const std::string& = "camera_node" | `ptr` | 工厂方法 |
| `node->m_aspect_ratio = m_aspect_ratio; node->m_near_plane = m_near_plane; node->m_far_plane = m_far_plane; node->m_orthographic_size = m_orthographic_size; node->set_position(get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data()); return node; } void look_at_target(const glm::vec3& target, const glm::vec3& world_up = glm::vec3(0.0f, 1.0f, 0.0f))` | world_up: get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data()); return node; } void look_at_target(const glm::vec3& target, const glm::vec3& = glm::vec3(0.0f, 1.0f, 0.0f) | `node->m_aspect_ratio = m_aspect_ratio; node->m_near_plane = m_near_plane; node->m_far_plane = m_far_plane; node->m_orthographic_size = m_orthographic_size; node->` | 未提供说明 |
| `~camera_node() override = default` | 无 | `析构` | 虚析构函数 |
| `projection_type get_projection_type() const { return m_projection_type; }` | 无 | `projection_type` | 获取投影类型 |
| `void set_projection_type(projection_type type) { m_projection_type = type; m_projection_matrix_dirty = true; }` | type: projection_type | `void` | 设置投影类型 |
| `float get_fov() const { return m_fov; }` | 无 | `float` | 获取视场角(透视投影,角度) |
| `void set_fov(float fov) { m_fov = fov; m_projection_matrix_dirty = true; }` | fov: float | `void` | 设置视场角(角度) |
| `float get_aspect_ratio() const { return m_aspect_ratio; }` | 无 | `float` | 获取宽高比 |
| `void set_aspect_ratio(float aspect_ratio) { m_aspect_ratio = aspect_ratio; m_projection_matrix_dirty = true; }` | aspect_ratio: float | `void` | 设置宽高比 |
| `float get_near_plane() const { return m_near_plane; }` | 无 | `float` | 获取近平面距离 |
| `void set_near_plane(float near_plane) { m_near_plane = near_plane; m_projection_matrix_dirty = true; }` | near_plane: float | `void` | 设置近平面距离 |
| `float get_far_plane() const { return m_far_plane; }` | 无 | `float` | 获取远平面距离 |
| `void set_far_plane(float far_plane) { m_far_plane = far_plane; m_projection_matrix_dirty = true; }` | far_plane: float | `void` | 设置远平面距离 |
| `float get_orthographic_size() const { return m_orthographic_size; }` | 无 | `float` | 获取正交投影尺寸 |
| `void set_orthographic_size(float size) { m_orthographic_size = size; m_projection_matrix_dirty = true; }` | size: float | `void` | 设置正交投影尺寸 |
| `void set_viewport_size(float width, float height) { m_aspect_ratio = width / height; m_projection_matrix_dirty = true; }` | width: float, height: float | `void` | 根据视口大小自动设置宽高比 |
| `const glm::mat4& get_view_matrix() { update_view_matrix(); return m_view_matrix; }` | ) { update_view_matrix(: ) { update_view_matrix( | `const glm::mat4&` | 获取视图矩阵 |
| `update_view_matrix()` | 无 | `构造` | 未提供说明 |
| `const glm::mat4& get_projection_matrix() { update_projection_matrix(); return m_projection_matrix; }` | ) { update_projection_matrix(: ) { update_projection_matrix( | `const glm::mat4&` | 获取投影矩阵 |
| `update_projection_matrix()` | 无 | `构造` | 未提供说明 |
| `glm::mat4 get_view_projection_matrix() { return get_projection_matrix() * get_view_matrix(); }` | ) { return get_projection_matrix() * get_view_matrix(: ) { return get_projection_matrix() * get_view_matrix( | `glm::mat4` | 获取视图投影矩阵 |
| `return get_projection_matrix() * get_view_matrix()` | ) * get_view_matrix(: ) * get_view_matrix( | `return` | 未提供说明 |
| `glm::mat4 get_inverse_view_matrix() { return glm::inverse(get_view_matrix()); }` | ) { return glm::inverse(get_view_matrix(): ) { return glm::inverse(get_view_matrix() | `glm::mat4` | 获取逆视图矩阵 |
| `return glm::inverse(get_view_matrix())` | get_view_matrix(): get_view_matrix() | `return` | 未提供说明 |
| `glm::mat4 get_inverse_projection_matrix() { return glm::inverse(get_projection_matrix()); }` | ) { return glm::inverse(get_projection_matrix(): ) { return glm::inverse(get_projection_matrix() | `glm::mat4` | 获取逆投影矩阵 |
| `return glm::inverse(get_projection_matrix())` | get_projection_matrix(): get_projection_matrix() | `return` | 未提供说明 |
| `glm::mat4 get_inverse_view_projection_matrix() { return glm::inverse(get_view_projection_matrix()); }` | ) { return glm::inverse(get_view_projection_matrix(): ) { return glm::inverse(get_view_projection_matrix() | `glm::mat4` | 获取逆视图投影矩阵 |
| `return glm::inverse(get_view_projection_matrix())` | get_view_projection_matrix(): get_view_projection_matrix() | `return` | 未提供说明 |
| `const frustum& get_frustum() { update_frustum(); return m_frustum; }` | ) { update_frustum(: ) { update_frustum( | `const frustum&` | 获取视锥体 |
| `update_frustum()` | 无 | `构造` | 未提供说明 |
| `bool is_point_visible(const glm::vec3& point) { return get_frustum().is_point_inside(point); }` | point: const glm::vec3& point) { return get_frustum().is_point_inside( | `bool` | 测试点是否可见 |
| `return get_frustum().is_point_inside(point)` | point: ).is_point_inside( | `return` | 未提供说明 |
| `bool is_sphere_visible(const glm::vec3& center, float radius) { return get_frustum().is_sphere_inside(center, radius); }` | center: const glm::vec3&, center: float radius) { return get_frustum().is_sphere_inside(, radius: radius | `bool` | 测试球体是否可见 |
| `return get_frustum().is_sphere_inside(center, radius)` | center: ).is_sphere_inside(, radius: radius | `return` | 未提供说明 |
| `bool is_aabb_visible(const glm::vec3& min, const glm::vec3& max) { return get_frustum().is_aabb_inside(min, max); }` | min: const glm::vec3&, min: const glm::vec3& max) { return get_frustum().is_aabb_inside(, max: max | `bool` | 测试包围盒是否可见 |
| `return get_frustum().is_aabb_inside(min, max)` | min: ).is_aabb_inside(, max: max | `return` | 未提供说明 |
| `glm::vec3 world_to_screen(const glm::vec3& world_pos) { glm::vec4 clip_pos = get_view_projection_matrix() * glm::vec4(world_pos, 1.0f); if (clip_pos.w == 0.0f) { return glm::vec3(0.0f); } glm::vec3 ndc = glm::vec3(clip_pos) / clip_pos.w; return ndc; }` | clip_pos: const glm::vec3& world_pos) { glm::vec4 = get_view_projection_matrix() * glm::vec4(world_pos, ndc: 1.0f); if (clip_pos.w == 0.0f) { return glm::vec3(0.0f); } glm::vec3 = glm::vec3(clip_pos | `glm::vec3` | 世界坐标转屏幕坐标 |
| `glm::vec4 clip_pos = get_view_projection_matrix() * glm::vec4(world_pos, 1.0f)` | world_pos: ) * glm::vec4(, f: 1.0 | `glm::vec4 clip_pos =` | 未提供说明 |
| `return glm::vec3(0.0f)` | f: 0.0 | `return` | 未提供说明 |
| `glm::vec3 screen_to_world(const glm::vec3& screen_pos) { glm::vec4 ndc = glm::vec4(screen_pos, 1.0f); glm::vec4 world_pos = get_inverse_view_projection_matrix() * ndc; return glm::vec3(world_pos) / world_pos.w; }` | ndc: const glm::vec3& screen_pos) { glm::vec4 = glm::vec4(screen_pos, world_pos: 1.0f); glm::vec4 = get_inverse_view_projection_matrix() * ndc; return glm::vec3(world_pos | `glm::vec3` | 屏幕坐标转世界坐标(需要深度值) |
| `glm::vec4 ndc = glm::vec4(screen_pos, 1.0f)` | screen_pos: screen_pos, f: 1.0 | `glm::vec4 ndc =` | 未提供说明 |
| `std::pair<glm::vec3, glm::vec3> screen_to_ray(const glm::vec2& screen_pos) { glm::vec3 near_point = screen_to_world(glm::vec3(screen_pos, -1.0f)); glm::vec3 far_point = screen_to_world(glm::vec3(screen_pos, 1.0f)); glm::vec3 direction = glm::normalize(far_point - near_point); return {near_point, direction}; }` | direction: const glm::vec2& screen_pos) { glm::vec3 near_point = screen_to_world(glm::vec3(screen_pos, -1.0f)); glm::vec3 far_point = screen_to_world(glm::vec3(screen_pos, 1.0f)); glm::vec3 = glm::normalize(far_point - near_point | `std::pair<glm::vec3, glm::vec3>` | 屏幕坐标转世界射线(用于拾取) |
| `glm::vec3 near_point = screen_to_world(glm::vec3(screen_pos, -1.0f))` | glm::vec3(screen_pos, -1.0f): glm::vec3(screen_pos, -1.0f) | `glm::vec3 near_point =` | 近平面点 |
| `glm::vec3 far_point = screen_to_world(glm::vec3(screen_pos, 1.0f))` | glm::vec3(screen_pos, 1.0f): glm::vec3(screen_pos, 1.0f) | `glm::vec3 far_point =` | 远平面点 |
| `glm::vec3 direction = glm::normalize(far_point - near_point)` | near_point: far_point - | `glm::vec3 direction =` | 射线方向 |
| `void update_world_transform(const glm::mat4& parent_world = glm::mat4(1.0f)) override { transform_node::update_world_transform(parent_world); m_view_matrix_dirty = true; }` | parent_world: const glm::mat4& = glm::mat4(1.0f)) override { transform_node::update_world_transform(parent_world | `void` | 更新世界变换矩阵 |
| `transform_node::update_world_transform(parent_world)` | parent_world: parent_world | `构造` | 未提供说明 |
| `scene_node::ptr clone() const override { auto node = std::make_shared<camera_node>(get_name()); node->m_projection_type = m_projection_type; node->m_fov = m_fov; node->m_aspect_ratio = m_aspect_ratio; node->m_near_plane = m_near_plane; node->m_far_plane = m_far_plane; node->m_orthographic_size = m_orthographic_size; node->set_position(get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data()); return node; }` | m_orthographic_size: ) const override { auto node = std::make_shared<camera_node>(get_name()); node->m_projection_type = m_projection_type; node->m_fov = m_fov; node->m_aspect_ratio = m_aspect_ratio; node->m_near_plane = m_near_plane; node->m_far_plane = m_far_plane; node-> = m_orthographic_size; node->set_position(get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data() | `scene_node::ptr` | 克隆节点 |
| `node->set_position(get_position())` | get_position(): get_position() | `node->` | 未提供说明 |
| `node->set_rotation(get_rotation())` | get_rotation(): get_rotation() | `node->` | 未提供说明 |
| `node->set_scale(get_scale())` | get_scale(): get_scale() | `node->` | 未提供说明 |
| `node->set_visible(is_visible())` | is_visible(): is_visible() | `node->` | 未提供说明 |
| `node->set_user_data(get_user_data())` | get_user_data(): get_user_data() | `node->` | 未提供说明 |
| `void look_at_target(const glm::vec3& target, const glm::vec3& world_up = glm::vec3(0.0f, 1.0f, 0.0f)) { look_at(target, world_up); m_view_matrix_dirty = true; }` | target: const glm::vec3&, world_up: const glm::vec3& = glm::vec3(0.0f, 1.0f, 0.0f)) { look_at(target, world_up: world_up | `void` | 看向目标点 |
| `look_at(target, world_up)` | target: target, world_up: world_up | `构造` | 未提供说明 |
| `void reset_camera() { reset_transform(); m_fov = 45.0f; m_aspect_ratio = 16.0f / 9.0f; m_near_plane = 0.1f; m_far_plane = 100.0f; m_orthographic_size = 10.0f; m_view_matrix_dirty = true; m_projection_matrix_dirty = true; }` | ) { reset_transform(: ) { reset_transform( | `void` | 重置相机参数 |
| `reset_transform()` | 无 | `构造` | 未提供说明 |
| `void update_view_matrix() { if (m_view_matrix_dirty) { m_view_matrix = glm::inverse(get_world_transform()); m_view_matrix_dirty = false; } }` | m_view_matrix: ) { if (m_view_matrix_dirty) { = glm::inverse(get_world_transform() | `void` | 更新视图矩阵 |
| `m_view_matrix = glm::inverse(get_world_transform())` | get_world_transform(): get_world_transform() | `m_view_matrix =` | 视图矩阵是相机世界变换矩阵的逆矩阵 |
| `void update_projection_matrix() { if (m_projection_matrix_dirty) { if (m_projection_type == projection_type::perspective) { m_projection_matrix = glm::perspective( glm::radians(m_fov), m_aspect_ratio, m_near_plane, m_far_plane ); } else { float half_height = m_orthographic_size * 0.5f; float half_width = half_height * m_aspect_ratio; m_projection_matrix = glm::ortho( -half_width, half_width, -half_height, half_height, m_near_plane, m_far_plane ); } m_projection_matrix_dirty = false; } }` | m_projection_matrix: ) { if (m_projection_matrix_dirty) { if (m_projection_type == projection_type::perspective) { = glm::perspective( glm::radians(m_fov), m_aspect_ratio: m_aspect_ratio, m_near_plane: m_near_plane, m_projection_matrix: m_far_plane ); } else { float half_height = m_orthographic_size * 0.5f; float half_width = half_height * m_aspect_ratio; = glm::ortho( -half_width, half_width: half_width, half_height: -, half_height: half_height, m_near_plane: m_near_plane, m_far_plane: m_far_plane | `void` | 更新投影矩阵 |
| `m_projection_matrix = glm::perspective( glm::radians(m_fov), m_aspect_ratio, m_near_plane, m_far_plane )` | glm::radians(m_fov): glm::radians(m_fov), m_aspect_ratio: m_aspect_ratio, m_near_plane: m_near_plane, m_far_plane: m_far_plane | `m_projection_matrix =` | 未提供说明 |
| `m_projection_matrix = glm::ortho( -half_width, half_width, -half_height, half_height, m_near_plane, m_far_plane )` | half_width: -, half_width: half_width, half_height: -, half_height: half_height, m_near_plane: m_near_plane, m_far_plane: m_far_plane | `m_projection_matrix =` | 未提供说明 |
| `void update_frustum() { m_frustum.extract_from_matrix(get_view_projection_matrix()); }` | ) { m_frustum.extract_from_matrix(get_view_projection_matrix(): ) { m_frustum.extract_from_matrix(get_view_projection_matrix() | `void` | 更新视锥体 |
| `m_frustum.extract_from_matrix(get_view_projection_matrix())` | get_view_projection_matrix(): get_view_projection_matrix() | `m_frustum.` | 未提供说明 |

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

