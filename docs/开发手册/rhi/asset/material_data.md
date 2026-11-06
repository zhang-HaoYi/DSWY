# material_data

> 模块文件：`include/rhi/asset/material_data.h`（声明） / 无独立 `.cpp`
> 职责：定义 texture_info、material_data 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/asset/material_data.h` 的职责是：定义 texture_info、material_data 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `texture_info` | 纹理信息 | 具体后端或调用方按接口使用 |
| `material_data` | PBR材质数据 | 具体后端或调用方按接口使用 |

设计要点：

- `texture_info`：纹理信息
- `material_data`：PBR材质数据

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/asset/material_data.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `string` | 由源码声明引入 |
| `#include` | `glm/glm.hpp` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `alpha_mode`

材质透明模式

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `opaque` | `0` | 不透明 |
| `mask` | `1` | 遮罩(Alpha测试) |
| `blend` | `2` | 混合(半透明) |

### `struct texture_info`

纹理信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `path` | `std::string` | `见定义` | 纹理路径 |
| `tex_coord_set` | `int32_t` | `见定义` | 纹理坐标集索引 |
| `scale` | `float` | `见定义` | 缩放(法线贴图用) |

### `struct material_data`

PBR材质数据

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 材质名称 |
| `base_color_factor` | `glm::vec4` | `见定义` | 基础颜色因子 |
| `metallic_factor` | `float` | `见定义` | 金属度因子 |
| `roughness_factor` | `float` | `见定义` | 粗糙度因子 |
| `emissive_factor` | `glm::vec3` | `见定义` | 自发光因子 |
| `base_color_texture` | `texture_info` | `见定义` | 基础颜色纹理 |
| `metallic_roughness_texture` | `texture_info` | `见定义` | 金属度粗糙度纹理 |
| `normal_texture` | `texture_info` | `见定义` | 法线纹理 |
| `occlusion_texture` | `texture_info` | `见定义` | 遮挡纹理 |
| `emissive_texture` | `texture_info` | `见定义` | 自发光纹理 |
| `alpha_mode_value` | `alpha_mode` | `见定义` | 透明模式 |
| `alpha_cutoff` | `float` | `见定义` | Alpha裁剪阈值 |
| `double_sided` | `bool` | `见定义` | 是否双面渲染 |
| `normal_scale` | `float` | `见定义` | 法线强度 |
| `occlusion_strength` | `float` | `见定义` | 遮挡强度 |
| `emissive_strength` | `float` | `见定义` | 自发光强度 |

## 4. API 参考

