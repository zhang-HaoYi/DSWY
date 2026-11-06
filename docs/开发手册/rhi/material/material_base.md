# material_base

> 模块文件：`include/rhi/material/material_base.h`（声明） / 无独立 `.cpp`
> 职责：定义 material_param_def、material_base 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/material/material_base.h` 的职责是：定义 material_param_def、material_base 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `material_param_def` | 材质参数定义（描述一个参数的元数据） | 具体后端或调用方按接口使用 |
| `material_base` | 材质可以包含参数、纹理引用，并支持序列化 | 具体后端或调用方按接口使用 |

设计要点：

- `material_param_def`：材质参数定义（描述一个参数的元数据）
- `material_base`：材质可以包含参数、纹理引用，并支持序列化

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/material/material_base.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `../asset/material_data.h` | 由源码声明引入 |
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `any` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `material_param_semantic`

材质参数语义类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `base_color` | `0` | 基础颜色（vec4） |
| `metallic` | `1` | 金属度（float） |
| `roughness` | `2` | 粗糙度（float） |
| `normal_scale` | `3` | 法线强度（float） |
| `occlusion_strength` | `4` | 遮挡强度（float） |
| `emissive` | `5` | 自发光颜色（vec3） |
| `emissive_strength` | `6` | 自发光强度（float） |
| `alpha_cutoff` | `7` | Alpha裁剪阈值（float） |
| `opacity` | `8` | 不透明度（float） |
| `specular` | `9` | 高光度（float） |
| `anisotropy` | `10` | 各向异性（float） |
| `clearcoat` | `11` | 清漆强度（float） |
| `clearcoat_roughness` | `12` | 清漆粗糙度（float） |
| `sheen` | `13` | 光泽度（float） |
| `sheen_tint` | `14` | 光泽色调（float） |
| `subsurface` | `15` | 次表面散射（float） |
| `subsurface_color` | `16` | 次表面颜色（vec3） |
| `custom` | `17` | 用户自定义 |

### `material_value_type`

材质参数值类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `float_val` | `0` | 未提供说明 |
| `vec2_val` | `1` | 未提供说明 |
| `vec3_val` | `2` | 未提供说明 |
| `vec4_val` | `3` | 未提供说明 |
| `int_val` | `4` | 未提供说明 |
| `bool_val` | `5` | 未提供说明 |
| `texture_ref` | `6` | 纹理引用 |
| `string_val` | `7` | 未提供说明 |

### `texture_slot`

纹理槽位语义

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `base_color` | `0` | 基础颜色纹理 |
| `metallic_roughness` | `1` | 金属度/粗糙度纹理 |
| `normal` | `2` | 法线纹理 |
| `occlusion` | `3` | 遮挡纹理 |
| `emissive` | `4` | 自发光纹理 |
| `specular` | `5` | 高光纹理 |
| `anisotropy` | `6` | 各向异性纹理 |
| `clearcoat` | `7` | 清漆纹理 |
| `sheen` | `8` | 光泽纹理 |
| `subsurface` | `9` | 次表面纹理 |
| `custom_0` | `10` | 自定义槽位 |
| `custom_1` | `11` | 自定义槽位 |
| `custom_2` | `12` | 自定义槽位 |
| `custom_3` | `13` | 自定义槽位 |

### `struct material_param_def`

材质参数定义（描述一个参数的元数据）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 参数名称 |
| `semantic` | `material_param_semantic` | `见定义` | 语义类型 |
| `value_type` | `material_value_type` | `见定义` | 值类型 |
| `default_value` | `std::any` | `见定义` | 默认值 |
| `min_val` | `float` | `0.0f` | 最小值（数值类型） |
| `max_val` | `float` | `1.0f` | 最大值（数值类型） |
| `description` | `std::string` | `见定义` | 参数描述 |
| `is_overridable` | `bool` | `true` | 是否可在实例中覆盖 |

### `class material_base`

材质可以包含参数、纹理引用，并支持序列化

无公开字段。

## 4. API 参考

### `material_param_def`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static material_param_def make_float(const std::string& name, material_param_semantic semantic, float default_val, float min_v = 0.0f, float max_v = 1.0f, const std::string& desc = "")` | name: const std::string&, semantic: material_param_semantic, default_val: float, min_v: float = 0.0f, max_v: float = 1.0f, desc: const std::string& = "" | `material_param_def` | 创建浮点参数定义 |
| `static material_param_def make_color(const std::string& name, material_param_semantic semantic, const glm::vec4& default_val, const std::string& desc = "")` | name: const std::string&, semantic: material_param_semantic, default_val: const glm::vec4&, desc: const std::string& = "" | `material_param_def` | 创建颜色参数定义 |
| `static material_param_def make_texture(const std::string& name, material_param_semantic semantic, texture_slot slot, const std::string& desc = "") { material_param_def def; def.name = name; def.semantic = semantic; def.value_type = material_value_type::texture_ref; def.default_value = static_cast<int>(slot); def.description = desc; return def; }` | name: const std::string&, semantic: material_param_semantic, slot: texture_slot, default_value: const std::string& desc = "") { material_param_def def; def.name = name; def.semantic = semantic; def.value_type = material_value_type::texture_ref; def. = static_cast<int>(slot | `material_param_def` | 创建纹理引用参数定义 |

### `material_base`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `material_base(const std::string& name = "unnamed_material") : name_(name), enabled_(true), two_sided_(false)` | name: const std::string& = "unnamed_material") : name_(name), enabled_(true), two_sided_(false | `构造` | 未提供说明 |
| `virtual ~material_base() = default; const std::string& get_name() const` | 无 | `析构` | 未提供说明 |
| `bool has_param(const std::string& name) const` | name: const std::string& | `bool` | 检查参数是否存在 |
| `std::vector<texture_slot> get_texture_slots() const` | 无 | `std::vector<texture_slot>` | 获取所有纹理槽位 |
| `virtual void shutdown()` | 无 | `void` | 关闭材质（释放资源） |
| `const std::string& get_name() const { return name_; }` | 无 | `const std::string&` | 获取材质名称 |
| `void set_name(const std::string& name) { name_ = name; }` | name: const std::string& | `void` | 设置材质名称 |
| `void set_enabled(bool enabled) { enabled_ = enabled; }` | enabled: bool | `void` | 启用/禁用材质 |
| `bool is_enabled() const { return enabled_; }` | 无 | `bool` | 未提供说明 |
| `void set_two_sided(bool two_sided) { two_sided_ = two_sided; }` | two_sided: bool | `void` | 获取/设置双面渲染 |
| `bool is_two_sided() const { return two_sided_; }` | 无 | `bool` | 未提供说明 |
| `virtual std::string get_type_name() const = 0` | 无 | `std::string` | 获取材质类型名称（子类实现） |
| `template<typename T> void set_param(const std::string& name, const T& value) { auto it = params_.find(name); if (it != params_.end()) { it->second = value; } else { params_[name] = value; } }` | name: const std::string&, const T& value) { auto it = params_.find(name); if (it !: const T& value) { auto it = params_.find(name); if (it ! = params_.end() | `template<typename T> void` | 未提供说明 |
| `auto it = params_.find(name)` | name: name | `auto it = params_.` | 未提供说明 |
| `template<typename T> T get_param(const std::string& name, const T& default_val = T{}) const { auto it = params_.find(name); if (it != params_.end()) { try { return std::any_cast<T>(it->second); } catch (const std::bad_any_cast&) { return default_val; } } return default_val; }` | name: const std::string&, const T& default_val = T{}) const { auto it = params_.find(name); if (it !: const T& default_val = T{}) const { auto it = params_.find(name); if (it ! = params_.end()) { try { return std::any_cast<T>(it->second); } catch (const std::bad_any_cast& | `template<typename T> T` | 未提供说明 |
| `bool has_param(const std::string& name) const { return params_.find(name) != params_.end(); }` | const std::string& name) const { return params_.find(name) !: const std::string& name) const { return params_.find(name) ! = params_.end( | `bool` | 检查参数是否存在 |
| `return params_.find(name) != params_.end()` | name) !: name) ! = params_.end( | `return params_.` | 未提供说明 |
| `std::vector<std::string> get_param_names() const { std::vector<std::string> names; for (const auto& [name, _] : params_) { names.push_back(name); } return names; }` | name: ) const { std::vector<std::string> names; for (const auto& [name, _] : params_) { names.push_back( | `std::vector<std::string>` | 获取所有参数名 |
| `names.push_back(name)` | name: name | `names.` | 未提供说明 |
| `void set_texture(texture_slot slot, std::shared_ptr<texture> tex) { textures_[slot] = tex; }` | slot: texture_slot, tex: std::shared_ptr<texture> | `void` | 设置纹理引用 |
| `std::shared_ptr<texture> get_texture(texture_slot slot) const { auto it = textures_.find(slot); return it != textures_.end() ? it->second : nullptr; }` | texture_slot slot) const { auto it = textures_.find(slot); return it !: texture_slot slot) const { auto it = textures_.find(slot); return it ! = textures_.end( | `std::shared_ptr<texture>` | 获取纹理引用 |
| `auto it = textures_.find(slot)` | slot: slot | `auto it = textures_.` | 未提供说明 |
| `bool has_texture(texture_slot slot) const { return textures_.find(slot) != textures_.end(); }` | texture_slot slot) const { return textures_.find(slot) !: texture_slot slot) const { return textures_.find(slot) ! = textures_.end( | `bool` | 检查是否有指定纹理 |
| `return textures_.find(slot) != textures_.end()` | slot) !: slot) ! = textures_.end( | `return textures_.` | 未提供说明 |
| `std::vector<texture_slot> get_texture_slots() const { std::vector<texture_slot> slots; for (const auto& [slot, _] : textures_) { slots.push_back(slot); } return slots; }` | slot: ) const { std::vector<texture_slot> slots; for (const auto& [slot, _] : textures_) { slots.push_back( | `std::vector<texture_slot>` | 获取所有纹理槽位 |
| `slots.push_back(slot)` | slot: slot | `slots.` | 未提供说明 |
| `void set_texture_path(texture_slot slot, const std::string& path) { texture_paths_[slot] = path; if (textures_.find(slot) == textures_.end()) { textures_[slot] = nullptr; } }` | slot: texture_slot, const std::string& path) { texture_paths_[slot] = path; if (textures_.find(slot) =: const std::string& path) { texture_paths_[slot] = path; if (textures_.find(slot) = = textures_.end() | `void` | 设置纹理路径（延迟加载用） |
| `std::string get_texture_path(texture_slot slot) const { auto it = texture_paths_.find(slot); return it != texture_paths_.end() ? it->second : ""; }` | texture_slot slot) const { auto it = texture_paths_.find(slot); return it !: texture_slot slot) const { auto it = texture_paths_.find(slot); return it ! = texture_paths_.end( | `std::string` | 获取纹理路径 |
| `virtual bool initialize() { if (initialized_) return true; initialized_ = true; return true; }` | initialized_: ) { if ( | `bool` | 初始化材质（创建着色器变体等） |
| `virtual void shutdown() { textures_.clear(); params_.clear(); initialized_ = false; }` | ) { textures_.clear(); params_.clear(: ) { textures_.clear(); params_.clear( | `void` | 关闭材质（释放资源） |
| `textures_.clear()` | 无 | `textures_.` | 未提供说明 |
| `bool is_initialized() const { return initialized_; }` | 无 | `bool` | 是否已初始化 |
| `virtual bool from_material_data(const asset::material_data& data) { name_ = data.name; two_sided_ = data.double_sided; set_param("base_color_factor", data.base_color_factor); set_param("metallic_factor", data.metallic_factor); set_param("roughness_factor", data.roughness_factor); set_param("emissive_factor", data.emissive_factor); set_param("alpha_cutoff", data.alpha_cutoff); set_param("normal_scale", data.normal_scale); set_param("occlusion_strength", data.occlusion_strength); set_param("emissive_strength", data.emissive_strength); if (data.base_color_texture.is_valid()) { set_texture_path(texture_slot::base_color, data.base_color_texture.path); } if (data.metallic_roughness_texture.is_valid()) { set_texture_path(texture_slot::metallic_roughness, data.metallic_roughness_texture.path); } if (data.normal_texture.is_valid()) { set_texture_path(texture_slot::normal, data.normal_texture.path); } if (data.occlusion_texture.is_valid()) { set_texture_path(texture_slot::occlusion, data.occlusion_texture.path); } if (data.emissive_texture.is_valid()) { set_texture_path(texture_slot::emissive, data.emissive_texture.path); } return true; }` | two_sided_: const asset::material_data& data) { name_ = data.name; = data.double_sided; set_param("base_color_factor", data.base_color_factor); set_param("metallic_factor": data.base_color_factor); set_param("metallic_factor", data.metallic_factor); set_param("roughness_factor": data.metallic_factor); set_param("roughness_factor", data.roughness_factor); set_param("emissive_factor": data.roughness_factor); set_param("emissive_factor", data.emissive_factor); set_param("alpha_cutoff": data.emissive_factor); set_param("alpha_cutoff", data.alpha_cutoff); set_param("normal_scale": data.alpha_cutoff); set_param("normal_scale", data.normal_scale); set_param("occlusion_strength": data.normal_scale); set_param("occlusion_strength", data.occlusion_strength); set_param("emissive_strength": data.occlusion_strength); set_param("emissive_strength", base_color: data.emissive_strength); if (data.base_color_texture.is_valid()) { set_texture_path(texture_slot::, metallic_roughness: data.base_color_texture.path); } if (data.metallic_roughness_texture.is_valid()) { set_texture_path(texture_slot::, normal: data.metallic_roughness_texture.path); } if (data.normal_texture.is_valid()) { set_texture_path(texture_slot::, occlusion: data.normal_texture.path); } if (data.occlusion_texture.is_valid()) { set_texture_path(texture_slot::, emissive: data.occlusion_texture.path); } if (data.emissive_texture.is_valid()) { set_texture_path(texture_slot::, path: data.emissive_texture. | `bool` | 从material_data创建（子类实现） |
| `set_param("base_color_factor", data.base_color_factor)` | "base_color_factor": "base_color_factor", base_color_factor: data. | `构造` | 未提供说明 |
| `set_param("metallic_factor", data.metallic_factor)` | "metallic_factor": "metallic_factor", metallic_factor: data. | `构造` | 未提供说明 |
| `set_param("roughness_factor", data.roughness_factor)` | "roughness_factor": "roughness_factor", roughness_factor: data. | `构造` | 未提供说明 |
| `set_param("emissive_factor", data.emissive_factor)` | "emissive_factor": "emissive_factor", emissive_factor: data. | `构造` | 未提供说明 |
| `set_param("alpha_cutoff", data.alpha_cutoff)` | "alpha_cutoff": "alpha_cutoff", alpha_cutoff: data. | `构造` | 未提供说明 |
| `set_param("normal_scale", data.normal_scale)` | "normal_scale": "normal_scale", normal_scale: data. | `构造` | 未提供说明 |
| `set_param("occlusion_strength", data.occlusion_strength)` | "occlusion_strength": "occlusion_strength", occlusion_strength: data. | `构造` | 未提供说明 |
| `set_param("emissive_strength", data.emissive_strength)` | "emissive_strength": "emissive_strength", emissive_strength: data. | `构造` | 未提供说明 |
| `set_texture_path(texture_slot::base_color, data.base_color_texture.path)` | base_color: texture_slot::, path: data.base_color_texture. | `构造` | 未提供说明 |
| `set_texture_path(texture_slot::metallic_roughness, data.metallic_roughness_texture.path)` | metallic_roughness: texture_slot::, path: data.metallic_roughness_texture. | `构造` | 未提供说明 |
| `set_texture_path(texture_slot::normal, data.normal_texture.path)` | normal: texture_slot::, path: data.normal_texture. | `构造` | 未提供说明 |
| `set_texture_path(texture_slot::occlusion, data.occlusion_texture.path)` | occlusion: texture_slot::, path: data.occlusion_texture. | `构造` | 未提供说明 |
| `set_texture_path(texture_slot::emissive, data.emissive_texture.path)` | emissive: texture_slot::, path: data.emissive_texture. | `构造` | 未提供说明 |
| `virtual asset::material_data to_material_data() const { asset::material_data data(name_); data.double_sided = two_sided_; data.base_color_factor = get_param<glm::vec4>("base_color_factor", glm::vec4(1.0f)); data.metallic_factor = get_param<float>("metallic_factor", 0.0f); data.roughness_factor = get_param<float>("roughness_factor", 0.5f); data.emissive_factor = get_param<glm::vec3>("emissive_factor", glm::vec3(0.0f)); data.alpha_cutoff = get_param<float>("alpha_cutoff", 0.5f); data.normal_scale = get_param<float>("normal_scale", 1.0f); data.occlusion_strength = get_param<float>("occlusion_strength", 1.0f); data.emissive_strength = get_param<float>("emissive_strength", 1.0f); return data; }` | base_color_factor: ) const { asset::material_data data(name_); data.double_sided = two_sided_; data. = get_param<glm::vec4>("base_color_factor", metallic_factor: glm::vec4(1.0f)); data. = get_param<float>("metallic_factor", roughness_factor: 0.0f); data. = get_param<float>("roughness_factor", emissive_factor: 0.5f); data. = get_param<glm::vec3>("emissive_factor", alpha_cutoff: glm::vec3(0.0f)); data. = get_param<float>("alpha_cutoff", normal_scale: 0.5f); data. = get_param<float>("normal_scale", occlusion_strength: 1.0f); data. = get_param<float>("occlusion_strength", emissive_strength: 1.0f); data. = get_param<float>("emissive_strength", f: 1.0 | `asset::material_data` | 转换为material_data（子类实现） |
| `asset::material_data data(name_)` | name_: name_ | `asset::material_data` | 未提供说明 |
| `virtual std::unique_ptr<material_base> clone(const std::string& new_name = "") const = 0` | new_name: const std::string& = "" | `std::unique_ptr<material_base>` | 克隆材质（使用unique_ptr避免MSVC shared_ptr模板特化问题） |
| `virtual bool equals(const material_base& other) const { return name_ == other.name_ && two_sided_ == other.two_sided_; }` | other: const material_base& | `bool` | 比较两个材质是否相等 |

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

