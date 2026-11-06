# material_library

> 模块文件：`include/rhi/material/material_library.h`（声明） / 无独立 `.cpp`
> 职责：定义 material_entry、material_library、library_stats 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/material/material_library.h` 的职责是：定义 material_entry、material_library、library_stats 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `material_entry` | 材质库条目信息 | 具体后端或调用方按接口使用 |
| `material_library` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `library_stats` | 获取统计信息 | 具体后端或调用方按接口使用 |

设计要点：

- `material_entry`：材质库条目信息
- `library_stats`：获取统计信息

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/material/material_library.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `material_base.h` | 由源码声明引入 |
| `#include` | `pbr_material.h` | 由源码声明引入 |
| `#include` | `material_instance.h` | 由源码声明引入 |
| `#include` | `../asset/material_data.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `shared_mutex` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct material_entry`

材质库条目信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `material` | `std::shared_ptr<pbr_material>` | `见定义` | 材质对象 |
| `category` | `std::string` | `见定义` | 分类标签 |
| `description` | `std::string` | `见定义` | 描述 |
| `reference_count` | `size_t` | `0` | 外部引用计数 |
| `is_builtin` | `bool` | `false` | 是否内置材质 |

### `class material_library`

材质库

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `true` | `return` | `见定义` | 未提供说明 |
| `entry` | `material_entry` | `见定义` | 未提供说明 |
| `material` | `entry.` | `material` | 注册PBR材质 |
| `category` | `entry.` | `category` | 未提供说明 |
| `description` | `entry.` | `description` | 未提供说明 |
| `reference_count` | `entry.` | `0` | 未提供说明 |
| `is_builtin` | `entry.` | `true` | 未提供说明 |
| `entries_` | `entries_[name]` | `entry` | 未提供说明 |

### `struct library_stats`

获取统计信息

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `total_count` | `size_t` | `见定义` | 未提供说明 |
| `builtin_count` | `size_t` | `见定义` | 未提供说明 |
| `category_count` | `size_t` | `见定义` | 未提供说明 |

## 4. API 参考