### `texture_info`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `texture_info() : tex_coord_set(0) , scale(1.0f)` | f: ) : tex_coord_set(0) , scale(1.0 | `构造` | 未提供说明 |
| `explicit texture_info(const std::string& texture_path) : path(texture_path) , tex_coord_set(0) , scale(1.0f)` | f: const std::string& texture_path) : path(texture_path) , tex_coord_set(0) , scale(1.0 | `构造` | 未提供说明 |
| `bool is_valid() const { return !path.empty(); }` | ) const { return !path.empty(: ) const { return !path.empty( | `bool` | 未提供说明 |
| `return !path.empty()` | 无 | `return !path.` | 未提供说明 |

### `material_data`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `material_data() : base_color_factor(1.0f) , metallic_factor(0.0f) , roughness_factor(0.5f) , emissive_factor(0.0f) , alpha_mode_value(alpha_mode::opaque) , alpha_cutoff(0.5f) , double_sided(false) , normal_scale(1.0f) , occlusion_strength(1.0f) , emissive_strength(1.0f)` | f: ) : base_color_factor(1.0f) , metallic_factor(0.0f) , roughness_factor(0.5f) , emissive_factor(0.0f) , alpha_mode_value(alpha_mode::opaque) , alpha_cutoff(0.5f) , double_sided(false) , normal_scale(1.0f) , occlusion_strength(1.0f) , emissive_strength(1.0 | `构造` | 默认构造 |
| `explicit material_data(const std::string& material_name) : name(material_name) , base_color_factor(1.0f) , metallic_factor(0.0f) , roughness_factor(0.5f) , emissive_factor(0.0f) , alpha_mode_value(alpha_mode::opaque) , alpha_cutoff(0.5f) , double_sided(false) , normal_scale(1.0f) , occlusion_strength(1.0f) , emissive_strength(1.0f)` | f: const std::string& material_name) : name(material_name) , base_color_factor(1.0f) , metallic_factor(0.0f) , roughness_factor(0.5f) , emissive_factor(0.0f) , alpha_mode_value(alpha_mode::opaque) , alpha_cutoff(0.5f) , double_sided(false) , normal_scale(1.0f) , occlusion_strength(1.0f) , emissive_strength(1.0 | `构造` | 默认构造 |
| `static material_data create_default() { material_data mat("default_material"); mat.base_color_factor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f); mat.metallic_factor = 0.0f; mat.roughness_factor = 0.5f; return mat; }` | base_color_factor: ) { material_data mat("default_material"); mat. = glm::vec4(0.8f, f: 0.8, f: 0.8, f: 1.0 | `material_data` | 创建默认材质 |
| `material_data mat("default_material")` | "default_material": "default_material" | `material_data` | 未提供说明 |
| `mat.base_color_factor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f)` | f: 0.8, f: 0.8, f: 0.8, f: 1.0 | `mat.base_color_factor =` | 未提供说明 |
| `static material_data create_metallic(const glm::vec3& color) { material_data mat("metallic"); mat.base_color_factor = glm::vec4(color, 1.0f); mat.metallic_factor = 1.0f; mat.roughness_factor = 0.3f; return mat; }` | base_color_factor: const glm::vec3& color) { material_data mat("metallic"); mat. = glm::vec4(color, f: 1.0 | `material_data` | 创建金属材质 |
| `material_data mat("metallic")` | "metallic": "metallic" | `material_data` | 未提供说明 |
| `mat.base_color_factor = glm::vec4(color, 1.0f)` | color: color, f: 1.0 | `mat.base_color_factor =` | 未提供说明 |
| `static material_data create_dielectric(const glm::vec3& color) { material_data mat("dielectric"); mat.base_color_factor = glm::vec4(color, 1.0f); mat.metallic_factor = 0.0f; mat.roughness_factor = 0.5f; return mat; }` | base_color_factor: const glm::vec3& color) { material_data mat("dielectric"); mat. = glm::vec4(color, f: 1.0 | `material_data` | 创建电介质材质 |
| `material_data mat("dielectric")` | "dielectric": "dielectric" | `material_data` | 未提供说明 |
| `static material_data create_emissive(const glm::vec3& color, float intensity) { material_data mat("emissive"); mat.base_color_factor = glm::vec4(color, 1.0f); mat.emissive_factor = color; mat.emissive_strength = intensity; return mat; }` | color: const glm::vec3&, base_color_factor: float intensity) { material_data mat("emissive"); mat. = glm::vec4(color, f: 1.0 | `material_data` | 创建发光材质 |
| `material_data mat("emissive")` | "emissive": "emissive" | `material_data` | 未提供说明 |
| `bool is_transparent() const { return alpha_mode_value == alpha_mode::blend \|\| (alpha_mode_value == alpha_mode::mask && base_color_factor.a < alpha_cutoff); }` | ) const { return alpha_mode_value == alpha_mode::blend \|\| (alpha_mode_value =: ) const { return alpha_mode_value == alpha_mode::blend \|\| (alpha_mode_value = = alpha_mode::mask && base_color_factor.a < alpha_cutoff | `bool` | 检查是否透明 |
| `bool has_base_color_texture() const { return base_color_texture.is_valid(); }` | ) const { return base_color_texture.is_valid(: ) const { return base_color_texture.is_valid( | `bool` | 检查是否使用纹理 |
| `return base_color_texture.is_valid()` | 无 | `return base_color_texture.` | 未提供说明 |
| `bool has_metallic_roughness_texture() const { return metallic_roughness_texture.is_valid(); }` | ) const { return metallic_roughness_texture.is_valid(: ) const { return metallic_roughness_texture.is_valid( | `bool` | 未提供说明 |
| `bool has_normal_texture() const { return normal_texture.is_valid(); }` | ) const { return normal_texture.is_valid(: ) const { return normal_texture.is_valid( | `bool` | 未提供说明 |
| `bool has_occlusion_texture() const { return occlusion_texture.is_valid(); }` | ) const { return occlusion_texture.is_valid(: ) const { return occlusion_texture.is_valid( | `bool` | 未提供说明 |
| `bool has_emissive_texture() const { return emissive_texture.is_valid(); }` | ) const { return emissive_texture.is_valid(: ) const { return emissive_texture.is_valid( | `bool` | 未提供说明 |
| `int get_texture_count() const { int count = 0; if (has_base_color_texture()) count++; if (has_metallic_roughness_texture()) count++; if (has_normal_texture()) count++; if (has_occlusion_texture()) count++; if (has_emissive_texture()) count++; return count; }` | count: ) const { int = 0; if (has_base_color_texture()) count++; if (has_metallic_roughness_texture()) count++; if (has_normal_texture()) count++; if (has_occlusion_texture()) count++; if (has_emissive_texture() | `int` | 获取纹理数量 |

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

