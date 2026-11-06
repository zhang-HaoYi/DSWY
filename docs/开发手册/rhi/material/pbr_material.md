# pbr_material

> 模块文件：`include/rhi/material/pbr_material.h`（声明） / 无独立 `.cpp`
> 职责：定义 pbr_material 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/material/pbr_material.h` 的职责是：定义 pbr_material 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `pbr_material` | 包含完整的PBR参数、纹理槽位映射和序列化支持 | 具体后端或调用方按接口使用 |

设计要点：

- `pbr_material`：包含完整的PBR参数、纹理槽位映射和序列化支持

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/material/pbr_material.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `material_base.h` | 由源码声明引入 |
| `#include` | `../asset/material_data.h` | 由源码声明引入 |
| `#include` | `glm/glm.hpp` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `pbr_workflow`

PBR工作流类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `metallic_roughness` | `0` | 金属度/粗糙度工作流（默认） |
| `specular_glossiness` | `1` | 高光度/光泽度工作流 |

### `class pbr_material`

包含完整的PBR参数、纹理槽位映射和序列化支持

无公开字段。

## 4. API 参考

### `pbr_material`

继承关系：`public material_base`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::string get_type_name() const override` | 无 | `std::string` | 未提供说明 |
| `cloned->params_ = params_; cloned->texture_paths_ = texture_paths_; cloned->textures_ = textures_; return cloned; } static std::shared_ptr<pbr_material> create_default()` | 无 | `cloned->params_ = params_; cloned->texture_paths_ = texture_paths_; cloned->textures_ = textures_; return cloned; } static std::shared_ptr<pbr_material>` | 创建默认灰色材质 |
| `public: pbr_material(const std::string& name = "unnamed_pbr") : material_base(name) , workflow_(pbr_workflow::metallic_roughness) { setup_default_params(); }` | name: const std::string& = "unnamed_pbr") : material_base(name) , workflow_(pbr_workflow::metallic_roughness) { setup_default_params( | `public:` | 未提供说明 |
| `setup_default_params()` | 无 | `构造` | 未提供说明 |
| `void set_workflow(pbr_workflow workflow) { workflow_ = workflow; }` | workflow: pbr_workflow | `void` | 获取/设置工作流 |
| `pbr_workflow get_workflow() const { return workflow_; }` | 无 | `pbr_workflow` | 未提供说明 |
| `void set_base_color(const glm::vec4& color) { set_param("base_color_factor", color); }` | const glm::vec4& color) { set_param("base_color_factor": const glm::vec4& color) { set_param("base_color_factor", color: color | `void` | 基础颜色 |
| `set_param("base_color_factor", color)` | "base_color_factor": "base_color_factor", color: color | `构造` | 未提供说明 |
| `glm::vec4 get_base_color() const { return get_param<glm::vec4>("base_color_factor", glm::vec4(1.0f)); }` | ) const { return get_param<glm::vec4>("base_color_factor": ) const { return get_param<glm::vec4>("base_color_factor", glm::vec4(1.0f): glm::vec4(1.0f) | `glm::vec4` | 未提供说明 |
| `void set_metallic(float value) { set_param("metallic_factor", glm::clamp(value, 0.0f, 1.0f)); }` | float value) { set_param("metallic_factor": float value) { set_param("metallic_factor", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `void` | 金属度 |
| `set_param("metallic_factor", glm::clamp(value, 0.0f, 1.0f))` | "metallic_factor": "metallic_factor", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `构造` | 未提供说明 |
| `float get_metallic() const { return get_param<float>("metallic_factor", 0.0f); }` | ) const { return get_param<float>("metallic_factor": ) const { return get_param<float>("metallic_factor", f: 0.0 | `float` | 未提供说明 |
| `void set_roughness(float value) { set_param("roughness_factor", glm::clamp(value, 0.0f, 1.0f)); }` | float value) { set_param("roughness_factor": float value) { set_param("roughness_factor", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `void` | 粗糙度 |
| `set_param("roughness_factor", glm::clamp(value, 0.0f, 1.0f))` | "roughness_factor": "roughness_factor", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `构造` | 未提供说明 |
| `float get_roughness() const { return get_param<float>("roughness_factor", 0.5f); }` | ) const { return get_param<float>("roughness_factor": ) const { return get_param<float>("roughness_factor", f: 0.5 | `float` | 未提供说明 |
| `void set_normal_scale(float value) { set_param("normal_scale", value); }` | float value) { set_param("normal_scale": float value) { set_param("normal_scale", value: value | `void` | 法线强度 |
| `set_param("normal_scale", value)` | "normal_scale": "normal_scale", value: value | `构造` | 未提供说明 |
| `float get_normal_scale() const { return get_param<float>("normal_scale", 1.0f); }` | ) const { return get_param<float>("normal_scale": ) const { return get_param<float>("normal_scale", f: 1.0 | `float` | 未提供说明 |
| `void set_occlusion_strength(float value) { set_param("occlusion_strength", glm::clamp(value, 0.0f, 1.0f)); }` | float value) { set_param("occlusion_strength": float value) { set_param("occlusion_strength", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `void` | 遮挡强度 |
| `set_param("occlusion_strength", glm::clamp(value, 0.0f, 1.0f))` | "occlusion_strength": "occlusion_strength", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `构造` | 未提供说明 |
| `float get_occlusion_strength() const { return get_param<float>("occlusion_strength", 1.0f); }` | ) const { return get_param<float>("occlusion_strength": ) const { return get_param<float>("occlusion_strength", f: 1.0 | `float` | 未提供说明 |
| `void set_emissive(const glm::vec3& color) { set_param("emissive_factor", color); }` | const glm::vec3& color) { set_param("emissive_factor": const glm::vec3& color) { set_param("emissive_factor", color: color | `void` | 自发光颜色 |
| `set_param("emissive_factor", color)` | "emissive_factor": "emissive_factor", color: color | `构造` | 未提供说明 |
| `glm::vec3 get_emissive() const { return get_param<glm::vec3>("emissive_factor", glm::vec3(0.0f)); }` | ) const { return get_param<glm::vec3>("emissive_factor": ) const { return get_param<glm::vec3>("emissive_factor", glm::vec3(0.0f): glm::vec3(0.0f) | `glm::vec3` | 未提供说明 |
| `void set_emissive_strength(float value) { set_param("emissive_strength", value); }` | float value) { set_param("emissive_strength": float value) { set_param("emissive_strength", value: value | `void` | 自发光强度 |
| `set_param("emissive_strength", value)` | "emissive_strength": "emissive_strength", value: value | `构造` | 未提供说明 |
| `float get_emissive_strength() const { return get_param<float>("emissive_strength", 1.0f); }` | ) const { return get_param<float>("emissive_strength": ) const { return get_param<float>("emissive_strength", f: 1.0 | `float` | 未提供说明 |
| `void set_alpha_cutoff(float value) { set_param("alpha_cutoff", value); }` | float value) { set_param("alpha_cutoff": float value) { set_param("alpha_cutoff", value: value | `void` | Alpha裁剪 |
| `set_param("alpha_cutoff", value)` | "alpha_cutoff": "alpha_cutoff", value: value | `构造` | 未提供说明 |
| `float get_alpha_cutoff() const { return get_param<float>("alpha_cutoff", 0.5f); }` | ) const { return get_param<float>("alpha_cutoff": ) const { return get_param<float>("alpha_cutoff", f: 0.5 | `float` | 未提供说明 |
| `void set_opacity(float value) { set_param("opacity", glm::clamp(value, 0.0f, 1.0f)); }` | float value) { set_param("opacity": float value) { set_param("opacity", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `void` | 透明度 |
| `set_param("opacity", glm::clamp(value, 0.0f, 1.0f))` | "opacity": "opacity", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `构造` | 未提供说明 |
| `float get_opacity() const { return get_param<float>("opacity", 1.0f); }` | ) const { return get_param<float>("opacity": ) const { return get_param<float>("opacity", f: 1.0 | `float` | 未提供说明 |
| `void set_clearcoat(float value) { set_param("clearcoat", glm::clamp(value, 0.0f, 1.0f)); }` | float value) { set_param("clearcoat": float value) { set_param("clearcoat", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `void` | 清漆（Clear Coat）- 模拟车漆等效果 |
| `set_param("clearcoat", glm::clamp(value, 0.0f, 1.0f))` | "clearcoat": "clearcoat", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `构造` | 未提供说明 |
| `float get_clearcoat() const { return get_param<float>("clearcoat", 0.0f); }` | ) const { return get_param<float>("clearcoat": ) const { return get_param<float>("clearcoat", f: 0.0 | `float` | 未提供说明 |
| `void set_clearcoat_roughness(float value) { set_param("clearcoat_roughness", glm::clamp(value, 0.0f, 1.0f)); }` | float value) { set_param("clearcoat_roughness": float value) { set_param("clearcoat_roughness", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `void` | 未提供说明 |
| `set_param("clearcoat_roughness", glm::clamp(value, 0.0f, 1.0f))` | "clearcoat_roughness": "clearcoat_roughness", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `构造` | 未提供说明 |
| `float get_clearcoat_roughness() const { return get_param<float>("clearcoat_roughness", 0.0f); }` | ) const { return get_param<float>("clearcoat_roughness": ) const { return get_param<float>("clearcoat_roughness", f: 0.0 | `float` | 未提供说明 |
| `void set_sheen(float value) { set_param("sheen", glm::clamp(value, 0.0f, 1.0f)); }` | float value) { set_param("sheen": float value) { set_param("sheen", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `void` | 光泽（Sheen）- 模拟布料的微绒毛效果 |
| `set_param("sheen", glm::clamp(value, 0.0f, 1.0f))` | "sheen": "sheen", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `构造` | 未提供说明 |
| `float get_sheen() const { return get_param<float>("sheen", 0.0f); }` | ) const { return get_param<float>("sheen": ) const { return get_param<float>("sheen", f: 0.0 | `float` | 未提供说明 |
| `void set_anisotropy(float value) { set_param("anisotropy", glm::clamp(value, 0.0f, 1.0f)); }` | float value) { set_param("anisotropy": float value) { set_param("anisotropy", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `void` | 各向异性 |
| `set_param("anisotropy", glm::clamp(value, 0.0f, 1.0f))` | "anisotropy": "anisotropy", glm::clamp(value, 0.0f, 1.0f): glm::clamp(value, 0.0f, 1.0f) | `构造` | 未提供说明 |
| `float get_anisotropy() const { return get_param<float>("anisotropy", 0.0f); }` | ) const { return get_param<float>("anisotropy": ) const { return get_param<float>("anisotropy", f: 0.0 | `float` | 未提供说明 |
| `bool from_material_data(const asset::material_data& data) override { material_base::from_material_data(data); if (data.alpha_mode_value == asset::alpha_mode::blend) { set_opacity(data.base_color_factor.a); } else if (data.alpha_mode_value == asset::alpha_mode::mask) { set_alpha_cutoff(data.alpha_cutoff); } return true; }` | const asset::material_data& data) override { material_base::from_material_data(data); if (data.alpha_mode_value == asset::alpha_mode::blend) { set_opacity(data.base_color_factor.a); } else if (data.alpha_mode_value =: const asset::material_data& data) override { material_base::from_material_data(data); if (data.alpha_mode_value == asset::alpha_mode::blend) { set_opacity(data.base_color_factor.a); } else if (data.alpha_mode_value = = asset::alpha_mode::mask) { set_alpha_cutoff(data.alpha_cutoff | `bool` | 从material_data创建PBR材质 |
| `material_base::from_material_data(data)` | data: data | `构造` | 调用基类设置基本属性 |
| `set_opacity(data.base_color_factor.a)` | a: data.base_color_factor. | `构造` | 未提供说明 |
| `set_alpha_cutoff(data.alpha_cutoff)` | alpha_cutoff: data. | `构造` | 未提供说明 |
| `asset::material_data to_material_data() const override { asset::material_data data(name_); data.double_sided = two_sided_; data.base_color_factor = get_base_color(); data.metallic_factor = get_metallic(); data.roughness_factor = get_roughness(); data.emissive_factor = get_emissive(); data.alpha_cutoff = get_alpha_cutoff(); data.normal_scale = get_normal_scale(); data.occlusion_strength = get_occlusion_strength(); data.emissive_strength = get_emissive_strength(); data.alpha_mode_value = (get_opacity() < 1.0f) ? asset::alpha_mode::blend : asset::alpha_mode::opaque; return data; }` | alpha_mode_value: ) const override { asset::material_data data(name_); data.double_sided = two_sided_; data.base_color_factor = get_base_color(); data.metallic_factor = get_metallic(); data.roughness_factor = get_roughness(); data.emissive_factor = get_emissive(); data.alpha_cutoff = get_alpha_cutoff(); data.normal_scale = get_normal_scale(); data.occlusion_strength = get_occlusion_strength(); data.emissive_strength = get_emissive_strength(); data. = (get_opacity() < 1.0f | `asset::material_data` | 转换为material_data |
| `asset::material_data data(name_)` | name_: name_ | `asset::material_data` | 未提供说明 |
| `data.base_color_factor = get_base_color()` | 无 | `data.base_color_factor =` | 未提供说明 |
| `data.metallic_factor = get_metallic()` | 无 | `data.metallic_factor =` | 未提供说明 |
| `data.roughness_factor = get_roughness()` | 无 | `data.roughness_factor =` | 未提供说明 |
| `data.emissive_factor = get_emissive()` | 无 | `data.emissive_factor =` | 未提供说明 |
| `data.alpha_cutoff = get_alpha_cutoff()` | 无 | `data.alpha_cutoff =` | 未提供说明 |
| `data.normal_scale = get_normal_scale()` | 无 | `data.normal_scale =` | 未提供说明 |
| `data.occlusion_strength = get_occlusion_strength()` | 无 | `data.occlusion_strength =` | 未提供说明 |
| `data.emissive_strength = get_emissive_strength()` | 无 | `data.emissive_strength =` | 未提供说明 |
| `std::unique_ptr<material_base> clone(const std::string& new_name = "") const override { auto cloned = std::make_unique<pbr_material>( new_name.empty() ? name_ + "_clone" : new_name ); cloned->enabled_ = enabled_; cloned->two_sided_ = two_sided_; cloned->workflow_ = workflow_; cloned->params_ = params_; cloned->texture_paths_ = texture_paths_; cloned->textures_ = textures_; return cloned; }` | cloned: const std::string& new_name = "") const override { auto = std::make_unique<pbr_material>( new_name.empty() ? name_ + "_clone" : new_name | `std::unique_ptr<material_base>` | 克隆（返回unique_ptr<material_base>，与基类虚函数签名一致） |
| `static std::shared_ptr<pbr_material> create_default() { auto mat = std::make_shared<pbr_material>("default"); mat->set_base_color(glm::vec4(0.8f, 0.8f, 0.8f, 1.0f)); mat->set_metallic(0.0f); mat->set_roughness(0.5f); return mat; }` | mat: ) { auto = std::make_shared<pbr_material>("default"); mat->set_base_color(glm::vec4(0.8f, f: 0.8, f: 0.8, f: 1.0f)); mat->set_metallic(0.0f); mat->set_roughness(0.5 | `std::shared_ptr<pbr_material>` | 创建默认灰色材质 |
| `mat->set_base_color(glm::vec4(0.8f, 0.8f, 0.8f, 1.0f))` | glm::vec4(0.8f, 0.8f, 0.8f, 1.0f): glm::vec4(0.8f, 0.8f, 0.8f, 1.0f) | `mat->` | 未提供说明 |
| `mat->set_metallic(0.0f)` | f: 0.0 | `mat->` | 未提供说明 |
| `mat->set_roughness(0.5f)` | f: 0.5 | `mat->` | 未提供说明 |
| `static std::shared_ptr<pbr_material> create_metal(const glm::vec3& color, float roughness = 0.3f) { auto mat = std::make_shared<pbr_material>("metal"); mat->set_base_color(glm::vec4(color, 1.0f)); mat->set_metallic(1.0f); mat->set_roughness(roughness); return mat; }` | color: const glm::vec3&, mat: float roughness = 0.3f) { auto = std::make_shared<pbr_material>("metal"); mat->set_base_color(glm::vec4(color, roughness: 1.0f)); mat->set_metallic(1.0f); mat->set_roughness( | `std::shared_ptr<pbr_material>` | 创建金属材质 |
| `mat->set_base_color(glm::vec4(color, 1.0f))` | glm::vec4(color, 1.0f): glm::vec4(color, 1.0f) | `mat->` | 未提供说明 |
| `mat->set_metallic(1.0f)` | f: 1.0 | `mat->` | 未提供说明 |
| `mat->set_roughness(roughness)` | roughness: roughness | `mat->` | 未提供说明 |
| `static std::shared_ptr<pbr_material> create_dielectric(const glm::vec3& color, float roughness = 0.5f) { auto mat = std::make_shared<pbr_material>("dielectric"); mat->set_base_color(glm::vec4(color, 1.0f)); mat->set_metallic(0.0f); mat->set_roughness(roughness); return mat; }` | color: const glm::vec3&, mat: float roughness = 0.5f) { auto = std::make_shared<pbr_material>("dielectric"); mat->set_base_color(glm::vec4(color, roughness: 1.0f)); mat->set_metallic(0.0f); mat->set_roughness( | `std::shared_ptr<pbr_material>` | 创建非金属材质 |
| `static std::shared_ptr<pbr_material> create_emissive(const glm::vec3& color, float intensity = 1.0f) { auto mat = std::make_shared<pbr_material>("emissive"); mat->set_base_color(glm::vec4(color, 1.0f)); mat->set_emissive(color); mat->set_emissive_strength(intensity); return mat; }` | color: const glm::vec3&, mat: float intensity = 1.0f) { auto = std::make_shared<pbr_material>("emissive"); mat->set_base_color(glm::vec4(color, intensity: 1.0f)); mat->set_emissive(color); mat->set_emissive_strength( | `std::shared_ptr<pbr_material>` | 创建发光材质 |
| `mat->set_emissive(color)` | color: color | `mat->` | 未提供说明 |
| `mat->set_emissive_strength(intensity)` | intensity: intensity | `mat->` | 未提供说明 |
| `static std::shared_ptr<pbr_material> create_transparent(const glm::vec3& color, float opacity = 0.5f) { auto mat = std::make_shared<pbr_material>("transparent"); mat->set_base_color(glm::vec4(color, opacity)); mat->set_opacity(opacity); return mat; }` | color: const glm::vec3&, mat: float opacity = 0.5f) { auto = std::make_shared<pbr_material>("transparent"); mat->set_base_color(glm::vec4(color, opacity: opacity)); mat->set_opacity( | `std::shared_ptr<pbr_material>` | 创建透明材质 |
| `mat->set_base_color(glm::vec4(color, opacity))` | glm::vec4(color, opacity): glm::vec4(color, opacity) | `mat->` | 未提供说明 |
| `mat->set_opacity(opacity)` | opacity: opacity | `mat->` | 未提供说明 |
| `static std::shared_ptr<pbr_material> create_subsurface(const glm::vec3& color) { auto mat = std::make_shared<pbr_material>("subsurface"); mat->set_base_color(glm::vec4(color, 1.0f)); mat->set_param("subsurface", 0.5f); mat->set_param("subsurface_color", color); return mat; }` | mat: const glm::vec3& color) { auto = std::make_shared<pbr_material>("subsurface"); mat->set_base_color(glm::vec4(color, color: 1.0f)); mat->set_param("subsurface", 0.5f); mat->set_param("subsurface_color", | `std::shared_ptr<pbr_material>` | 创建次表面散射材质 |
| `mat->set_param("subsurface", 0.5f)` | "subsurface": "subsurface", f: 0.5 | `mat->` | 未提供说明 |
| `mat->set_param("subsurface_color", color)` | "subsurface_color": "subsurface_color", color: color | `mat->` | 未提供说明 |
| `static std::shared_ptr<pbr_material> from_data(const asset::material_data& data) { auto mat = std::make_shared<pbr_material>(data.name); mat->from_material_data(data); return mat; }` | mat: const asset::material_data& data) { auto = std::make_shared<pbr_material>(data.name); mat->from_material_data(data | `std::shared_ptr<pbr_material>` | 从asset::material_data创建 |
| `mat->from_material_data(data)` | data: data | `mat->` | 未提供说明 |
| `bool equals(const material_base& other) const override { if (get_type_name() != other.get_type_name()) return false; const auto& pbr_other = static_cast<const pbr_material&>(other); return material_base::equals(other) && workflow_ == pbr_other.workflow_ && get_base_color() == pbr_other.get_base_color() && get_metallic() == pbr_other.get_metallic() && get_roughness() == pbr_other.get_roughness(); }` | const material_base& other) const override { if (get_type_name() != other.get_type_name()) return false; const auto& pbr_other = static_cast<const pbr_material&>(other); return material_base::equals(other) && workflow_ == pbr_other.workflow_ && get_base_color() == pbr_other.get_base_color() && get_metallic() == pbr_other.get_metallic() && get_roughness() =: const material_base& other) const override { if (get_type_name() != other.get_type_name()) return false; const auto& pbr_other = static_cast<const pbr_material&>(other); return material_base::equals(other) && workflow_ == pbr_other.workflow_ && get_base_color() == pbr_other.get_base_color() && get_metallic() == pbr_other.get_metallic() && get_roughness() = = pbr_other.get_roughness( | `bool` | 比较 |
| `return material_base::equals(other) && workflow_ == pbr_other.workflow_ && get_base_color() == pbr_other.get_base_color() && get_metallic() == pbr_other.get_metallic() && get_roughness() == pbr_other.get_roughness()` | other) && workflow_ == pbr_other.workflow_ && get_base_color() == pbr_other.get_base_color() && get_metallic() == pbr_other.get_metallic() && get_roughness() =: other) && workflow_ == pbr_other.workflow_ && get_base_color() == pbr_other.get_base_color() && get_metallic() == pbr_other.get_metallic() && get_roughness() = = pbr_other.get_roughness( | `return` | 未提供说明 |
| `private: void setup_default_params() { set_param("base_color_factor", glm::vec4(1.0f, 1.0f, 1.0f, 1.0f)); set_param("metallic_factor", 0.0f); set_param("roughness_factor", 0.5f); set_param("normal_scale", 1.0f); set_param("occlusion_strength", 1.0f); set_param("emissive_factor", glm::vec3(0.0f)); set_param("emissive_strength", 1.0f); set_param("alpha_cutoff", 0.5f); set_param("opacity", 1.0f); set_param("clearcoat", 0.0f); set_param("clearcoat_roughness", 0.0f); set_param("sheen", 0.0f); set_param("anisotropy", 0.0f); set_param("subsurface", 0.0f); set_param("subsurface_color", glm::vec3(1.0f)); }` | ) { set_param("base_color_factor": ) { set_param("base_color_factor", glm::vec4(1.0f, 1.0f, 1.0f, 1.0f)); set_param("metallic_factor": glm::vec4(1.0f, 1.0f, 1.0f, 1.0f)); set_param("metallic_factor", 0.0f); set_param("roughness_factor": 0.0f); set_param("roughness_factor", 0.5f); set_param("normal_scale": 0.5f); set_param("normal_scale", 1.0f); set_param("occlusion_strength": 1.0f); set_param("occlusion_strength", 1.0f); set_param("emissive_factor": 1.0f); set_param("emissive_factor", glm::vec3(0.0f)); set_param("emissive_strength": glm::vec3(0.0f)); set_param("emissive_strength", 1.0f); set_param("alpha_cutoff": 1.0f); set_param("alpha_cutoff", 0.5f); set_param("opacity": 0.5f); set_param("opacity", 1.0f); set_param("clearcoat": 1.0f); set_param("clearcoat", 0.0f); set_param("clearcoat_roughness": 0.0f); set_param("clearcoat_roughness", 0.0f); set_param("sheen": 0.0f); set_param("sheen", 0.0f); set_param("anisotropy": 0.0f); set_param("anisotropy", 0.0f); set_param("subsurface": 0.0f); set_param("subsurface", 0.0f); set_param("subsurface_color": 0.0f); set_param("subsurface_color", glm::vec3(1.0f): glm::vec3(1.0f) | `private: void` | 设置默认参数 |
| `set_param("base_color_factor", glm::vec4(1.0f, 1.0f, 1.0f, 1.0f))` | "base_color_factor": "base_color_factor", glm::vec4(1.0f, 1.0f, 1.0f, 1.0f): glm::vec4(1.0f, 1.0f, 1.0f, 1.0f) | `构造` | 未提供说明 |
| `set_param("metallic_factor", 0.0f)` | "metallic_factor": "metallic_factor", f: 0.0 | `构造` | 未提供说明 |
| `set_param("roughness_factor", 0.5f)` | "roughness_factor": "roughness_factor", f: 0.5 | `构造` | 未提供说明 |
| `set_param("normal_scale", 1.0f)` | "normal_scale": "normal_scale", f: 1.0 | `构造` | 未提供说明 |
| `set_param("occlusion_strength", 1.0f)` | "occlusion_strength": "occlusion_strength", f: 1.0 | `构造` | 未提供说明 |
| `set_param("emissive_factor", glm::vec3(0.0f))` | "emissive_factor": "emissive_factor", glm::vec3(0.0f): glm::vec3(0.0f) | `构造` | 未提供说明 |
| `set_param("emissive_strength", 1.0f)` | "emissive_strength": "emissive_strength", f: 1.0 | `构造` | 未提供说明 |
| `set_param("alpha_cutoff", 0.5f)` | "alpha_cutoff": "alpha_cutoff", f: 0.5 | `构造` | 未提供说明 |
| `set_param("opacity", 1.0f)` | "opacity": "opacity", f: 1.0 | `构造` | 未提供说明 |
| `set_param("clearcoat", 0.0f)` | "clearcoat": "clearcoat", f: 0.0 | `构造` | 未提供说明 |
| `set_param("clearcoat_roughness", 0.0f)` | "clearcoat_roughness": "clearcoat_roughness", f: 0.0 | `构造` | 未提供说明 |
| `set_param("sheen", 0.0f)` | "sheen": "sheen", f: 0.0 | `构造` | 未提供说明 |
| `set_param("anisotropy", 0.0f)` | "anisotropy": "anisotropy", f: 0.0 | `构造` | 未提供说明 |
| `set_param("subsurface", 0.0f)` | "subsurface": "subsurface", f: 0.0 | `构造` | 未提供说明 |
| `set_param("subsurface_color", glm::vec3(1.0f))` | "subsurface_color": "subsurface_color", glm::vec3(1.0f): glm::vec3(1.0f) | `构造` | 未提供说明 |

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