### `material_library`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool register_material(std::shared_ptr<pbr_material> material, const std::string& category = "", const std::string& description = "") { if (!material) { print(MES::_err, "<MaterialLibrary> 注册材质失败：材质为空"); return false; } std::unique_lock lock(mutex_); const std::string& name = material->get_name(); if (entries_.find(name) != entries_.end()) { print(MES::_war, "<MaterialLibrary> 材质已存在，将替换: " + name); } material_entry entry; entry.material = material; entry.category = category; entry.description = description; entry.reference_count = 0; entry.is_builtin = false; entries_[name] = entry; print(MES::_inf, "<MaterialLibrary> 注册材质: " + name + " [" + material->get_type_name() + "]")` | material: std::shared_ptr<pbr_material>, category: const std::string& = "", description: const std::string& = "") { if (!material) { print(MES::_err, entries_: "<MaterialLibrary> 注册材质失败：材质为空"); return false; } std::unique_lock lock(mutex_); const std::string& name = material->get_name(); if (entries_.find(name) != entries_.end()) { print(MES::_war, "<MaterialLibrary> 材质已存在，将替换: " + name); } material_entry entry; entry.material = material; entry.category = category; entry.description = description; entry.reference_count = 0; entry.is_builtin = false; entries_[name] = entry; print(MES::_inf, "<MaterialLibrary> 注册材质: " + name + " [" + material->get_type_name() + "]" | `bool` | 注册PBR材质 |
| `} bool register_builtin(std::shared_ptr<pbr_material> material, const std::string& category = "builtin", const std::string& description = "") { if (!material) { print(MES::_err, "<MaterialLibrary> 注册内置材质失败：材质为空"); return false; }` | material: std::shared_ptr<pbr_material>, category: const std::string& = "builtin", description: const std::string& = "") { if (!material) { print(MES::_err, "<MaterialLibrary> 注册内置材质失败：材质为空": "<MaterialLibrary> 注册内置材质失败：材质为空" | `} bool` | 注册内置材质 |
| `std::unique_lock lock(mutex_); const std::string& name = material->get_name()` | name: mutex_); const std::string& = material->get_name( | `std::unique_lock` | 未提供说明 |
| `print(MES::_inf, "<MaterialLibrary> 注册内置材质: " + name + " [" + material->get_type_name() + "]"); return true; } std::shared_ptr<pbr_material> get_material(const std::string& name)` | _inf: MES::, name: "<MaterialLibrary> 注册内置材质: " + name + " [" + material->get_type_name() + "]"); return true; } std::shared_ptr<pbr_material> get_material(const std::string& | `构造` | 未提供说明 |
| `public: static material_library& instance() { static material_library lib; return lib; }` | 无 | `public: static material_library&` | 未提供说明 |
| `print(MES::_err, "<MaterialLibrary> 注册材质失败：材质为空")` | _err: MES::, "<MaterialLibrary> 注册材质失败：材质为空": "<MaterialLibrary> 注册材质失败：材质为空" | `构造` | 未提供说明 |
| `std::unique_lock lock(mutex_)` | mutex_: mutex_ | `std::unique_lock` | 未提供说明 |
| `const std::string& name = material->get_name()` | 无 | `const std::string& name = material->` | 未提供说明 |
| `print(MES::_war, "<MaterialLibrary> 材质已存在，将替换: " + name)` | _war: MES::, name: "<MaterialLibrary> 材质已存在，将替换: " + | `构造` | 未提供说明 |
| `print(MES::_inf, "<MaterialLibrary> 注册材质: " + name + " [" + material->get_type_name() + "]")` | _inf: MES::, "<MaterialLibrary> 注册材质: " + name + " [" + material->get_type_name() + "]": "<MaterialLibrary> 注册材质: " + name + " [" + material->get_type_name() + "]" | `构造` | 未提供说明 |
| `bool register_builtin(std::shared_ptr<pbr_material> material, const std::string& category = "builtin", const std::string& description = "") { if (!material) { print(MES::_err, "<MaterialLibrary> 注册内置材质失败：材质为空"); return false; } std::unique_lock lock(mutex_); const std::string& name = material->get_name(); material_entry entry; entry.material = material; entry.category = category; entry.description = description; entry.reference_count = 0; entry.is_builtin = true; entries_[name] = entry; print(MES::_inf, "<MaterialLibrary> 注册内置材质: " + name + " [" + material->get_type_name() + "]"); return true; }` | material: std::shared_ptr<pbr_material>, category: const std::string& = "builtin", description: const std::string& = "") { if (!material) { print(MES::_err, entries_: "<MaterialLibrary> 注册内置材质失败：材质为空"); return false; } std::unique_lock lock(mutex_); const std::string& name = material->get_name(); material_entry entry; entry.material = material; entry.category = category; entry.description = description; entry.reference_count = 0; entry.is_builtin = true; entries_[name] = entry; print(MES::_inf, "<MaterialLibrary> 注册内置材质: " + name + " [" + material->get_type_name() + "]" | `bool` | 注册内置材质 |
| `print(MES::_err, "<MaterialLibrary> 注册内置材质失败：材质为空")` | _err: MES::, "<MaterialLibrary> 注册内置材质失败：材质为空": "<MaterialLibrary> 注册内置材质失败：材质为空" | `构造` | 未提供说明 |
| `print(MES::_inf, "<MaterialLibrary> 注册内置材质: " + name + " [" + material->get_type_name() + "]")` | _inf: MES::, "<MaterialLibrary> 注册内置材质: " + name + " [" + material->get_type_name() + "]": "<MaterialLibrary> 注册内置材质: " + name + " [" + material->get_type_name() + "]" | `构造` | 未提供说明 |
| `std::shared_ptr<pbr_material> get_material(const std::string& name) { std::shared_lock lock(mutex_); auto it = entries_.find(name); return it != entries_.end() ? it->second.material : nullptr; }` | const std::string& name) { std::shared_lock lock(mutex_); auto it = entries_.find(name); return it !: const std::string& name) { std::shared_lock lock(mutex_); auto it = entries_.find(name); return it ! = entries_.end( | `std::shared_ptr<pbr_material>` | 获取材质（返回PBR类型） |
| `auto it = entries_.find(name)` | name: name | `auto it = entries_.` | 未提供说明 |
| `const material_entry* get_entry(const std::string& name) const { std::shared_lock lock(mutex_); auto it = entries_.find(name); return it != entries_.end() ? &it->second : nullptr; }` | const std::string& name) const { std::shared_lock lock(mutex_); auto it = entries_.find(name); return it !: const std::string& name) const { std::shared_lock lock(mutex_); auto it = entries_.find(name); return it ! = entries_.end( | `const material_entry*` | 获取材质条目 |
| `bool has_material(const std::string& name) const { std::shared_lock lock(mutex_); return entries_.find(name) != entries_.end(); }` | const std::string& name) const { std::shared_lock lock(mutex_); return entries_.find(name) !: const std::string& name) const { std::shared_lock lock(mutex_); return entries_.find(name) ! = entries_.end( | `bool` | 检查材质是否存在 |
| `return entries_.find(name) != entries_.end()` | name) !: name) ! = entries_.end( | `return entries_.` | 未提供说明 |
| `std::vector<std::string> find_materials(const std::string& pattern) const { std::shared_lock lock(mutex_); std::vector<std::string> result; for (const auto& [name, _] : entries_) { if (name.find(pattern) != std::string::npos) { result.push_back(name); } } return result; }` | const std::string& pattern) const { std::shared_lock lock(mutex_); std::vector<std::string> result; for (const auto& [name, _] : entries_) { if (name.find(pattern) !: const std::string& pattern) const { std::shared_lock lock(mutex_); std::vector<std::string> result; for (const auto& [name, _] : entries_) { if (name.find(pattern) ! = std::string::npos) { result.push_back(name | `std::vector<std::string>` | 按名称查找 |
| `result.push_back(name)` | name: name | `result.` | 未提供说明 |
| `std::vector<std::string> get_materials_by_category(const std::string& category) const { std::shared_lock lock(mutex_); std::vector<std::string> result; for (const auto& [name, entry] : entries_) { if (entry.category == category) { result.push_back(name); } } return result; }` | const std::string& category) const { std::shared_lock lock(mutex_); std::vector<std::string> result; for (const auto& [name, entry] : entries_) { if (entry.category =: const std::string& category) const { std::shared_lock lock(mutex_); std::vector<std::string> result; for (const auto& [name, entry] : entries_) { if (entry.category = = category) { result.push_back(name | `std::vector<std::string>` | 按分类查找 |
| `std::vector<std::string> get_all_names() const { std::shared_lock lock(mutex_); std::vector<std::string> names; for (const auto& [name, _] : entries_) { names.push_back(name); } return names; }` | name: ) const { std::shared_lock lock(mutex_); std::vector<std::string> names; for (const auto& [name, _] : entries_) { names.push_back( | `std::vector<std::string>` | 获取所有材质名称 |
| `std::vector<std::string> get_all_categories() const { std::shared_lock lock(mutex_); std::unordered_map<std::string, bool> cat_set; for (const auto& [_, entry] : entries_) { if (!entry.category.empty()) { cat_set[entry.category] = true; } } std::vector<std::string> categories; for (const auto& [cat, _] : cat_set) { categories.push_back(cat); } return categories; }` | string: ) const { std::shared_lock lock(mutex_); std::unordered_map<std::, cat_set: bool> cat_set; for (const auto& [_, entry] : entries_) { if (!entry.category.empty()) { cat_set[entry.category] = true; } } std::vector<std::string> categories; for (const auto& [cat, _] : cat_set) { categories.push_back(cat | `std::vector<std::string>` | 获取所有分类 |
| `categories.push_back(cat)` | cat: cat | `categories.` | 未提供说明 |
| `void add_ref(const std::string& name) { std::unique_lock lock(mutex_); auto it = entries_.find(name); if (it != entries_.end()) { it->second.reference_count++; } }` | const std::string& name) { std::unique_lock lock(mutex_); auto it = entries_.find(name); if (it !: const std::string& name) { std::unique_lock lock(mutex_); auto it = entries_.find(name); if (it ! = entries_.end() | `void` | 增加引用计数 |
| `void release_ref(const std::string& name) { std::unique_lock lock(mutex_); auto it = entries_.find(name); if (it != entries_.end() && it->second.reference_count > 0) { it->second.reference_count--; } }` | const std::string& name) { std::unique_lock lock(mutex_); auto it = entries_.find(name); if (it !: const std::string& name) { std::unique_lock lock(mutex_); auto it = entries_.find(name); if (it ! = entries_.end() && it->second.reference_count > 0 | `void` | 减少引用计数 |
| `std::shared_ptr<material_instance> create_instance(const std::string& source_name, const std::string& instance_name = "") { auto source = get_material(source_name); if (!source) { print(MES::_err, "<MaterialLibrary> 创建实例失败，源材质不存在: " + source_name); return nullptr; } add_ref(source_name); std::string inst_name = instance_name.empty() ? source_name + "_instance_" + std::to_string(instance_counter_++) : instance_name; return std::make_shared<material_instance>(source, inst_name); }` | source_name: const std::string&, source: const std::string& instance_name = "") { auto = get_material(source_name); if (!source) { print(MES::_err, inst_name: "<MaterialLibrary> 创建实例失败，源材质不存在: " + source_name); return nullptr; } add_ref(source_name); std::string = instance_name.empty() ? source_name + "_instance_" + std::to_string(instance_counter_++) : instance_name; return std::make_shared<material_instance>(source, inst_name: inst_name | `std::shared_ptr<material_instance>` | 创建材质实例 |
| `auto source = get_material(source_name)` | source_name: source_name | `auto source =` | 未提供说明 |
| `print(MES::_err, "<MaterialLibrary> 创建实例失败，源材质不存在: " + source_name)` | _err: MES::, source_name: "<MaterialLibrary> 创建实例失败，源材质不存在: " + | `构造` | 未提供说明 |
| `add_ref(source_name)` | source_name: source_name | `构造` | 未提供说明 |
| `bool remove_material(const std::string& name) { std::unique_lock lock(mutex_); auto it = entries_.find(name); if (it == entries_.end()) return false; if (it->second.is_builtin) { print(MES::_war, "<MaterialLibrary> 不能移除内置材质: " + name); return false; } if (it->second.reference_count > 0) { print(MES::_war, "<MaterialLibrary> 材质仍有引用，不能移除: " + name + " (引用数: " + std::to_string(it->second.reference_count) + ")"); return false; } it->second.material.get()->shutdown(); entries_.erase(it); print(MES::_inf, "<MaterialLibrary> 移除材质: " + name); return true; }` | const std::string& name) { std::unique_lock lock(mutex_); auto it = entries_.find(name); if (it =: const std::string& name) { std::unique_lock lock(mutex_); auto it = entries_.find(name); if (it = = entries_.end()) return false; if (it->second.is_builtin) { print(MES::_war, "<MaterialLibrary> 不能移除内置材质: " + name); return false; } if (it->second.reference_count > 0) { print(MES::_war, "<MaterialLibrary> 材质仍有引用，不能移除: " + name + " (引用数: " + std::to_string(it->second.reference_count) + ")"); return false; } it->second.material.get()->shutdown(); entries_.erase(it); print(MES::_inf, "<MaterialLibrary> 移除材质: " + name | `bool` | 移除材质 |
| `print(MES::_war, "<MaterialLibrary> 不能移除内置材质: " + name)` | _war: MES::, name: "<MaterialLibrary> 不能移除内置材质: " + | `构造` | 未提供说明 |
| `print(MES::_war, "<MaterialLibrary> 材质仍有引用，不能移除: " + name + " (引用数: " + std::to_string(it->second.reference_count) + ")")` | _war: MES::, "<MaterialLibrary> 材质仍有引用，不能移除: " + name + " (引用数: " + std::to_string(it->second.reference_count) + ")": "<MaterialLibrary> 材质仍有引用，不能移除: " + name + " (引用数: " + std::to_string(it->second.reference_count) + ")" | `构造` | 未提供说明 |
| `it->second.material.get()->shutdown()` | )->shutdown(: )->shutdown( | `it->second.material.` | 未提供说明 |
| `entries_.erase(it)` | it: it | `entries_.` | 未提供说明 |
| `print(MES::_inf, "<MaterialLibrary> 移除材质: " + name)` | _inf: MES::, name: "<MaterialLibrary> 移除材质: " + | `构造` | 未提供说明 |
| `void initialize_all() { std::unique_lock lock(mutex_); for (auto& [_, entry] : entries_) { auto* mat = entry.material.get(); if (!mat->is_initialized()) { mat->initialize(); } } }` | mat: ) { std::unique_lock lock(mutex_); for (auto& [_, entry] : entries_) { auto* = entry.material.get(); if (!mat->is_initialized()) { mat->initialize( | `void` | 未提供说明 |
| `auto* mat = entry.material.get()` | 无 | `auto* mat = entry.material.` | 未提供说明 |
| `mat->initialize()` | 无 | `mat->` | 未提供说明 |
| `void shutdown_all() { std::unique_lock lock(mutex_); for (auto& [_, entry] : entries_) { auto* mat = entry.material.get(); if (mat->is_initialized()) { mat->shutdown(); } } entries_.clear(); instance_counter_ = 0; }` | mat: ) { std::unique_lock lock(mutex_); for (auto& [_, entry] : entries_) { auto* = entry.material.get(); if (mat->is_initialized()) { mat->shutdown(); } } entries_.clear( | `void` | 关闭所有材质 |
| `mat->shutdown()` | 无 | `mat->` | 未提供说明 |
| `entries_.clear()` | 无 | `entries_.` | 未提供说明 |
| `library_stats get_stats() const { std::shared_lock lock(mutex_); library_stats stats{}; stats.total_count = entries_.size(); std::unordered_map<std::string, bool> cats; for (const auto& [_, entry] : entries_) { if (entry.is_builtin) stats.builtin_count++; if (!entry.category.empty()) cats[entry.category] = true; } stats.category_count = cats.size(); return stats; }` | total_count: ) const { std::shared_lock lock(mutex_); library_stats stats{}; stats. = entries_.size(); std::unordered_map<std::string, category_count: bool> cats; for (const auto& [_, entry] : entries_) { if (entry.is_builtin) stats.builtin_count++; if (!entry.category.empty()) cats[entry.category] = true; } stats. = cats.size( | `library_stats` | 未提供说明 |
| `stats.total_count = entries_.size()` | 无 | `stats.total_count = entries_.` | 未提供说明 |
| `void clear_all() { std::unique_lock lock(mutex_); shutdown_all_internal(); }` | ) { std::unique_lock lock(mutex_); shutdown_all_internal(: ) { std::unique_lock lock(mutex_); shutdown_all_internal( | `void` | 清空所有材质 |
| `shutdown_all_internal()` | 无 | `构造` | 未提供说明 |
| `void load_preset_materials() { auto default_mat = pbr_material::create_default(); default_mat->set_name("默认灰色"); register_builtin(default_mat, "builtin", "默认灰色材质"); auto silver = pbr_material::create_metal(glm::vec3(0.95f, 0.95f, 0.95f)); silver->set_name("银色金属"); register_builtin(silver, "builtin", "银色金属材质"); auto gold = pbr_material::create_metal(glm::vec3(0.87f, 0.69f, 0.23f)); gold->set_name("金色金属"); register_builtin(gold, "builtin", "金色金属材质"); auto copper = pbr_material::create_metal(glm::vec3(0.72f, 0.45f, 0.20f)); copper->set_name("铜色金属"); register_builtin(copper, "builtin", "铜色金属材质"); auto iron = pbr_material::create_metal(glm::vec3(0.56f, 0.56f, 0.56f)); iron->set_name("铁色金属"); register_builtin(iron, "builtin", "铁色金属材质"); auto red_plastic = pbr_material::create_dielectric(glm::vec3(1.0f, 0.0f, 0.0f)); red_plastic->set_name("红色塑料"); register_builtin(red_plastic, "builtin", "红色塑料材质"); auto green_plastic = pbr_material::create_dielectric(glm::vec3(0.0f, 1.0f, 0.0f)); green_plastic->set_name("绿色塑料"); register_builtin(green_plastic, "builtin", "绿色塑料材质"); auto blue_plastic = pbr_material::create_dielectric(glm::vec3(0.0f, 0.0f, 1.0f)); blue_plastic->set_name("蓝色塑料"); register_builtin(blue_plastic, "builtin", "蓝色塑料材质"); auto white_plastic = pbr_material::create_dielectric(glm::vec3(0.9f, 0.9f, 0.9f)); white_plastic->set_name("白色塑料"); register_builtin(white_plastic, "builtin", "白色塑料材质"); auto black_plastic = pbr_material::create_dielectric(glm::vec3(0.1f, 0.1f, 0.1f)); black_plastic->set_name("黑色塑料"); register_builtin(black_plastic, "builtin", "黑色塑料材质"); auto warm_emissive = pbr_material::create_emissive(glm::vec3(1.0f, 0.9f, 0.8f), 2.0f); warm_emissive->set_name("暖色自发光"); register_builtin(warm_emissive, "builtin", "暖色自发光材质"); auto cool_emissive = pbr_material::create_emissive(glm::vec3(0.8f, 0.9f, 1.0f), 2.0f); cool_emissive->set_name("冷色自发光"); register_builtin(cool_emissive, "builtin", "冷色自发光材质"); auto red_emissive = pbr_material::create_emissive(glm::vec3(1.0f, 0.2f, 0.2f), 3.0f); red_emissive->set_name("红色自发光"); register_builtin(red_emissive, "builtin", "红色自发光材质"); auto transparent = pbr_material::create_transparent(glm::vec3(1.0f, 1.0f, 1.0f), 0.5f); transparent->set_name("半透明白色"); register_builtin(transparent, "builtin", "半透明白色材质"); print(MES::_inf, "<MaterialLibrary> 预设材质加载完成"); }` | silver: ) { auto default_mat = pbr_material::create_default(); default_mat->set_name("默认灰色"); register_builtin(default_mat, "builtin", "默认灰色材质"); auto = pbr_material::create_metal(glm::vec3(0.95f, f: 0.95, transparent: 0.95f)); silver->set_name("银色金属"); register_builtin(silver, "builtin", "银色金属材质"); auto gold = pbr_material::create_metal(glm::vec3(0.87f, 0.69f, 0.23f)); gold->set_name("金色金属"); register_builtin(gold, "builtin", "金色金属材质"); auto copper = pbr_material::create_metal(glm::vec3(0.72f, 0.45f, 0.20f)); copper->set_name("铜色金属"); register_builtin(copper, "builtin", "铜色金属材质"); auto iron = pbr_material::create_metal(glm::vec3(0.56f, 0.56f, 0.56f)); iron->set_name("铁色金属"); register_builtin(iron, "builtin", "铁色金属材质"); auto red_plastic = pbr_material::create_dielectric(glm::vec3(1.0f, 0.0f, 0.0f)); red_plastic->set_name("红色塑料"); register_builtin(red_plastic, "builtin", "红色塑料材质"); auto green_plastic = pbr_material::create_dielectric(glm::vec3(0.0f, 1.0f, 0.0f)); green_plastic->set_name("绿色塑料"); register_builtin(green_plastic, "builtin", "绿色塑料材质"); auto blue_plastic = pbr_material::create_dielectric(glm::vec3(0.0f, 0.0f, 1.0f)); blue_plastic->set_name("蓝色塑料"); register_builtin(blue_plastic, "builtin", "蓝色塑料材质"); auto white_plastic = pbr_material::create_dielectric(glm::vec3(0.9f, 0.9f, 0.9f)); white_plastic->set_name("白色塑料"); register_builtin(white_plastic, "builtin", "白色塑料材质"); auto black_plastic = pbr_material::create_dielectric(glm::vec3(0.1f, 0.1f, 0.1f)); black_plastic->set_name("黑色塑料"); register_builtin(black_plastic, "builtin", "黑色塑料材质"); auto warm_emissive = pbr_material::create_emissive(glm::vec3(1.0f, 0.9f, 0.8f), 2.0f); warm_emissive->set_name("暖色自发光"); register_builtin(warm_emissive, "builtin", "暖色自发光材质"); auto cool_emissive = pbr_material::create_emissive(glm::vec3(0.8f, 0.9f, 1.0f), 2.0f); cool_emissive->set_name("冷色自发光"); register_builtin(cool_emissive, "builtin", "冷色自发光材质"); auto red_emissive = pbr_material::create_emissive(glm::vec3(1.0f, 0.2f, 0.2f), 3.0f); red_emissive->set_name("红色自发光"); register_builtin(red_emissive, "builtin", "红色自发光材质"); auto = pbr_material::create_transparent(glm::vec3(1.0f, 1.0f, 1.0f), 0.5f); transparent->set_name("半透明白色"); register_builtin(transparent, "builtin", "半透明白色材质"); print(MES::_inf, "<MaterialLibrary> 预设材质加载完成" | `void` | 加载预设材质集合 |
| `auto default_mat = pbr_material::create_default()` | 无 | `auto default_mat =` | 未提供说明 |
| `default_mat->set_name("默认灰色")` | "默认灰色": "默认灰色" | `default_mat->` | 未提供说明 |
| `register_builtin(default_mat, "builtin", "默认灰色材质")` | default_mat: default_mat, "builtin": "builtin", "默认灰色材质": "默认灰色材质" | `构造` | 未提供说明 |
| `auto silver = pbr_material::create_metal(glm::vec3(0.95f, 0.95f, 0.95f))` | glm::vec3(0.95f, 0.95f, 0.95f): glm::vec3(0.95f, 0.95f, 0.95f) | `auto silver =` | 未提供说明 |
| `silver->set_name("银色金属")` | "银色金属": "银色金属" | `silver->` | 未提供说明 |
| `register_builtin(silver, "builtin", "银色金属材质")` | silver: silver, "builtin": "builtin", "银色金属材质": "银色金属材质" | `构造` | 未提供说明 |
| `auto gold = pbr_material::create_metal(glm::vec3(0.87f, 0.69f, 0.23f))` | glm::vec3(0.87f, 0.69f, 0.23f): glm::vec3(0.87f, 0.69f, 0.23f) | `auto gold =` | 未提供说明 |
| `gold->set_name("金色金属")` | "金色金属": "金色金属" | `gold->` | 未提供说明 |
| `register_builtin(gold, "builtin", "金色金属材质")` | gold: gold, "builtin": "builtin", "金色金属材质": "金色金属材质" | `构造` | 未提供说明 |
| `auto copper = pbr_material::create_metal(glm::vec3(0.72f, 0.45f, 0.20f))` | glm::vec3(0.72f, 0.45f, 0.20f): glm::vec3(0.72f, 0.45f, 0.20f) | `auto copper =` | 未提供说明 |
| `copper->set_name("铜色金属")` | "铜色金属": "铜色金属" | `copper->` | 未提供说明 |
| `register_builtin(copper, "builtin", "铜色金属材质")` | copper: copper, "builtin": "builtin", "铜色金属材质": "铜色金属材质" | `构造` | 未提供说明 |
| `auto iron = pbr_material::create_metal(glm::vec3(0.56f, 0.56f, 0.56f))` | glm::vec3(0.56f, 0.56f, 0.56f): glm::vec3(0.56f, 0.56f, 0.56f) | `auto iron =` | 未提供说明 |
| `iron->set_name("铁色金属")` | "铁色金属": "铁色金属" | `iron->` | 未提供说明 |
| `register_builtin(iron, "builtin", "铁色金属材质")` | iron: iron, "builtin": "builtin", "铁色金属材质": "铁色金属材质" | `构造` | 未提供说明 |
| `auto red_plastic = pbr_material::create_dielectric(glm::vec3(1.0f, 0.0f, 0.0f))` | glm::vec3(1.0f, 0.0f, 0.0f): glm::vec3(1.0f, 0.0f, 0.0f) | `auto red_plastic =` | 未提供说明 |
| `red_plastic->set_name("红色塑料")` | "红色塑料": "红色塑料" | `red_plastic->` | 未提供说明 |
| `register_builtin(red_plastic, "builtin", "红色塑料材质")` | red_plastic: red_plastic, "builtin": "builtin", "红色塑料材质": "红色塑料材质" | `构造` | 未提供说明 |
| `auto green_plastic = pbr_material::create_dielectric(glm::vec3(0.0f, 1.0f, 0.0f))` | glm::vec3(0.0f, 1.0f, 0.0f): glm::vec3(0.0f, 1.0f, 0.0f) | `auto green_plastic =` | 未提供说明 |
| `green_plastic->set_name("绿色塑料")` | "绿色塑料": "绿色塑料" | `green_plastic->` | 未提供说明 |
| `register_builtin(green_plastic, "builtin", "绿色塑料材质")` | green_plastic: green_plastic, "builtin": "builtin", "绿色塑料材质": "绿色塑料材质" | `构造` | 未提供说明 |
| `auto blue_plastic = pbr_material::create_dielectric(glm::vec3(0.0f, 0.0f, 1.0f))` | glm::vec3(0.0f, 0.0f, 1.0f): glm::vec3(0.0f, 0.0f, 1.0f) | `auto blue_plastic =` | 未提供说明 |
| `blue_plastic->set_name("蓝色塑料")` | "蓝色塑料": "蓝色塑料" | `blue_plastic->` | 未提供说明 |
| `register_builtin(blue_plastic, "builtin", "蓝色塑料材质")` | blue_plastic: blue_plastic, "builtin": "builtin", "蓝色塑料材质": "蓝色塑料材质" | `构造` | 未提供说明 |
| `auto white_plastic = pbr_material::create_dielectric(glm::vec3(0.9f, 0.9f, 0.9f))` | glm::vec3(0.9f, 0.9f, 0.9f): glm::vec3(0.9f, 0.9f, 0.9f) | `auto white_plastic =` | 未提供说明 |
| `white_plastic->set_name("白色塑料")` | "白色塑料": "白色塑料" | `white_plastic->` | 未提供说明 |
| `register_builtin(white_plastic, "builtin", "白色塑料材质")` | white_plastic: white_plastic, "builtin": "builtin", "白色塑料材质": "白色塑料材质" | `构造` | 未提供说明 |
| `auto black_plastic = pbr_material::create_dielectric(glm::vec3(0.1f, 0.1f, 0.1f))` | glm::vec3(0.1f, 0.1f, 0.1f): glm::vec3(0.1f, 0.1f, 0.1f) | `auto black_plastic =` | 未提供说明 |
| `black_plastic->set_name("黑色塑料")` | "黑色塑料": "黑色塑料" | `black_plastic->` | 未提供说明 |
| `register_builtin(black_plastic, "builtin", "黑色塑料材质")` | black_plastic: black_plastic, "builtin": "builtin", "黑色塑料材质": "黑色塑料材质" | `构造` | 未提供说明 |
| `auto warm_emissive = pbr_material::create_emissive(glm::vec3(1.0f, 0.9f, 0.8f), 2.0f)` | glm::vec3(1.0f, 0.9f, 0.8f): glm::vec3(1.0f, 0.9f, 0.8f), f: 2.0 | `auto warm_emissive =` | 未提供说明 |
| `warm_emissive->set_name("暖色自发光")` | "暖色自发光": "暖色自发光" | `warm_emissive->` | 未提供说明 |
| `register_builtin(warm_emissive, "builtin", "暖色自发光材质")` | warm_emissive: warm_emissive, "builtin": "builtin", "暖色自发光材质": "暖色自发光材质" | `构造` | 未提供说明 |
| `auto cool_emissive = pbr_material::create_emissive(glm::vec3(0.8f, 0.9f, 1.0f), 2.0f)` | glm::vec3(0.8f, 0.9f, 1.0f): glm::vec3(0.8f, 0.9f, 1.0f), f: 2.0 | `auto cool_emissive =` | 未提供说明 |
| `cool_emissive->set_name("冷色自发光")` | "冷色自发光": "冷色自发光" | `cool_emissive->` | 未提供说明 |
| `register_builtin(cool_emissive, "builtin", "冷色自发光材质")` | cool_emissive: cool_emissive, "builtin": "builtin", "冷色自发光材质": "冷色自发光材质" | `构造` | 未提供说明 |
| `auto red_emissive = pbr_material::create_emissive(glm::vec3(1.0f, 0.2f, 0.2f), 3.0f)` | glm::vec3(1.0f, 0.2f, 0.2f): glm::vec3(1.0f, 0.2f, 0.2f), f: 3.0 | `auto red_emissive =` | 未提供说明 |
| `red_emissive->set_name("红色自发光")` | "红色自发光": "红色自发光" | `red_emissive->` | 未提供说明 |
| `register_builtin(red_emissive, "builtin", "红色自发光材质")` | red_emissive: red_emissive, "builtin": "builtin", "红色自发光材质": "红色自发光材质" | `构造` | 未提供说明 |
| `auto transparent = pbr_material::create_transparent(glm::vec3(1.0f, 1.0f, 1.0f), 0.5f)` | glm::vec3(1.0f, 1.0f, 1.0f): glm::vec3(1.0f, 1.0f, 1.0f), f: 0.5 | `auto transparent =` | 未提供说明 |
| `transparent->set_name("半透明白色")` | "半透明白色": "半透明白色" | `transparent->` | 未提供说明 |
| `register_builtin(transparent, "builtin", "半透明白色材质")` | transparent: transparent, "builtin": "builtin", "半透明白色材质": "半透明白色材质" | `构造` | 未提供说明 |
| `print(MES::_inf, "<MaterialLibrary> 预设材质加载完成")` | _inf: MES::, "<MaterialLibrary> 预设材质加载完成": "<MaterialLibrary> 预设材质加载完成" | `构造` | 未提供说明 |
| `private: material_library() = default` | 无 | `private:` | 未提供说明 |
| `~material_library() { shutdown_all_internal(); }` | 无 | `析构` | 未提供说明 |
| `void shutdown_all_internal() { for (auto& [_, entry] : entries_) { auto* mat = entry.material.get(); if (mat->is_initialized()) { mat->shutdown(); } } entries_.clear(); }` | mat: ) { for (auto& [_, entry] : entries_) { auto* = entry.material.get(); if (mat->is_initialized()) { mat->shutdown(); } } entries_.clear( | `void` | 未提供说明 |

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

