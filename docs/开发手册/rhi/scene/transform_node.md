# transform_node

> 模块文件：`include/rhi/scene/transform_node.h`（声明） / 无独立 `.cpp`
> 职责：定义 transform_node 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/scene/transform_node.h` 的职责是：定义 transform_node 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `transform_node` | 提供位置、旋转、缩放的管理,自动计算变换矩阵 | 具体后端或调用方按接口使用 |

设计要点：

- `transform_node`：提供位置、旋转、缩放的管理,自动计算变换矩阵

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/scene/transform_node.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `scene_node.h` | 由源码声明引入 |
| `#include` | `glm/gtc/matrix_transform.hpp` | 由源码声明引入 |
| `#include` | `glm/gtx/quaternion.hpp` | 由源码声明引入 |
| `#include` | `glm/gtx/matrix_decompose.hpp` | 由源码声明引入 |
| `#include` | `cmath` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class transform_node`

提供位置、旋转、缩放的管理,自动计算变换矩阵

无公开字段。

## 4. API 参考

### `transform_node`

继承关系：`public scene_node`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit transform_node(const std::string& name = "transform_node") : scene_node(name, node_type::transform) , m_position(0.0f) , m_rotation(1.0f, 0.0f, 0.0f, 0.0f) , m_scale(1.0f) , m_transform_dirty(true)` | name: const std::string& = "transform_node") : scene_node(name, f: node_type::transform) , m_position(0.0f) , m_rotation(1.0, f: 0.0, f: 0.0, true: 0.0f) , m_scale(1.0f) , m_transform_dirty( | `构造` | 构造函数 |
| `~transform_node() override = default; const glm::vec3& get_position() const` | 无 | `析构` | 构造函数 |
| `node->m_scale = m_scale; node->m_transform_dirty = true; node->set_visible(is_visible()); node->set_user_data(get_user_data()); return node; } void look_at(const glm::vec3& target, const glm::vec3& world_up = glm::vec3(0.0f, 1.0f, 0.0f))` | world_up: is_visible()); node->set_user_data(get_user_data()); return node; } void look_at(const glm::vec3& target, const glm::vec3& = glm::vec3(0.0f, f: 1.0, 0.0f): 0.0f) | `node->m_scale = m_scale; node->m_transform_dirty = true; node->` | 未提供说明 |
| `const glm::vec3& get_position() const { return m_position; }` | 无 | `const glm::vec3&` | 获取本地位置 |
| `void set_position(const glm::vec3& position) { m_position = position; m_transform_dirty = true; mark_dirty(); }` | m_transform_dirty: const glm::vec3& position) { m_position = position; = true; mark_dirty( | `void` | 设置本地位置 |
| `mark_dirty()` | 无 | `构造` | 未提供说明 |
| `void set_position(float x, float y, float z) { set_position(glm::vec3(x, y, z)); }` | x: float, y: float, float z) { set_position(glm::vec3(x, y, z): float z) { set_position(glm::vec3(x, y, z) | `void` | 设置本地位置(分量形式) |
| `set_position(glm::vec3(x, y, z))` | glm::vec3(x, y, z): glm::vec3(x, y, z) | `构造` | 未提供说明 |
| `void translate(const glm::vec3& delta) { m_position += delta; m_transform_dirty = true; mark_dirty(); }` | m_transform_dirty: const glm::vec3& delta) { m_position += delta; = true; mark_dirty( | `void` | 移动(相对位移) |
| `void translate_local(const glm::vec3& delta) { m_position += m_rotation * delta; m_transform_dirty = true; mark_dirty(); }` | m_transform_dirty: const glm::vec3& delta) { m_position += m_rotation * delta; = true; mark_dirty( | `void` | 沿本地轴移动 |
| `glm::vec3 get_world_position() const { return glm::vec3(get_world_transform()[3]); }` | ) const { return glm::vec3(get_world_transform()[3]: ) const { return glm::vec3(get_world_transform()[3] | `glm::vec3` | 获取世界位置 |
| `return glm::vec3(get_world_transform()[3])` | get_world_transform()[3]: get_world_transform()[3] | `return` | 未提供说明 |
| `const glm::quat& get_rotation() const { return m_rotation; }` | 无 | `const glm::quat&` | 获取本地旋转(四元数) |
| `void set_rotation(const glm::quat& rotation) { m_rotation = glm::normalize(rotation); m_transform_dirty = true; mark_dirty(); }` | m_transform_dirty: const glm::quat& rotation) { m_rotation = glm::normalize(rotation); = true; mark_dirty( | `void` | 设置本地旋转(四元数) |
| `m_rotation = glm::normalize(rotation)` | rotation: rotation | `m_rotation =` | 未提供说明 |
| `void set_rotation_euler(const glm::vec3& euler_angles) { m_rotation = glm::normalize(glm::quat(glm::vec3(euler_angles.x, -euler_angles.y, euler_angles.z))); m_transform_dirty = true; mark_dirty(); }` | m_transform_dirty: const glm::vec3& euler_angles) { m_rotation = glm::normalize(glm::quat(glm::vec3(euler_angles.x, -euler_angles.y, euler_angles.z))); = true; mark_dirty( | `void` | 设置本地旋转(欧拉角,弧度) 游戏惯例：正偏航(Y)=向右转，正俯仰(X)=向上看，正翻滚(Z)=向右倾 |
| `m_rotation = glm::normalize(glm::quat(glm::vec3(euler_angles.x, -euler_angles.y, euler_angles.z)))` | glm::quat(glm::vec3(euler_angles.x, -euler_angles.y, euler_angles.z)): glm::quat(glm::vec3(euler_angles.x, -euler_angles.y, euler_angles.z)) | `m_rotation =` | 取反偏航分量以匹配游戏惯例（正偏航=顺时针俯视Y轴=向右转） |
| `void set_rotation_euler_degrees(const glm::vec3& degrees) { set_rotation_euler(glm::radians(degrees)); }` | const glm::vec3& degrees) { set_rotation_euler(glm::radians(degrees): const glm::vec3& degrees) { set_rotation_euler(glm::radians(degrees) | `void` | 设置本地旋转(欧拉角,角度) |
| `set_rotation_euler(glm::radians(degrees))` | glm::radians(degrees): glm::radians(degrees) | `构造` | 未提供说明 |
| `void set_rotation_axis_angle(const glm::vec3& axis, float angle) { m_rotation = glm::angleAxis(angle, glm::normalize(axis)); m_transform_dirty = true; mark_dirty(); }` | axis: const glm::vec3&, m_rotation: float angle) { = glm::angleAxis(angle, m_transform_dirty: glm::normalize(axis)); = true; mark_dirty( | `void` | 设置本地旋转(轴角) |
| `m_rotation = glm::angleAxis(angle, glm::normalize(axis))` | angle: angle, glm::normalize(axis): glm::normalize(axis) | `m_rotation =` | 未提供说明 |
| `void rotate(const glm::quat& delta_rotation) { m_rotation = glm::normalize(delta_rotation * m_rotation); m_transform_dirty = true; mark_dirty(); }` | m_transform_dirty: const glm::quat& delta_rotation) { m_rotation = glm::normalize(delta_rotation * m_rotation); = true; mark_dirty( | `void` | 旋转(相对旋转) |
| `m_rotation = glm::normalize(delta_rotation * m_rotation)` | m_rotation: delta_rotation * | `m_rotation =` | 未提供说明 |
| `void rotate_axis_angle(const glm::vec3& axis, float angle) { rotate(glm::angleAxis(angle, glm::normalize(axis))); }` | axis: const glm::vec3&, float angle) { rotate(glm::angleAxis(angle, glm::normalize(axis)): float angle) { rotate(glm::angleAxis(angle, glm::normalize(axis)) | `void` | 绕轴旋转(弧度) |
| `rotate(glm::angleAxis(angle, glm::normalize(axis)))` | glm::angleAxis(angle, glm::normalize(axis)): glm::angleAxis(angle, glm::normalize(axis)) | `构造` | 未提供说明 |
| `void rotate_axis_angle_degrees(const glm::vec3& axis, float degrees) { rotate_axis_angle(axis, glm::radians(degrees)); }` | axis: const glm::vec3&, axis: float degrees) { rotate_axis_angle(, glm::radians(degrees): glm::radians(degrees) | `void` | 绕轴旋转(角度) |
| `rotate_axis_angle(axis, glm::radians(degrees))` | axis: axis, glm::radians(degrees): glm::radians(degrees) | `构造` | 未提供说明 |
| `void rotate_local(const glm::vec3& axis, float angle) { glm::quat local_rotation = glm::angleAxis(angle, glm::normalize(axis)); m_rotation = glm::normalize(m_rotation * local_rotation); m_transform_dirty = true; mark_dirty(); }` | axis: const glm::vec3&, local_rotation: float angle) { glm::quat = glm::angleAxis(angle, m_transform_dirty: glm::normalize(axis)); m_rotation = glm::normalize(m_rotation * local_rotation); = true; mark_dirty( | `void` | 绕本地轴旋转 |
| `m_rotation = glm::normalize(m_rotation * local_rotation)` | local_rotation: m_rotation * | `m_rotation =` | 未提供说明 |
| `glm::vec3 get_euler_angles() const { auto euler = glm::eulerAngles(m_rotation); euler.y = -euler.y; return euler; }` | euler: ) const { auto = glm::eulerAngles(m_rotation | `glm::vec3` | 获取欧拉角(弧度) 返回值遵循游戏惯例：正偏航=向右转 |
| `auto euler = glm::eulerAngles(m_rotation)` | m_rotation: m_rotation | `auto euler =` | 未提供说明 |
| `glm::vec3 get_euler_angles_degrees() const { return glm::degrees(get_euler_angles()); }` | ) const { return glm::degrees(get_euler_angles(): ) const { return glm::degrees(get_euler_angles() | `glm::vec3` | 获取欧拉角(角度) |
| `return glm::degrees(get_euler_angles())` | get_euler_angles(): get_euler_angles() | `return` | 未提供说明 |
| `glm::quat get_world_rotation() const { glm::mat4 world = get_world_transform(); glm::vec3 scale; glm::quat rotation; glm::vec3 translation; glm::vec3 skew; glm::vec4 perspective; glm::decompose(world, scale, rotation, translation, skew, perspective); return rotation; }` | world: ) const { glm::mat4 = get_world_transform(); glm::vec3 scale; glm::quat rotation; glm::vec3 translation; glm::vec3 skew; glm::vec4 perspective; glm::decompose(world, scale: scale, rotation: rotation, translation: translation, skew: skew, perspective: perspective | `glm::quat` | 获取世界旋转 |
| `glm::mat4 world = get_world_transform()` | 无 | `glm::mat4 world =` | 从世界矩阵提取旋转 |
| `glm::decompose(world, scale, rotation, translation, skew, perspective)` | world: world, scale: scale, rotation: rotation, translation: translation, skew: skew, perspective: perspective | `构造` | 未提供说明 |
| `const glm::vec3& get_scale() const { return m_scale; }` | 无 | `const glm::vec3&` | 获取本地缩放 |
| `void set_scale(const glm::vec3& scale) { m_scale = scale; m_transform_dirty = true; mark_dirty(); }` | m_transform_dirty: const glm::vec3& scale) { m_scale = scale; = true; mark_dirty( | `void` | 设置本地缩放 |
| `void set_scale_uniform(float scale) { set_scale(glm::vec3(scale)); }` | float scale) { set_scale(glm::vec3(scale): float scale) { set_scale(glm::vec3(scale) | `void` | 设置统一缩放 |
| `set_scale(glm::vec3(scale))` | glm::vec3(scale): glm::vec3(scale) | `构造` | 未提供说明 |
| `void scale_by(const glm::vec3& delta) { m_scale *= delta; m_transform_dirty = true; mark_dirty(); }` | m_transform_dirty: const glm::vec3& delta) { m_scale *= delta; = true; mark_dirty( | `void` | 缩放(相对缩放) |
| `glm::vec3 get_world_scale() const { glm::mat4 world = get_world_transform(); glm::vec3 scale; glm::quat rotation; glm::vec3 translation; glm::vec3 skew; glm::vec4 perspective; glm::decompose(world, scale, rotation, translation, skew, perspective); return scale; }` | world: ) const { glm::mat4 = get_world_transform(); glm::vec3 scale; glm::quat rotation; glm::vec3 translation; glm::vec3 skew; glm::vec4 perspective; glm::decompose(world, scale: scale, rotation: rotation, translation: translation, skew: skew, perspective: perspective | `glm::vec3` | 获取世界缩放 |
| `glm::vec3 get_forward() const { return glm::normalize(m_rotation * glm::vec3(0.0f, 0.0f, -1.0f)); }` | ) const { return glm::normalize(m_rotation * glm::vec3(0.0f, 0.0f, -1.0f): ) const { return glm::normalize(m_rotation * glm::vec3(0.0f, 0.0f, -1.0f) | `glm::vec3` | 获取前方向(本地坐标系-Z轴) |
| `return glm::normalize(m_rotation * glm::vec3(0.0f, 0.0f, -1.0f))` | m_rotation * glm::vec3(0.0f, 0.0f, -1.0f): m_rotation * glm::vec3(0.0f, 0.0f, -1.0f) | `return` | 未提供说明 |
| `glm::vec3 get_up() const { return glm::normalize(m_rotation * glm::vec3(0.0f, 1.0f, 0.0f)); }` | ) const { return glm::normalize(m_rotation * glm::vec3(0.0f, 1.0f, 0.0f): ) const { return glm::normalize(m_rotation * glm::vec3(0.0f, 1.0f, 0.0f) | `glm::vec3` | 获取上方向(本地坐标系Y轴) |
| `return glm::normalize(m_rotation * glm::vec3(0.0f, 1.0f, 0.0f))` | m_rotation * glm::vec3(0.0f, 1.0f, 0.0f): m_rotation * glm::vec3(0.0f, 1.0f, 0.0f) | `return` | 未提供说明 |
| `glm::vec3 get_right() const { return glm::normalize(m_rotation * glm::vec3(1.0f, 0.0f, 0.0f)); }` | ) const { return glm::normalize(m_rotation * glm::vec3(1.0f, 0.0f, 0.0f): ) const { return glm::normalize(m_rotation * glm::vec3(1.0f, 0.0f, 0.0f) | `glm::vec3` | 获取右方向(本地坐标系X轴) |
| `return glm::normalize(m_rotation * glm::vec3(1.0f, 0.0f, 0.0f))` | m_rotation * glm::vec3(1.0f, 0.0f, 0.0f): m_rotation * glm::vec3(1.0f, 0.0f, 0.0f) | `return` | 未提供说明 |
| `glm::vec3 get_world_forward() const { glm::quat world_rotation = get_world_rotation(); return glm::normalize(world_rotation * glm::vec3(0.0f, 0.0f, -1.0f)); }` | world_rotation: ) const { glm::quat = get_world_rotation(); return glm::normalize(world_rotation * glm::vec3(0.0f, 0.0f, -1.0f) | `glm::vec3` | 获取世界前方向 |
| `glm::quat world_rotation = get_world_rotation()` | 无 | `glm::quat world_rotation =` | 未提供说明 |
| `return glm::normalize(world_rotation * glm::vec3(0.0f, 0.0f, -1.0f))` | world_rotation * glm::vec3(0.0f, 0.0f, -1.0f): world_rotation * glm::vec3(0.0f, 0.0f, -1.0f) | `return` | 未提供说明 |
| `glm::vec3 get_world_up() const { glm::quat world_rotation = get_world_rotation(); return glm::normalize(world_rotation * glm::vec3(0.0f, 1.0f, 0.0f)); }` | world_rotation: ) const { glm::quat = get_world_rotation(); return glm::normalize(world_rotation * glm::vec3(0.0f, 1.0f, 0.0f) | `glm::vec3` | 获取世界上方向 |
| `return glm::normalize(world_rotation * glm::vec3(0.0f, 1.0f, 0.0f))` | world_rotation * glm::vec3(0.0f, 1.0f, 0.0f): world_rotation * glm::vec3(0.0f, 1.0f, 0.0f) | `return` | 未提供说明 |
| `glm::vec3 get_world_right() const { glm::quat world_rotation = get_world_rotation(); return glm::normalize(world_rotation * glm::vec3(1.0f, 0.0f, 0.0f)); }` | world_rotation: ) const { glm::quat = get_world_rotation(); return glm::normalize(world_rotation * glm::vec3(1.0f, 0.0f, 0.0f) | `glm::vec3` | 获取世界右方向 |
| `return glm::normalize(world_rotation * glm::vec3(1.0f, 0.0f, 0.0f))` | world_rotation * glm::vec3(1.0f, 0.0f, 0.0f): world_rotation * glm::vec3(1.0f, 0.0f, 0.0f) | `return` | 未提供说明 |
| `void update_transform() { if (m_transform_dirty) { glm::mat4 translation_matrix = glm::translate(glm::mat4(1.0f), m_position); glm::mat4 rotation_matrix = glm::toMat4(m_rotation); glm::mat4 scale_matrix = glm::scale(glm::mat4(1.0f), m_scale); set_local_transform(translation_matrix * rotation_matrix * scale_matrix); m_transform_dirty = false; } }` | translation_matrix: ) { if (m_transform_dirty) { glm::mat4 = glm::translate(glm::mat4(1.0f), scale_matrix: m_position); glm::mat4 rotation_matrix = glm::toMat4(m_rotation); glm::mat4 = glm::scale(glm::mat4(1.0f), scale_matrix: m_scale); set_local_transform(translation_matrix * rotation_matrix * | `void` | 更新变换矩阵 |
| `glm::mat4 translation_matrix = glm::translate(glm::mat4(1.0f), m_position)` | glm::mat4(1.0f): glm::mat4(1.0f), m_position: m_position | `glm::mat4 translation_matrix =` | TRS矩阵: 先缩放,再旋转,最后平移 |
| `glm::mat4 rotation_matrix = glm::toMat4(m_rotation)` | m_rotation: m_rotation | `glm::mat4 rotation_matrix =` | 未提供说明 |
| `glm::mat4 scale_matrix = glm::scale(glm::mat4(1.0f), m_scale)` | glm::mat4(1.0f): glm::mat4(1.0f), m_scale: m_scale | `glm::mat4 scale_matrix =` | 未提供说明 |
| `set_local_transform(translation_matrix * rotation_matrix * scale_matrix)` | scale_matrix: translation_matrix * rotation_matrix * | `构造` | 未提供说明 |
| `void decompose_from_matrix(const glm::mat4& matrix) { glm::vec3 skew; glm::vec4 perspective; glm::decompose(matrix, m_scale, m_rotation, m_position, skew, perspective); m_rotation = glm::normalize(m_rotation); m_transform_dirty = true; mark_dirty(); }` | matrix: const glm::mat4& matrix) { glm::vec3 skew; glm::vec4 perspective; glm::decompose(, m_scale: m_scale, m_rotation: m_rotation, m_position: m_position, skew: skew, m_transform_dirty: perspective); m_rotation = glm::normalize(m_rotation); = true; mark_dirty( | `void` | 从变换矩阵分解TRS |
| `glm::decompose(matrix, m_scale, m_rotation, m_position, skew, perspective)` | matrix: matrix, m_scale: m_scale, m_rotation: m_rotation, m_position: m_position, skew: skew, perspective: perspective | `构造` | 未提供说明 |
| `m_rotation = glm::normalize(m_rotation)` | m_rotation: m_rotation | `m_rotation =` | 未提供说明 |
| `void update_world_transform(const glm::mat4& parent_world = glm::mat4(1.0f)) override { update_transform(); scene_node::update_world_transform(parent_world); }` | parent_world: const glm::mat4& = glm::mat4(1.0f)) override { update_transform(); scene_node::update_world_transform(parent_world | `void` | 更新世界变换矩阵 |
| `update_transform()` | 无 | `构造` | 未提供说明 |
| `scene_node::update_world_transform(parent_world)` | parent_world: parent_world | `构造` | 未提供说明 |
| `scene_node::ptr clone() const override { auto node = std::make_shared<transform_node>(get_name()); node->m_position = m_position; node->m_rotation = m_rotation; node->m_scale = m_scale; node->m_transform_dirty = true; node->set_visible(is_visible()); node->set_user_data(get_user_data()); return node; }` | m_transform_dirty: ) const override { auto node = std::make_shared<transform_node>(get_name()); node->m_position = m_position; node->m_rotation = m_rotation; node->m_scale = m_scale; node-> = true; node->set_visible(is_visible()); node->set_user_data(get_user_data() | `scene_node::ptr` | 克隆节点 |
| `node->set_visible(is_visible())` | is_visible(): is_visible() | `node->` | 未提供说明 |
| `node->set_user_data(get_user_data())` | get_user_data(): get_user_data() | `node->` | 未提供说明 |
| `void look_at(const glm::vec3& target, const glm::vec3& world_up = glm::vec3(0.0f, 1.0f, 0.0f)) { glm::vec3 direction = glm::normalize(target - m_position); m_rotation = glm::quatLookAt(direction, world_up); m_transform_dirty = true; mark_dirty(); }` | target: const glm::vec3&, m_rotation: const glm::vec3& world_up = glm::vec3(0.0f, 1.0f, 0.0f)) { glm::vec3 direction = glm::normalize(target - m_position); = glm::quatLookAt(direction, m_transform_dirty: world_up); = true; mark_dirty( | `void` | 看向目标点 |
| `glm::vec3 direction = glm::normalize(target - m_position)` | m_position: target - | `glm::vec3 direction =` | 未提供说明 |
| `m_rotation = glm::quatLookAt(direction, world_up)` | direction: direction, world_up: world_up | `m_rotation =` | 未提供说明 |
| `void reset_transform() { m_position = glm::vec3(0.0f); m_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f); m_scale = glm::vec3(1.0f); m_transform_dirty = true; mark_dirty(); }` | m_rotation: ) { m_position = glm::vec3(0.0f); = glm::quat(1.0f, f: 0.0, f: 0.0, m_transform_dirty: 0.0f); m_scale = glm::vec3(1.0f); = true; mark_dirty( | `void` | 重置变换 |
| `m_position = glm::vec3(0.0f)` | f: 0.0 | `m_position =` | 未提供说明 |
| `m_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f)` | f: 1.0, f: 0.0, f: 0.0, f: 0.0 | `m_rotation =` | 未提供说明 |
| `m_scale = glm::vec3(1.0f)` | f: 1.0 | `m_scale =` | 未提供说明 |
| `void interpolate(const transform_node& from, const transform_node& to, float t) { m_position = glm::mix(from.m_position, to.m_position, t); m_rotation = glm::slerp(from.m_rotation, to.m_rotation, t); m_scale = glm::mix(from.m_scale, to.m_scale, t); m_transform_dirty = true; mark_dirty(); }` | from: const transform_node&, to: const transform_node&, m_position: float t) { = glm::mix(from.m_position, m_position: to., m_rotation: t); = glm::slerp(from.m_rotation, m_rotation: to., m_scale: t); = glm::mix(from.m_scale, m_scale: to., m_transform_dirty: t); = true; mark_dirty( | `void` | 插值变换(用于动画) |
| `m_position = glm::mix(from.m_position, to.m_position, t)` | m_position: from., m_position: to., t: t | `m_position =` | 未提供说明 |
| `m_rotation = glm::slerp(from.m_rotation, to.m_rotation, t)` | m_rotation: from., m_rotation: to., t: t | `m_rotation =` | 未提供说明 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

