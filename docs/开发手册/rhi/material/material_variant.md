# material_variant

> 模块文件：`include/rhi/material/material_variant.h`（声明） / 无独立 `.cpp`
> 职责：定义 material_variant_config、material_variant_manager、material_with_variants 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/material/material_variant.h` 的职责是：定义 material_variant_config、material_variant_manager、material_with_variants 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `material_variant_config` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `material_variant_manager` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `material_with_variants` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/material/material_variant.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../shader_variant.h` | 由源码声明引入 |
| `#include` | `material_base.h` | 由源码声明引入 |
| `#include` | `pbr_material.h` | 由源码声明引入 |
| `#include` | `../device.h` | 由源码声明引入 |
| `#include` | `../resources.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `material_variant_feature`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `none` | `0` | 未提供说明 |
| `normal_map` | `1 << 0` | 未提供说明 |
| `roughness_map` | `1 << 1` | 未提供说明 |
| `metallic_map` | `1 << 2` | 未提供说明 |
| `occlusion_map` | `1 << 3` | 未提供说明 |
| `emissive_map` | `1 << 4` | 未提供说明 |
| `base_color_map` | `1 << 5` | 未提供说明 |
| `alpha_test` | `1 << 6` | 未提供说明 |
| `double_sided` | `1 << 7` | 未提供说明 |
| `all_maps` | `normal_map | roughness_map | metallic_map | occlusion_map | emissive_map | base_color_map` | 未提供说明 |
| `all` | `all_maps | alpha_test | double_sided` | 未提供说明 |

### `struct material_variant_config`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `features` | `material_variant_feature` | `material_variant_feature::none` | 未提供说明 |
| `alpha_mode` | `std::string` | `"OPAQUE"` | 未提供说明 |

### `class material_variant_manager`

无公开字段。

### `class material_with_variants`

无公开字段。

## 4. API 参考

### `material_variant_config`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `shader_variant_key to_shader_key() const` | 无 | `shader_variant_key` | 未提供说明 |
| `static material_variant_config from_material(const pbr_material& mat)` | mat: const pbr_material& | `material_variant_config` | 未提供说明 |
| `shader_variant_key to_shader_key() const { shader_variant_key key; if (has_feature(features, material_variant_feature::normal_map)) { key.set_keyword("USE_NORMAL_MAP", "1"); } if (has_feature(features, material_variant_feature::roughness_map)) { key.set_keyword("USE_ROUGHNESS_MAP", "1"); } if (has_feature(features, material_variant_feature::metallic_map)) { key.set_keyword("USE_METALLIC_MAP", "1"); } if (has_feature(features, material_variant_feature::occlusion_map)) { key.set_keyword("USE_OCCLUSION_MAP", "1"); } if (has_feature(features, material_variant_feature::emissive_map)) { key.set_keyword("USE_EMISSIVE_MAP", "1"); } if (has_feature(features, material_variant_feature::base_color_map)) { key.set_keyword("USE_BASE_COLOR_MAP", "1"); } if (has_feature(features, material_variant_feature::alpha_test)) { key.set_keyword("USE_ALPHA_TEST", "1"); } if (has_feature(features, material_variant_feature::double_sided)) { key.set_keyword("USE_DOUBLE_SIDED", "1"); } key.set_keyword("ALPHA_MODE", alpha_mode); return key; }` | ) const { shader_variant_key key; if (has_feature(features, material_variant_feature::normal_map)) { key.set_keyword("USE_NORMAL_MAP": ) const { shader_variant_key key; if (has_feature(features, material_variant_feature::normal_map)) { key.set_keyword("USE_NORMAL_MAP", "1"); } if (has_feature(features, material_variant_feature::roughness_map)) { key.set_keyword("USE_ROUGHNESS_MAP": "1"); } if (has_feature(features, material_variant_feature::roughness_map)) { key.set_keyword("USE_ROUGHNESS_MAP", "1"); } if (has_feature(features, material_variant_feature::metallic_map)) { key.set_keyword("USE_METALLIC_MAP": "1"); } if (has_feature(features, material_variant_feature::metallic_map)) { key.set_keyword("USE_METALLIC_MAP", "1"); } if (has_feature(features, material_variant_feature::occlusion_map)) { key.set_keyword("USE_OCCLUSION_MAP": "1"); } if (has_feature(features, material_variant_feature::occlusion_map)) { key.set_keyword("USE_OCCLUSION_MAP", "1"); } if (has_feature(features, material_variant_feature::emissive_map)) { key.set_keyword("USE_EMISSIVE_MAP": "1"); } if (has_feature(features, material_variant_feature::emissive_map)) { key.set_keyword("USE_EMISSIVE_MAP", "1"); } if (has_feature(features, material_variant_feature::base_color_map)) { key.set_keyword("USE_BASE_COLOR_MAP": "1"); } if (has_feature(features, material_variant_feature::base_color_map)) { key.set_keyword("USE_BASE_COLOR_MAP", "1"); } if (has_feature(features, material_variant_feature::alpha_test)) { key.set_keyword("USE_ALPHA_TEST": "1"); } if (has_feature(features, material_variant_feature::alpha_test)) { key.set_keyword("USE_ALPHA_TEST", "1"); } if (has_feature(features, material_variant_feature::double_sided)) { key.set_keyword("USE_DOUBLE_SIDED": "1"); } if (has_feature(features, material_variant_feature::double_sided)) { key.set_keyword("USE_DOUBLE_SIDED", "1"); } key.set_keyword("ALPHA_MODE": "1"); } key.set_keyword("ALPHA_MODE", alpha_mode: alpha_mode | `shader_variant_key` | 未提供说明 |
| `key.set_keyword("USE_NORMAL_MAP", "1")` | "USE_NORMAL_MAP": "USE_NORMAL_MAP", "1": "1" | `key.` | 未提供说明 |
| `key.set_keyword("USE_ROUGHNESS_MAP", "1")` | "USE_ROUGHNESS_MAP": "USE_ROUGHNESS_MAP", "1": "1" | `key.` | 未提供说明 |
| `key.set_keyword("USE_METALLIC_MAP", "1")` | "USE_METALLIC_MAP": "USE_METALLIC_MAP", "1": "1" | `key.` | 未提供说明 |
| `key.set_keyword("USE_OCCLUSION_MAP", "1")` | "USE_OCCLUSION_MAP": "USE_OCCLUSION_MAP", "1": "1" | `key.` | 未提供说明 |
| `key.set_keyword("USE_EMISSIVE_MAP", "1")` | "USE_EMISSIVE_MAP": "USE_EMISSIVE_MAP", "1": "1" | `key.` | 未提供说明 |
| `key.set_keyword("USE_BASE_COLOR_MAP", "1")` | "USE_BASE_COLOR_MAP": "USE_BASE_COLOR_MAP", "1": "1" | `key.` | 未提供说明 |
| `key.set_keyword("USE_ALPHA_TEST", "1")` | "USE_ALPHA_TEST": "USE_ALPHA_TEST", "1": "1" | `key.` | 未提供说明 |
| `key.set_keyword("USE_DOUBLE_SIDED", "1")` | "USE_DOUBLE_SIDED": "USE_DOUBLE_SIDED", "1": "1" | `key.` | 未提供说明 |
| `key.set_keyword("ALPHA_MODE", alpha_mode)` | "ALPHA_MODE": "ALPHA_MODE", alpha_mode: alpha_mode | `key.` | 未提供说明 |
| `static material_variant_config from_material(const pbr_material& mat) { material_variant_config config; if (mat.has_texture(texture_slot::normal)) { config.features \|= material_variant_feature::normal_map; } if (mat.has_texture(texture_slot::metallic_roughness)) { config.features \|= material_variant_feature::roughness_map; config.features \|= material_variant_feature::metallic_map; } if (mat.has_texture(texture_slot::occlusion)) { config.features \|= material_variant_feature::occlusion_map; } if (mat.has_texture(texture_slot::emissive)) { config.features \|= material_variant_feature::emissive_map; } if (mat.has_texture(texture_slot::base_color)) { config.features \|= material_variant_feature::base_color_map; } if (mat.is_two_sided()) { config.features \|= material_variant_feature::double_sided; } float alpha_cutoff = mat.get_alpha_cutoff(); if (alpha_cutoff > 0.0f && alpha_cutoff < 1.0f) { config.features \|= material_variant_feature::alpha_test; config.alpha_mode = "MASK"; } else if (mat.get_base_color().a < 1.0f) { config.alpha_mode = "BLEND"; } return config; }` | alpha_mode: const pbr_material& mat) { material_variant_config config; if (mat.has_texture(texture_slot::normal)) { config.features \|= material_variant_feature::normal_map; } if (mat.has_texture(texture_slot::metallic_roughness)) { config.features \|= material_variant_feature::roughness_map; config.features \|= material_variant_feature::metallic_map; } if (mat.has_texture(texture_slot::occlusion)) { config.features \|= material_variant_feature::occlusion_map; } if (mat.has_texture(texture_slot::emissive)) { config.features \|= material_variant_feature::emissive_map; } if (mat.has_texture(texture_slot::base_color)) { config.features \|= material_variant_feature::base_color_map; } if (mat.is_two_sided()) { config.features \|= material_variant_feature::double_sided; } float alpha_cutoff = mat.get_alpha_cutoff(); if (alpha_cutoff > 0.0f && alpha_cutoff < 1.0f) { config.features \|= material_variant_feature::alpha_test; config. = "MASK"; } else if (mat.get_base_color().a < 1.0f | `material_variant_config` | 未提供说明 |
| `float alpha_cutoff = mat.get_alpha_cutoff()` | 无 | `float alpha_cutoff = mat.` | 未提供说明 |

### `material_variant_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void initialize(std::shared_ptr<device> dev, const std::string& shader_source = "")` | dev: std::shared_ptr<device>, shader_source: const std::string& = "" | `void` | 未提供说明 |
| `; auto collection = std::make_shared<shader_variant_collection>( source, def, compile_func); variant_collections_[material_name] = collection; print(MES::_log, "<Material_Variant_Manager> 创建材质变体集合: " + material_name); return collection; } shader* get_shader_for_material( const std::string& material_name, const material_variant_config& config)` | source: source, def: def, variant_collections_: compile_func); variant_collections_[material_name] = collection; print(MES::_log, material_name: "<Material_Variant_Manager> 创建材质变体集合: " + material_name); return collection; } shader* get_shader_for_material( const std::string&, config: const material_variant_config& | `; auto collection =` | 未提供说明 |
| `std::shared_ptr<shader_variant_collection> get_collection(const std::string& material_name) const` | material_name: const std::string& | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |
| `void remove_material_collection(const std::string& material_name)` | material_name: const std::string& | `void` | 未提供说明 |
| `const shader_variant_definition& get_default_definition() const` | 无 | `const shader_variant_definition&` | 未提供说明 |
| `shader_variant_definition create_default_definition()` | 无 | `shader_variant_definition` | 未提供说明 |
| `public: static material_variant_manager& get_instance() { static material_variant_manager instance; return instance; }` | 无 | `public: static material_variant_manager&` | 未提供说明 |
| `void initialize(std::shared_ptr<device> dev, const std::string& shader_source = "") { device_ = dev; if (!shader_source.empty()) { default_shader_source_ = shader_source; } default_definition_ = create_default_definition(); print(MES::_inf, "<Material_Variant_Manager> 初始化完成"); }` | dev: std::shared_ptr<device>, default_definition_: const std::string& shader_source = "") { device_ = dev; if (!shader_source.empty()) { default_shader_source_ = shader_source; } = create_default_definition(); print(MES::_inf, "<Material_Variant_Manager> 初始化完成": "<Material_Variant_Manager> 初始化完成" | `void` | 未提供说明 |
| `print(MES::_inf, "<Material_Variant_Manager> 初始化完成")` | _inf: MES::, "<Material_Variant_Manager> 初始化完成": "<Material_Variant_Manager> 初始化完成" | `构造` | 未提供说明 |
| `void shutdown() { variant_collections_.clear(); device_.reset(); print(MES::_inf, "<Material_Variant_Manager> 关闭"); }` | _inf: ) { variant_collections_.clear(); device_.reset(); print(MES::, "<Material_Variant_Manager> 关闭": "<Material_Variant_Manager> 关闭" | `void` | 未提供说明 |
| `variant_collections_.clear()` | 无 | `variant_collections_.` | 未提供说明 |
| `device_.reset()` | 无 | `device_.` | 未提供说明 |
| `print(MES::_inf, "<Material_Variant_Manager> 关闭")` | _inf: MES::, "<Material_Variant_Manager> 关闭": "<Material_Variant_Manager> 关闭" | `构造` | 未提供说明 |
| `std::shared_ptr<shader_variant_collection> get_or_create_collection( const std::string& material_name, const std::string& shader_source = "", const shader_variant_definition& definition = shader_variant_definition()) { std::string source = shader_source.empty() ? default_shader_source_ : shader_source; if (source.empty()) { print(MES::_err, "<Material_Variant_Manager> 着色器源码为空"); return nullptr; } auto it = variant_collections_.find(material_name); if (it != variant_collections_.end()) { return it->second; } const shader_variant_definition& def = (definition.keywords.empty()) ? default_definition_ : definition; auto compile_func = [this](const std::string& src, const std::vector<std::string>& defs) -> std::unique_ptr<shader> { if (!device_) return nullptr; return compile_shader_with_defines(src, defs); }; auto collection = std::make_shared<shader_variant_collection>( source, def, compile_func); variant_collections_[material_name] = collection; print(MES::_log, "<Material_Variant_Manager> 创建材质变体集合: " + material_name); return collection; }` | material_name: const std::string&, shader_source: const std::string& = "", source: const shader_variant_definition& definition = shader_variant_definition()) { std::string = shader_source.empty() ? default_shader_source_ : shader_source; if (source.empty()) { print(MES::_err, variant_collections_: "<Material_Variant_Manager> 着色器源码为空"); return nullptr; } auto it = variant_collections_.find(material_name); if (it != variant_collections_.end()) { return it->second; } const shader_variant_definition& def = (definition.keywords.empty()) ? default_definition_ : definition; auto compile_func = [this](const std::string& src, const std::vector<std::string>& defs) -> std::unique_ptr<shader> { if (!device_) return nullptr; return compile_shader_with_defines(src, defs); }; auto collection = std::make_shared<shader_variant_collection>( source, def, compile_func); variant_collections_[material_name] = collection; print(MES::_log, "<Material_Variant_Manager> 创建材质变体集合: " + material_name | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |
| `print(MES::_err, "<Material_Variant_Manager> 着色器源码为空")` | _err: MES::, "<Material_Variant_Manager> 着色器源码为空": "<Material_Variant_Manager> 着色器源码为空" | `构造` | 未提供说明 |
| `auto it = variant_collections_.find(material_name)` | material_name: material_name | `auto it = variant_collections_.` | 未提供说明 |
| `return compile_shader_with_defines(src, defs)` | src: src, defs: defs | `return` | 未提供说明 |
| `print(MES::_log, "<Material_Variant_Manager> 创建材质变体集合: " + material_name)` | _log: MES::, material_name: "<Material_Variant_Manager> 创建材质变体集合: " + | `构造` | 未提供说明 |
| `shader* get_shader_for_material( const std::string& material_name, const material_variant_config& config) { auto it = variant_collections_.find(material_name); if (it == variant_collections_.end()) { print(MES::_war, "<Material_Variant_Manager> 未找到材质变体集合: " + material_name); return nullptr; } shader_variant_key key = config.to_shader_key(); return it->second->get_or_compile(key); }` | material_name: const std::string&, const material_variant_config& config) { auto it = variant_collections_.find(material_name); if (it =: const material_variant_config& config) { auto it = variant_collections_.find(material_name); if (it = = variant_collections_.end()) { print(MES::_war, key: "<Material_Variant_Manager> 未找到材质变体集合: " + material_name); return nullptr; } shader_variant_key = config.to_shader_key(); return it->second->get_or_compile(key | `shader*` | 未提供说明 |
| `print(MES::_war, "<Material_Variant_Manager> 未找到材质变体集合: " + material_name)` | _war: MES::, material_name: "<Material_Variant_Manager> 未找到材质变体集合: " + | `构造` | 未提供说明 |
| `shader_variant_key key = config.to_shader_key()` | 无 | `shader_variant_key key = config.` | 未提供说明 |
| `return it->second->get_or_compile(key)` | key: key | `return it->second->` | 未提供说明 |
| `std::shared_ptr<shader_variant_collection> get_collection(const std::string& material_name) const { auto it = variant_collections_.find(material_name); return it != variant_collections_.end() ? it->second : nullptr; }` | const std::string& material_name) const { auto it = variant_collections_.find(material_name); return it !: const std::string& material_name) const { auto it = variant_collections_.find(material_name); return it ! = variant_collections_.end( | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |
| `shader* get_shader_for_material( const std::string& material_name, const pbr_material& mat) { material_variant_config config = material_variant_config::from_material(mat); return get_shader_for_material(material_name, config); }` | material_name: const std::string&, config: const pbr_material& mat) { material_variant_config = material_variant_config::from_material(mat); return get_shader_for_material(material_name, config: config | `shader*` | 未提供说明 |
| `material_variant_config config = material_variant_config::from_material(mat)` | mat: mat | `material_variant_config config =` | 未提供说明 |
| `return get_shader_for_material(material_name, config)` | material_name: material_name, config: config | `return` | 未提供说明 |
| `void remove_material_collection(const std::string& material_name) { variant_collections_.erase(material_name); print(MES::_log, "<Material_Variant_Manager> 移除材质变体集合: " + material_name); }` | _log: const std::string& material_name) { variant_collections_.erase(material_name); print(MES::, material_name: "<Material_Variant_Manager> 移除材质变体集合: " + | `void` | 未提供说明 |
| `variant_collections_.erase(material_name)` | material_name: material_name | `variant_collections_.` | 未提供说明 |
| `print(MES::_log, "<Material_Variant_Manager> 移除材质变体集合: " + material_name)` | _log: MES::, material_name: "<Material_Variant_Manager> 移除材质变体集合: " + | `构造` | 未提供说明 |
| `void clear_all_collections() { variant_collections_.clear(); print(MES::_log, "<Material_Variant_Manager> 清空所有材质变体集合"); }` | _log: ) { variant_collections_.clear(); print(MES::, "<Material_Variant_Manager> 清空所有材质变体集合": "<Material_Variant_Manager> 清空所有材质变体集合" | `void` | 未提供说明 |
| `print(MES::_log, "<Material_Variant_Manager> 清空所有材质变体集合")` | _log: MES::, "<Material_Variant_Manager> 清空所有材质变体集合": "<Material_Variant_Manager> 清空所有材质变体集合" | `构造` | 未提供说明 |
| `size_t get_collection_count() const { return variant_collections_.size(); }` | ) const { return variant_collections_.size(: ) const { return variant_collections_.size( | `size_t` | 未提供说明 |
| `return variant_collections_.size()` | 无 | `return variant_collections_.` | 未提供说明 |
| `size_t get_total_cached_shader_count() const { size_t total = 0; for (const auto& [name, collection] : variant_collections_) { total += collection->get_cached_count(); } return total; }` | ) const { size_t total = 0; for (const auto& [name, collection] : variant_collections_) { total +: ) const { size_t total = 0; for (const auto& [name, collection] : variant_collections_) { total + = collection->get_cached_count( | `size_t` | 未提供说明 |
| `total += collection->get_cached_count()` | 无 | `total += collection->` | 未提供说明 |
| `void set_default_shader_source(const std::string& source) { default_shader_source_ = source; }` | source: const std::string& | `void` | 未提供说明 |
| `private: material_variant_manager() = default` | 无 | `private:` | 未提供说明 |
| `~material_variant_manager() = default` | 无 | `析构` | 未提供说明 |
| `std::unique_ptr<shader> compile_shader_with_defines( const std::string& source, const std::vector<std::string>& defines) { if (!device_) { print(MES::_err, "<Material_Variant_Manager> 设备未初始化"); return nullptr; } std::string modified_source = inject_defines(source, defines); try { return device_->create_shader(modified_source, "main"); } catch (const std::exception& e) { print(MES::_err, "<Material_Variant_Manager> 着色器编译失败: " + std::string(e.what())); return nullptr; } }` | source: const std::string&, _err: const std::vector<std::string>& defines) { if (!device_) { print(MES::, modified_source: "<Material_Variant_Manager> 设备未初始化"); return nullptr; } std::string = inject_defines(source, defines); try { return device_->create_shader(modified_source, "main"); } catch (const std::exception& e) { print(MES::_err, "<Material_Variant_Manager> 着色器编译失败: " + std::string(e.what()): defines); try { return device_->create_shader(modified_source, "main"); } catch (const std::exception& e) { print(MES::_err, "<Material_Variant_Manager> 着色器编译失败: " + std::string(e.what()) | `std::unique_ptr<shader>` | 未提供说明 |
| `print(MES::_err, "<Material_Variant_Manager> 设备未初始化")` | _err: MES::, "<Material_Variant_Manager> 设备未初始化": "<Material_Variant_Manager> 设备未初始化" | `构造` | 未提供说明 |
| `std::string modified_source = inject_defines(source, defines)` | source: source, defines: defines | `std::string modified_source =` | 未提供说明 |
| `return device_->create_shader(modified_source, "main")` | modified_source: modified_source, "main": "main" | `return device_->` | 未提供说明 |
| `print(MES::_err, "<Material_Variant_Manager> 着色器编译失败: " + std::string(e.what()))` | _err: MES::, "<Material_Variant_Manager> 着色器编译失败: " + std::string(e.what()): "<Material_Variant_Manager> 着色器编译失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `std::string inject_defines(const std::string& source, const std::vector<std::string>& defines) { if (defines.empty()) { return source; } std::string define_block; for (const auto& def : defines) { define_block += def + "\n"; } size_t version_pos = source.find("#version"); if (version_pos == std::string::npos) { return define_block + source; } size_t version_end = source.find('\n', version_pos); if (version_end == std::string::npos) { return source + "\n" + define_block; } std::string version_line = source.substr(version_pos, version_end - version_pos + 1); std::string rest_of_source = source.substr(version_end + 1); return version_line + "\n" + define_block + rest_of_source; }` | source: const std::string&, version_end: const std::vector<std::string>& defines) { if (defines.empty()) { return source; } std::string define_block; for (const auto& def : defines) { define_block += def + "\n"; } size_t version_pos = source.find("#version"); if (version_pos == std::string::npos) { return define_block + source; } size_t = source.find('\n', version_line: version_pos); if (version_end == std::string::npos) { return source + "\n" + define_block; } std::string = source.substr(version_pos, rest_of_source: version_end - version_pos + 1); std::string = source.substr(version_end + 1 | `std::string` | 未提供说明 |
| `size_t version_pos = source.find("#version")` | "#version": "#version" | `size_t version_pos = source.` | 未提供说明 |
| `size_t version_end = source.find('\n', version_pos)` | '\n': '\n', version_pos: version_pos | `size_t version_end = source.` | 未提供说明 |
| `std::string version_line = source.substr(version_pos, version_end - version_pos + 1)` | version_pos: version_pos, version_end - version_pos + 1: version_end - version_pos + 1 | `std::string version_line = source.` | 未提供说明 |
| `std::string rest_of_source = source.substr(version_end + 1)` | version_end + 1: version_end + 1 | `std::string rest_of_source = source.` | 未提供说明 |
| `shader_variant_definition create_default_definition() { shader_variant_definition def; def.name = "Material_Default"; def.add_bool_keyword("USE_BASE_COLOR_MAP", false, "基础颜色贴图") .add_bool_keyword("USE_NORMAL_MAP", false, "法线贴图") .add_bool_keyword("USE_ROUGHNESS_MAP", false, "粗糙度贴图") .add_bool_keyword("USE_METALLIC_MAP", false, "金属度贴图") .add_bool_keyword("USE_OCCLUSION_MAP", false, "遮挡贴图") .add_bool_keyword("USE_EMISSIVE_MAP", false, "自发光贴图") .add_bool_keyword("USE_ALPHA_TEST", false, "Alpha测试") .add_enum_keyword("ALPHA_MODE", {"OPAQUE", "MASK", "BLEND"}, "OPAQUE", "Alpha模式") .add_bool_keyword("USE_DOUBLE_SIDED", false, "双面渲染"); return def; }` | name: ) { shader_variant_definition def; def. = "Material_Default"; def.add_bool_keyword("USE_BASE_COLOR_MAP", false: false, "基础颜色贴图") .add_bool_keyword("USE_NORMAL_MAP": "基础颜色贴图") .add_bool_keyword("USE_NORMAL_MAP", false: false, "法线贴图") .add_bool_keyword("USE_ROUGHNESS_MAP": "法线贴图") .add_bool_keyword("USE_ROUGHNESS_MAP", false: false, "粗糙度贴图") .add_bool_keyword("USE_METALLIC_MAP": "粗糙度贴图") .add_bool_keyword("USE_METALLIC_MAP", false: false, "金属度贴图") .add_bool_keyword("USE_OCCLUSION_MAP": "金属度贴图") .add_bool_keyword("USE_OCCLUSION_MAP", false: false, "遮挡贴图") .add_bool_keyword("USE_EMISSIVE_MAP": "遮挡贴图") .add_bool_keyword("USE_EMISSIVE_MAP", false: false, "自发光贴图") .add_bool_keyword("USE_ALPHA_TEST": "自发光贴图") .add_bool_keyword("USE_ALPHA_TEST", false: false, "Alpha测试") .add_enum_keyword("ALPHA_MODE": "Alpha测试") .add_enum_keyword("ALPHA_MODE", {"OPAQUE": {"OPAQUE", "MASK": "MASK", "BLEND"}: "BLEND"}, "OPAQUE": "OPAQUE", "Alpha模式") .add_bool_keyword("USE_DOUBLE_SIDED": "Alpha模式") .add_bool_keyword("USE_DOUBLE_SIDED", false: false, "双面渲染": "双面渲染" | `shader_variant_definition` | 未提供说明 |
| `, "OPAQUE", "Alpha模式") .add_bool_keyword("USE_DOUBLE_SIDED", false, "双面渲染")` | "USE_DOUBLE_SIDED": "USE_DOUBLE_SIDED", false: false, "双面渲染": "双面渲染" | `, "OPAQUE", "Alpha模式") .` | 未提供说明 |

### `material_with_variants`

继承关系：`public pbr_material`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `material_with_variants(const std::string& name = "unnamed") : pbr_material(name), current_variant_key_()` | name: const std::string& = "unnamed") : pbr_material(name), current_variant_key_( | `构造` | 未提供说明 |
| `~material_with_variants() override = default; bool initialize_with_variants(std::shared_ptr<device> dev, const std::string& shader_source = "")` | 无 | `析构` | 未提供说明 |
| `bool has_variant_feature(material_variant_feature feature) const` | feature: material_variant_feature | `bool` | 未提供说明 |
| `cloned->set_roughness(get_roughness()); cloned->set_emissive(get_emissive()); cloned->set_alpha_cutoff(get_alpha_cutoff()); cloned->set_normal_scale(get_normal_scale()); cloned->set_occlusion_strength(get_occlusion_strength()); cloned->set_emissive_strength(get_emissive_strength()); cloned->set_two_sided(is_two_sided()); cloned->current_features_ = current_features_; cloned->current_alpha_mode_ = current_alpha_mode_; cloned->current_variant_key_ = current_variant_key_; for (const auto& [slot, tex] : textures_)` | current_variant_key_: get_roughness()); cloned->set_emissive(get_emissive()); cloned->set_alpha_cutoff(get_alpha_cutoff()); cloned->set_normal_scale(get_normal_scale()); cloned->set_occlusion_strength(get_occlusion_strength()); cloned->set_emissive_strength(get_emissive_strength()); cloned->set_two_sided(is_two_sided()); cloned->current_features_ = current_features_; cloned->current_alpha_mode_ = current_alpha_mode_; cloned-> = current_variant_key_; for (const auto& [slot, tex] : textures_ | `cloned->` | 未提供说明 |
| `bool initialize_with_variants(std::shared_ptr<device> dev, const std::string& shader_source = "") { if (!pbr_material::initialize()) { return false; } auto& manager = material_variant_manager::get_instance(); if (!manager.get_or_create_collection(get_name(), shader_source)) { print(MES::_err, "<Material_With_Variants> 创建变体集合失败: " + get_name()); return false; } update_current_variant(); return true; }` | dev: std::shared_ptr<device>, manager: const std::string& shader_source = "") { if (!pbr_material::initialize()) { return false; } auto& = material_variant_manager::get_instance(); if (!manager.get_or_create_collection(get_name(), shader_source)) { print(MES::_err, "<Material_With_Variants> 创建变体集合失败: " + get_name()); return false; } update_current_variant(: "<Material_With_Variants> 创建变体集合失败: " + get_name()); return false; } update_current_variant( | `bool` | 未提供说明 |
| `auto& manager = material_variant_manager::get_instance()` | 无 | `auto& manager =` | 未提供说明 |
| `print(MES::_err, "<Material_With_Variants> 创建变体集合失败: " + get_name())` | _err: MES::, "<Material_With_Variants> 创建变体集合失败: " + get_name(): "<Material_With_Variants> 创建变体集合失败: " + get_name() | `构造` | 未提供说明 |
| `update_current_variant()` | 无 | `构造` | 未提供说明 |
| `void update_current_variant() { material_variant_config config = material_variant_config::from_material(*this); current_variant_key_ = config.to_shader_key(); }` | current_variant_key_: ) { material_variant_config config = material_variant_config::from_material(*this); = config.to_shader_key( | `void` | 未提供说明 |
| `material_variant_config config = material_variant_config::from_material(*this)` | this: * | `material_variant_config config =` | 未提供说明 |
| `current_variant_key_ = config.to_shader_key()` | 无 | `current_variant_key_ = config.` | 未提供说明 |
| `shader* get_current_shader() { auto& manager = material_variant_manager::get_instance(); auto collection = manager.get_collection(get_name()); if (!collection) { return nullptr; } return collection->get_or_compile(current_variant_key_); }` | collection: ) { auto& manager = material_variant_manager::get_instance(); auto = manager.get_collection(get_name()); if (!collection) { return nullptr; } return collection->get_or_compile(current_variant_key_ | `shader*` | 未提供说明 |
| `auto collection = manager.get_collection(get_name())` | get_name(): get_name() | `auto collection = manager.` | 未提供说明 |
| `return collection->get_or_compile(current_variant_key_)` | current_variant_key_: current_variant_key_ | `return collection->` | 未提供说明 |
| `void set_variant_feature(material_variant_feature feature, bool enabled) { if (enabled) { current_features_ \|= feature; } else { current_features_ = static_cast<material_variant_feature>( static_cast<uint32_t>(current_features_) & ~static_cast<uint32_t>(feature)); } update_variant_key_from_features(); }` | feature: material_variant_feature, current_features_: bool enabled) { if (enabled) { current_features_ \|= feature; } else { = static_cast<material_variant_feature>( static_cast<uint32_t>(current_features_) & ~static_cast<uint32_t>(feature)); } update_variant_key_from_features( | `void` | 未提供说明 |
| `update_variant_key_from_features()` | 无 | `构造` | 未提供说明 |
| `bool has_variant_feature(material_variant_feature feature) const { return has_feature(current_features_, feature); }` | current_features_: material_variant_feature feature) const { return has_feature(, feature: feature | `bool` | 未提供说明 |
| `return has_feature(current_features_, feature)` | current_features_: current_features_, feature: feature | `return` | 未提供说明 |
| `const shader_variant_key& get_current_variant_key() const { return current_variant_key_; }` | 无 | `const shader_variant_key&` | 未提供说明 |
| `void set_alpha_mode(const std::string& mode) { current_alpha_mode_ = mode; current_variant_key_.set_keyword("ALPHA_MODE", mode); }` | current_alpha_mode_: const std::string& mode) { = mode; current_variant_key_.set_keyword("ALPHA_MODE", mode: mode | `void` | 未提供说明 |
| `current_variant_key_.set_keyword("ALPHA_MODE", mode)` | "ALPHA_MODE": "ALPHA_MODE", mode: mode | `current_variant_key_.` | 未提供说明 |
| `const std::string& get_alpha_mode() const { return current_alpha_mode_; }` | 无 | `const std::string&` | 未提供说明 |
| `std::unique_ptr<material_base> clone(const std::string& new_name = "") const override { auto cloned = std::make_unique<material_with_variants>(new_name.empty() ? get_name() + "_clone" : new_name); cloned->set_base_color(get_base_color()); cloned->set_metallic(get_metallic()); cloned->set_roughness(get_roughness()); cloned->set_emissive(get_emissive()); cloned->set_alpha_cutoff(get_alpha_cutoff()); cloned->set_normal_scale(get_normal_scale()); cloned->set_occlusion_strength(get_occlusion_strength()); cloned->set_emissive_strength(get_emissive_strength()); cloned->set_two_sided(is_two_sided()); cloned->current_features_ = current_features_; cloned->current_alpha_mode_ = current_alpha_mode_; cloned->current_variant_key_ = current_variant_key_; for (const auto& [slot, tex] : textures_) { cloned->textures_[slot] = tex; } for (const auto& [slot, path] : texture_paths_) { cloned->texture_paths_[slot] = path; } return cloned; }` | textures_: const std::string& new_name = "") const override { auto cloned = std::make_unique<material_with_variants>(new_name.empty() ? get_name() + "_clone" : new_name); cloned->set_base_color(get_base_color()); cloned->set_metallic(get_metallic()); cloned->set_roughness(get_roughness()); cloned->set_emissive(get_emissive()); cloned->set_alpha_cutoff(get_alpha_cutoff()); cloned->set_normal_scale(get_normal_scale()); cloned->set_occlusion_strength(get_occlusion_strength()); cloned->set_emissive_strength(get_emissive_strength()); cloned->set_two_sided(is_two_sided()); cloned->current_features_ = current_features_; cloned->current_alpha_mode_ = current_alpha_mode_; cloned->current_variant_key_ = current_variant_key_; for (const auto& [slot, tex] : textures_) { cloned->textures_[slot] = tex; } for (const auto& [slot, path] : texture_paths_ | `std::unique_ptr<material_base>` | 未提供说明 |
| `cloned->set_base_color(get_base_color())` | get_base_color(): get_base_color() | `cloned->` | 未提供说明 |
| `cloned->set_metallic(get_metallic())` | get_metallic(): get_metallic() | `cloned->` | 未提供说明 |
| `cloned->set_roughness(get_roughness())` | get_roughness(): get_roughness() | `cloned->` | 未提供说明 |
| `cloned->set_emissive(get_emissive())` | get_emissive(): get_emissive() | `cloned->` | 未提供说明 |
| `cloned->set_alpha_cutoff(get_alpha_cutoff())` | get_alpha_cutoff(): get_alpha_cutoff() | `cloned->` | 未提供说明 |
| `cloned->set_normal_scale(get_normal_scale())` | get_normal_scale(): get_normal_scale() | `cloned->` | 未提供说明 |
| `cloned->set_occlusion_strength(get_occlusion_strength())` | get_occlusion_strength(): get_occlusion_strength() | `cloned->` | 未提供说明 |
| `cloned->set_emissive_strength(get_emissive_strength())` | get_emissive_strength(): get_emissive_strength() | `cloned->` | 未提供说明 |
| `cloned->set_two_sided(is_two_sided())` | is_two_sided(): is_two_sided() | `cloned->` | 未提供说明 |
| `private: void update_variant_key_from_features() { current_variant_key_.clear(); if (has_feature(current_features_, material_variant_feature::normal_map)) { current_variant_key_.set_keyword("USE_NORMAL_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::roughness_map)) { current_variant_key_.set_keyword("USE_ROUGHNESS_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::metallic_map)) { current_variant_key_.set_keyword("USE_METALLIC_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::occlusion_map)) { current_variant_key_.set_keyword("USE_OCCLUSION_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::emissive_map)) { current_variant_key_.set_keyword("USE_EMISSIVE_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::base_color_map)) { current_variant_key_.set_keyword("USE_BASE_COLOR_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::alpha_test)) { current_variant_key_.set_keyword("USE_ALPHA_TEST", "1"); } if (has_feature(current_features_, material_variant_feature::double_sided)) { current_variant_key_.set_keyword("USE_DOUBLE_SIDED", "1"); } current_variant_key_.set_keyword("ALPHA_MODE", current_alpha_mode_); }` | ) { current_variant_key_.clear(); if (has_feature(current_features_, material_variant_feature::normal_map)) { current_variant_key_.set_keyword("USE_NORMAL_MAP": ) { current_variant_key_.clear(); if (has_feature(current_features_, material_variant_feature::normal_map)) { current_variant_key_.set_keyword("USE_NORMAL_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::roughness_map)) { current_variant_key_.set_keyword("USE_ROUGHNESS_MAP": "1"); } if (has_feature(current_features_, material_variant_feature::roughness_map)) { current_variant_key_.set_keyword("USE_ROUGHNESS_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::metallic_map)) { current_variant_key_.set_keyword("USE_METALLIC_MAP": "1"); } if (has_feature(current_features_, material_variant_feature::metallic_map)) { current_variant_key_.set_keyword("USE_METALLIC_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::occlusion_map)) { current_variant_key_.set_keyword("USE_OCCLUSION_MAP": "1"); } if (has_feature(current_features_, material_variant_feature::occlusion_map)) { current_variant_key_.set_keyword("USE_OCCLUSION_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::emissive_map)) { current_variant_key_.set_keyword("USE_EMISSIVE_MAP": "1"); } if (has_feature(current_features_, material_variant_feature::emissive_map)) { current_variant_key_.set_keyword("USE_EMISSIVE_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::base_color_map)) { current_variant_key_.set_keyword("USE_BASE_COLOR_MAP": "1"); } if (has_feature(current_features_, material_variant_feature::base_color_map)) { current_variant_key_.set_keyword("USE_BASE_COLOR_MAP", "1"); } if (has_feature(current_features_, material_variant_feature::alpha_test)) { current_variant_key_.set_keyword("USE_ALPHA_TEST": "1"); } if (has_feature(current_features_, material_variant_feature::alpha_test)) { current_variant_key_.set_keyword("USE_ALPHA_TEST", "1"); } if (has_feature(current_features_, material_variant_feature::double_sided)) { current_variant_key_.set_keyword("USE_DOUBLE_SIDED": "1"); } if (has_feature(current_features_, material_variant_feature::double_sided)) { current_variant_key_.set_keyword("USE_DOUBLE_SIDED", "1"); } current_variant_key_.set_keyword("ALPHA_MODE": "1"); } current_variant_key_.set_keyword("ALPHA_MODE", current_alpha_mode_: current_alpha_mode_ | `private: void` | 未提供说明 |
| `current_variant_key_.clear()` | 无 | `current_variant_key_.` | 未提供说明 |
| `current_variant_key_.set_keyword("USE_NORMAL_MAP", "1")` | "USE_NORMAL_MAP": "USE_NORMAL_MAP", "1": "1" | `current_variant_key_.` | 未提供说明 |
| `current_variant_key_.set_keyword("USE_ROUGHNESS_MAP", "1")` | "USE_ROUGHNESS_MAP": "USE_ROUGHNESS_MAP", "1": "1" | `current_variant_key_.` | 未提供说明 |
| `current_variant_key_.set_keyword("USE_METALLIC_MAP", "1")` | "USE_METALLIC_MAP": "USE_METALLIC_MAP", "1": "1" | `current_variant_key_.` | 未提供说明 |
| `current_variant_key_.set_keyword("USE_OCCLUSION_MAP", "1")` | "USE_OCCLUSION_MAP": "USE_OCCLUSION_MAP", "1": "1" | `current_variant_key_.` | 未提供说明 |
| `current_variant_key_.set_keyword("USE_EMISSIVE_MAP", "1")` | "USE_EMISSIVE_MAP": "USE_EMISSIVE_MAP", "1": "1" | `current_variant_key_.` | 未提供说明 |
| `current_variant_key_.set_keyword("USE_BASE_COLOR_MAP", "1")` | "USE_BASE_COLOR_MAP": "USE_BASE_COLOR_MAP", "1": "1" | `current_variant_key_.` | 未提供说明 |
| `current_variant_key_.set_keyword("USE_ALPHA_TEST", "1")` | "USE_ALPHA_TEST": "USE_ALPHA_TEST", "1": "1" | `current_variant_key_.` | 未提供说明 |
| `current_variant_key_.set_keyword("USE_DOUBLE_SIDED", "1")` | "USE_DOUBLE_SIDED": "USE_DOUBLE_SIDED", "1": "1" | `current_variant_key_.` | 未提供说明 |
| `current_variant_key_.set_keyword("ALPHA_MODE", current_alpha_mode_)` | "ALPHA_MODE": "ALPHA_MODE", current_alpha_mode_: current_alpha_mode_ | `current_variant_key_.` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool has_feature(material_variant_feature features, material_variant_feature feature)` | features: material_variant_feature, feature: material_variant_feature | `bool` | 未提供说明 |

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

