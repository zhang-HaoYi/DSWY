# light_node

> 模块文件：`include/rhi/scene/light_node.h`（声明） / 无独立 `.cpp`
> 职责：定义 shadow_config、light_node、light_contribution、directional_light_node、point_light_node 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/scene/light_node.h` 的职责是：定义 shadow_config、light_node、light_contribution、directional_light_node、point_light_node 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `shadow_config` | 灯光阴影配置 | 具体后端或调用方按接口使用 |
| `light_node` | 灯光节点基类 | 具体后端或调用方按接口使用 |
| `light_contribution` | 计算光照贡献(简化版,用于前向渲染) | 具体后端或调用方按接口使用 |
| `directional_light_node` | 平行光节点(便捷创建) | 具体后端或调用方按接口使用 |
| `point_light_node` | 点光源节点(便捷创建) | 具体后端或调用方按接口使用 |
| `spot_light_node` | 聚光灯节点(便捷创建) | 具体后端或调用方按接口使用 |

设计要点：

- `shadow_config`：灯光阴影配置
- `light_node`：灯光节点基类
- `light_contribution`：计算光照贡献(简化版,用于前向渲染)
- `directional_light_node`：平行光节点(便捷创建)

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/scene/light_node.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `transform_node.h` | 由源码声明引入 |
| `#include` | `glm/gtc/matrix_transform.hpp` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `light_type`

灯光类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `directional` | `0` | 平行光(太阳光) |
| `point` | `1` | 点光源(灯泡) |
| `spot` | `2` | 聚光灯(手电筒) |

### `struct shadow_config`

灯光阴影配置

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `enabled` | `bool` | `false` | 是否启用阴影 |
| `resolution` | `int` | `1024` | 阴影贴图分辨率 |
| `bias` | `float` | `0.005f` | 阴影偏移(避免阴影瑕疵) |
| `normal_bias` | `float` | `0.0f` | 法线偏移 |
| `cascade_count` | `int` | `1` | 级联阴影数量(仅平行光) |
| `split_factor` | `float` | `0.5f` | 级联分割因子 |

### `class light_node`

灯光节点基类

无公开字段。

### `struct light_contribution`

计算光照贡献(简化版,用于前向渲染)

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `direction` | `glm::vec3` | `见定义` | 光线方向(指向光源) |
| `color` | `glm::vec3` | `见定义` | 光照颜色 |
| `attenuation` | `float` | `见定义` | 衰减因子 |
| `spot_factor` | `float` | `见定义` | 聚光灯因子 |

### `class directional_light_node`

平行光节点(便捷创建)

无公开字段。

### `class point_light_node`

点光源节点(便捷创建)

无公开字段。

### `class spot_light_node`

聚光灯节点(便捷创建)

无公开字段。

## 4. API 参考

### `light_node`

继承关系：`public transform_node`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit light_node(const std::string& name = "light_node", light_type type = light_type::directional) : transform_node(name) , m_light_type(type) , m_color(1.0f) , m_intensity(1.0f) , m_range(10.0f) , m_inner_cone_angle(15.0f) , m_outer_cone_angle(30.0f) , m_cast_shadow(false) , m_shadow_config` | name: const std::string& = "light_node", type: light_type = light_type::directional) : transform_node(name) , m_light_type(type) , m_color(1.0f) , m_intensity(1.0f) , m_range(10.0f) , m_inner_cone_angle(15.0f) , m_outer_cone_angle(30.0f) , m_cast_shadow(false | `构造` | 构造函数 |
| `void set_inner_cone_angle(float angle)` | angle: float | `void` | 设置内锥角(角度) |
| `node->m_range = m_range; node->m_inner_cone_angle = m_inner_cone_angle; node->m_outer_cone_angle = m_outer_cone_angle; node->m_cast_shadow = m_cast_shadow; node->m_shadow_config = m_shadow_config; node->set_position(get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data()); return node; } light_type m_light_type; glm::vec3 m_color; float m_intensity; float m_range; float m_inner_cone_angle; float m_outer_cone_angle; bool m_cast_shadow; shadow_config m_shadow_config;` | get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data(): get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data() | `node->m_range = m_range; node->m_inner_cone_angle = m_inner_cone_angle; node->m_outer_cone_angle = m_outer_cone_angle; node->m_cast_shadow = m_cast_shadow; node->m_shadow_config = m_shadow_config; node->` | 未提供说明 |
| `~light_node() override = default` | 无 | `析构` | 虚析构函数 |
| `light_type get_light_type() const { return m_light_type; }` | 无 | `light_type` | 获取灯光类型 |
| `void set_light_type(light_type type) { m_light_type = type; }` | type: light_type | `void` | 设置灯光类型 |
| `const glm::vec3& get_color() const { return m_color; }` | 无 | `const glm::vec3&` | 获取灯光颜色 |
| `void set_color(const glm::vec3& color) { m_color = color; }` | color: const glm::vec3& | `void` | 设置灯光颜色 |
| `void set_color_rgb(uint8_t r, uint8_t g, uint8_t b) { m_color = glm::vec3(r, g, b) / 255.0f; }` | r: uint8_t, g: uint8_t, m_color: uint8_t b) { = glm::vec3(r, g: g, b: b | `void` | 设置灯光颜色(RGB 0-255) |
| `float get_intensity() const { return m_intensity; }` | 无 | `float` | 获取灯光强度 |
| `void set_intensity(float intensity) { m_intensity = intensity; }` | intensity: float | `void` | 设置灯光强度 |
| `glm::vec3 get_effective_intensity() const { return m_color * m_intensity; }` | 无 | `glm::vec3` | 获取有效强度(颜色 * 强度) |
| `float get_range() const { return m_range; }` | 无 | `float` | 获取光照范围 |
| `void set_range(float range) { m_range = range; }` | range: float | `void` | 设置光照范围 |
| `float calculate_attenuation(float distance) const { if (m_light_type != light_type::point && m_light_type != light_type::spot) { return 1.0f; } float attenuation = 1.0f / (1.0f + 0.09f * distance + 0.032f * distance * distance); if (distance >= m_range) { attenuation = 0.0f; } return attenuation; }` | float distance) const { if (m_light_type != light_type::point && m_light_type != light_type::spot) { return 1.0f; } float attenuation = 1.0f / (1.0f + 0.09f * distance + 0.032f * distance * distance); if (distance >: float distance) const { if (m_light_type != light_type::point && m_light_type != light_type::spot) { return 1.0f; } float attenuation = 1.0f / (1.0f + 0.09f * distance + 0.032f * distance * distance); if (distance > = m_range | `float` | 计算衰减因子 |
| `float get_inner_cone_angle() const { return m_inner_cone_angle; }` | 无 | `float` | 获取内锥角(角度) |
| `float get_outer_cone_angle() const { return m_outer_cone_angle; }` | 无 | `float` | 获取外锥角(角度) |
| `void set_outer_cone_angle(float angle) { m_outer_cone_angle = angle; }` | angle: float | `void` | 设置外锥角(角度) |
| `float calculate_spot_attenuation(const glm::vec3& light_to_point) const { if (m_light_type != light_type::spot) { return 1.0f; } glm::vec3 light_dir = get_forward(); glm::vec3 to_point = glm::normalize(light_to_point); float cos_angle = glm::dot(light_dir, -to_point); float cos_inner = glm::cos(glm::radians(m_inner_cone_angle)); float cos_outer = glm::cos(glm::radians(m_outer_cone_angle)); if (cos_angle < cos_outer) { return 0.0f; } else if (cos_angle > cos_inner) { return 1.0f; } else { return (cos_angle - cos_outer) / (cos_inner - cos_outer); } }` | cos_angle: const glm::vec3& light_to_point) const { if (m_light_type != light_type::spot) { return 1.0f; } glm::vec3 light_dir = get_forward(); glm::vec3 to_point = glm::normalize(light_to_point); float = glm::dot(light_dir, cos_outer: -to_point); float cos_inner = glm::cos(glm::radians(m_inner_cone_angle)); float = glm::cos(glm::radians(m_outer_cone_angle)); if (cos_angle < cos_outer) { return 0.0f; } else if (cos_angle > cos_inner) { return 1.0f; } else { return (cos_angle - cos_outer) / (cos_inner - cos_outer | `float` | 计算聚光灯衰减 |
| `glm::vec3 light_dir = get_forward()` | 无 | `glm::vec3 light_dir =` | 计算光线方向与聚光灯方向的夹角 |
| `glm::vec3 to_point = glm::normalize(light_to_point)` | light_to_point: light_to_point | `glm::vec3 to_point =` | 未提供说明 |
| `float cos_angle = glm::dot(light_dir, -to_point)` | light_dir: light_dir, to_point: - | `float cos_angle =` | 未提供说明 |
| `float cos_inner = glm::cos(glm::radians(m_inner_cone_angle))` | glm::radians(m_inner_cone_angle): glm::radians(m_inner_cone_angle) | `float cos_inner =` | 转换角度到余弦值 |
| `float cos_outer = glm::cos(glm::radians(m_outer_cone_angle))` | glm::radians(m_outer_cone_angle): glm::radians(m_outer_cone_angle) | `float cos_outer =` | 未提供说明 |
| `bool is_cast_shadow() const { return m_cast_shadow; }` | 无 | `bool` | 是否投射阴影 |
| `void set_cast_shadow(bool cast) { m_cast_shadow = cast; }` | cast: bool | `void` | 设置是否投射阴影 |
| `const shadow_config& get_shadow_config() const { return m_shadow_config; }` | 无 | `const shadow_config&` | 获取阴影配置 |
| `void set_shadow_config(const shadow_config& config) { m_shadow_config = config; m_cast_shadow = config.enabled; }` | config: const shadow_config& | `void` | 设置阴影配置 |
| `light_contribution calculate_contribution(const glm::vec3& world_position) const { light_contribution result; switch (m_light_type) { case light_type::directional: { result.direction = glm::normalize(-get_world_forward()); result.color = get_effective_intensity(); result.attenuation = 1.0f; result.spot_factor = 1.0f; break; } case light_type::point: { glm::vec3 light_to_point = world_position - get_world_position(); float distance = glm::length(light_to_point); result.direction = glm::normalize(-light_to_point); result.color = get_effective_intensity(); result.attenuation = calculate_attenuation(distance); result.spot_factor = 1.0f; break; } case light_type::spot: { glm::vec3 light_to_point = world_position - get_world_position(); float distance = glm::length(light_to_point); result.direction = glm::normalize(-light_to_point); result.color = get_effective_intensity(); result.attenuation = calculate_attenuation(distance); result.spot_factor = calculate_spot_attenuation(light_to_point); break; } } return result; }` | spot_factor: const glm::vec3& world_position) const { light_contribution result; switch (m_light_type) { case light_type::directional: { result.direction = glm::normalize(-get_world_forward()); result.color = get_effective_intensity(); result.attenuation = 1.0f; result.spot_factor = 1.0f; break; } case light_type::point: { glm::vec3 light_to_point = world_position - get_world_position(); float distance = glm::length(light_to_point); result.direction = glm::normalize(-light_to_point); result.color = get_effective_intensity(); result.attenuation = calculate_attenuation(distance); result.spot_factor = 1.0f; break; } case light_type::spot: { glm::vec3 light_to_point = world_position - get_world_position(); float distance = glm::length(light_to_point); result.direction = glm::normalize(-light_to_point); result.color = get_effective_intensity(); result.attenuation = calculate_attenuation(distance); result. = calculate_spot_attenuation(light_to_point | `light_contribution` | 未提供说明 |
| `result.direction = glm::normalize(-get_world_forward())` | -get_world_forward(): -get_world_forward() | `result.direction =` | 平行光:方向固定,无衰减 |
| `glm::vec3 light_to_point = world_position - get_world_position()` | 无 | `glm::vec3 light_to_point = world_position -` | 点光源:从位置到目标的方向,有距离衰减 |
| `float distance = glm::length(light_to_point)` | light_to_point: light_to_point | `float distance =` | 未提供说明 |
| `result.direction = glm::normalize(-light_to_point)` | light_to_point: - | `result.direction =` | 未提供说明 |
| `result.attenuation = calculate_attenuation(distance)` | distance: distance | `result.attenuation =` | 未提供说明 |
| `result.spot_factor = calculate_spot_attenuation(light_to_point)` | light_to_point: light_to_point | `result.spot_factor =` | 未提供说明 |
| `scene_node::ptr clone() const override { auto node = std::make_shared<light_node>(get_name(), m_light_type); node->m_color = m_color; node->m_intensity = m_intensity; node->m_range = m_range; node->m_inner_cone_angle = m_inner_cone_angle; node->m_outer_cone_angle = m_outer_cone_angle; node->m_cast_shadow = m_cast_shadow; node->m_shadow_config = m_shadow_config; node->set_position(get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data()); return node; }` | node: ) const override { auto = std::make_shared<light_node>(get_name(), m_shadow_config: m_light_type); node->m_color = m_color; node->m_intensity = m_intensity; node->m_range = m_range; node->m_inner_cone_angle = m_inner_cone_angle; node->m_outer_cone_angle = m_outer_cone_angle; node->m_cast_shadow = m_cast_shadow; node-> = m_shadow_config; node->set_position(get_position()); node->set_rotation(get_rotation()); node->set_scale(get_scale()); node->set_visible(is_visible()); node->set_user_data(get_user_data() | `scene_node::ptr` | 克隆节点 |
| `node->set_position(get_position())` | get_position(): get_position() | `node->` | 未提供说明 |
| `node->set_rotation(get_rotation())` | get_rotation(): get_rotation() | `node->` | 未提供说明 |
| `node->set_scale(get_scale())` | get_scale(): get_scale() | `node->` | 未提供说明 |
| `node->set_visible(is_visible())` | is_visible(): is_visible() | `node->` | 未提供说明 |
| `node->set_user_data(get_user_data())` | get_user_data(): get_user_data() | `node->` | 未提供说明 |

### `directional_light_node`

继承关系：`public light_node`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit directional_light_node(const std::string& name = "directional_light") : light_node(name, light_type::directional)` | name: const std::string& = "directional_light") : light_node(name, directional: light_type:: | `构造` | 未提供说明 |
| `static ptr create(const std::string& name = "directional_light")` | name: const std::string& = "directional_light" | `ptr` | 未提供说明 |

### `point_light_node`

继承关系：`public light_node`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit point_light_node(const std::string& name = "point_light") : light_node(name, light_type::point)` | name: const std::string& = "point_light") : light_node(name, point: light_type:: | `构造` | 未提供说明 |
| `static ptr create(const std::string& name = "point_light")` | name: const std::string& = "point_light" | `ptr` | 未提供说明 |

### `spot_light_node`

继承关系：`public light_node`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit spot_light_node(const std::string& name = "spot_light") : light_node(name, light_type::spot)` | name: const std::string& = "spot_light") : light_node(name, spot: light_type:: | `构造` | 未提供说明 |
| `static ptr create(const std::string& name = "spot_light")` | name: const std::string& = "spot_light" | `ptr` | 未提供说明 |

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

