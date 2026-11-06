# material_instance

> 模块文件：`include/rhi/material/material_instance.h`（声明） / 无独立 `.cpp`
> 职责：定义 param_override、material_instance 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/material/material_instance.h` 的职责是：定义 param_override、material_instance 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `param_override` | 单个参数覆盖记录 | 具体后端或调用方按接口使用 |
| `material_instance` | 不会修改源材质，所有覆盖只在实例内生效 | 具体后端或调用方按接口使用 |

设计要点：

- `param_override`：单个参数覆盖记录
- `material_instance`：不会修改源材质，所有覆盖只在实例内生效

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/material/material_instance.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `material_base.h` | 由源码声明引入 |
| `#include` | `pbr_material.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `any` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `override_source`

材质实例覆盖源类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `value` | `0` | 直接数值覆盖 |
| `texture` | `1` | 纹理引用覆盖 |
| `param_def` | `2` | 参数定义覆盖 |

### `struct param_override`

单个参数覆盖记录

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `param_name` | `std::string` | `见定义` | 参数名 |
| `value` | `std::any` | `见定义` | 覆盖值 |
| `source` | `override_source` | `见定义` | 覆盖类型 |
| `active` | `bool` | `true` | 是否激活 |

### `class material_instance`

不会修改源材质，所有覆盖只在实例内生效

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `true` | `return` | `见定义` | 未提供说明 |
| `initialized_` | `initialized_` | `false` | 未提供说明 |

## 4. API 参考

### `param_override`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `param_override() : source(override_source::value), active(true)` | true: ) : source(override_source::value), active( | `构造` | 未提供说明 |

### `material_instance`

继承关系：`public material_base`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `} std::string get_type_name() const override` | 无 | `} std::string` | 未提供说明 |
| `std::shared_ptr<pbr_material> get_source_material() const` | 无 | `std::shared_ptr<pbr_material>` | 获取源材质（返回PBR类型） |
| `template<typename T> void set_param(const std::string& name, const T& value)` | name: const std::string&, value: const T& | `template<typename T> void` | 未提供说明 |
| `std::shared_ptr<texture> get_texture_by_name(const std::string& param_name) const` | param_name: const std::string& | `std::shared_ptr<texture>` | 按名称获取最终纹理（检查名称覆盖） |
| `void set_all_overrides_active(bool active)` | active: bool | `void` | 批量激活/停用所有覆盖 |
| `} void shutdown() override { overrides_.clear()` | ) override { overrides_.clear(: ) override { overrides_.clear( | `} void` | 关闭（不会关闭源材质） |
| `texture_overrides_.clear()` | 无 | `texture_overrides_.` | 未提供说明 |
| `slot_overrides_.clear()` | 无 | `slot_overrides_.` | 未提供说明 |
| `} std::unique_ptr<material_base> clone(const std::string& new_name = "") const override { auto cloned = std::make_unique<material_instance>( source_material_, new_name.empty() ? name_ + "_clone" : new_name )` | cloned: const std::string& new_name = "") const override { auto = std::make_unique<material_instance>( source_material_, new_name: new_name.empty() ? name_ + "_clone" : | `} std::unique_ptr<material_base>` | 克隆（返回unique_ptr<material_base>，与基类虚函数签名一致） |
| `cloned->overrides_ = overrides_; cloned->texture_overrides_ = texture_overrides_; cloned->slot_overrides_ = slot_overrides_; return cloned; } bool equals(const material_base& other) const override` | other: const material_base& | `cloned->overrides_ = overrides_; cloned->texture_overrides_ = texture_overrides_; cloned->slot_overrides_ = slot_overrides_; return cloned; } bool` | 比较 |
| `public: explicit material_instance(std::shared_ptr<pbr_material> source_material, const std::string& instance_name = "") : material_base(instance_name.empty() ? source_material->get_name() + "_instance" : instance_name) , source_material_(source_material) { if (!source_material_) { print(MES::_err, "<MaterialInstance> 源材质为空"); } }` | source_material: std::shared_ptr<pbr_material>, instance_name: const std::string& = "") : material_base(instance_name.empty() ? source_material->get_name() + "_instance" : instance_name) , source_material_(source_material) { if (!source_material_) { print(MES::_err, "<MaterialInstance> 源材质为空" | `public: explicit` | 未提供说明 |
| `print(MES::_err, "<MaterialInstance> 源材质为空")` | _err: MES::, "<MaterialInstance> 源材质为空": "<MaterialInstance> 源材质为空" | `构造` | 未提供说明 |
| `void set_source_material(std::shared_ptr<pbr_material> source) { source_material_ = source; overrides_.clear(); texture_overrides_.clear(); }` | source_material_: std::shared_ptr<pbr_material> source) { = source; overrides_.clear(); texture_overrides_.clear( | `void` | 设置源材质（更换源材质会清除所有覆盖） |
| `template<typename T> void set_param_override(const std::string& param_name, const T& value) { param_override ov; ov.param_name = param_name; ov.value = value; ov.source = override_source::value; overrides_[param_name] = ov; }` | param_name: const std::string&, value: const T& | `template<typename T> void` | 未提供说明 |
| `void set_texture_override(const std::string& param_name, std::shared_ptr<texture> tex) { texture_overrides_[param_name] = tex; }` | param_name: const std::string&, tex: std::shared_ptr<texture> | `void` | 覆盖纹理 |
| `void set_texture_slot_override(texture_slot slot, std::shared_ptr<texture> tex) { slot_overrides_[slot] = tex; }` | slot: texture_slot, tex: std::shared_ptr<texture> | `void` | 按槽位覆盖纹理 |
| `void remove_override(const std::string& param_name) { overrides_.erase(param_name); }` | param_name: const std::string& param_name) { overrides_.erase( | `void` | 移除参数覆盖 |
| `overrides_.erase(param_name)` | param_name: param_name | `overrides_.` | 未提供说明 |
| `void remove_texture_override(const std::string& param_name) { texture_overrides_.erase(param_name); }` | param_name: const std::string& param_name) { texture_overrides_.erase( | `void` | 移除纹理覆盖 |
| `void clear_overrides() { overrides_.clear(); texture_overrides_.clear(); slot_overrides_.clear(); }` | ) { overrides_.clear(); texture_overrides_.clear(); slot_overrides_.clear(: ) { overrides_.clear(); texture_overrides_.clear(); slot_overrides_.clear( | `void` | 清除所有覆盖 |
| `bool is_overridden(const std::string& param_name) const { return overrides_.find(param_name) != overrides_.end(); }` | const std::string& param_name) const { return overrides_.find(param_name) !: const std::string& param_name) const { return overrides_.find(param_name) ! = overrides_.end( | `bool` | 检查参数是否被覆盖 |
| `return overrides_.find(param_name) != overrides_.end()` | param_name) !: param_name) ! = overrides_.end( | `return overrides_.` | 未提供说明 |
| `size_t get_override_count() const { return overrides_.size() + texture_overrides_.size() + slot_overrides_.size(); }` | ) const { return overrides_.size() + texture_overrides_.size() + slot_overrides_.size(: ) const { return overrides_.size() + texture_overrides_.size() + slot_overrides_.size( | `size_t` | 获取覆盖数量 |
| `return overrides_.size() + texture_overrides_.size() + slot_overrides_.size()` | ) + texture_overrides_.size() + slot_overrides_.size(: ) + texture_overrides_.size() + slot_overrides_.size( | `return overrides_.` | 未提供说明 |
| `std::vector<std::string> get_override_names() const { std::vector<std::string> names; for (const auto& [name, _] : overrides_) { names.push_back(name); } return names; }` | name: ) const { std::vector<std::string> names; for (const auto& [name, _] : overrides_) { names.push_back( | `std::vector<std::string>` | 获取所有覆盖的参数名 |
| `names.push_back(name)` | name: name | `names.` | 未提供说明 |
| `const param_override* get_override_def(const std::string& param_name) const { auto it = overrides_.find(param_name); return it != overrides_.end() ? &it->second : nullptr; }` | const std::string& param_name) const { auto it = overrides_.find(param_name); return it !: const std::string& param_name) const { auto it = overrides_.find(param_name); return it ! = overrides_.end( | `const param_override*` | 获取被覆盖的参数定义 |
| `auto it = overrides_.find(param_name)` | param_name: param_name | `auto it = overrides_.` | 未提供说明 |
| `template<typename T> T get_param(const std::string& name, const T& default_val = T{}) const { auto it = overrides_.find(name); if (it != overrides_.end() && it->second.active) { try { return std::any_cast<T>(it->second.value); } catch (const std::bad_any_cast&) { } } if (source_material_) { return source_material_->get_param<T>(name, default_val); } return default_val; }` | name: const std::string&, const T& default_val = T{}) const { auto it = overrides_.find(name); if (it !: const T& default_val = T{}) const { auto it = overrides_.find(name); if (it ! = overrides_.end() && it->second.active) { try { return std::any_cast<T>(it->second.value); } catch (const std::bad_any_cast&) { } } if (source_material_) { return source_material_->get_param<T>(name, default_val | `template<typename T> T` | 未提供说明 |
| `auto it = overrides_.find(name)` | name: name | `auto it = overrides_.` | 优先返回覆盖值 |
| `template<typename T> void set_param(const std::string& name, const T& value) { if (source_material_) { source_material_->set_param(name, value); } }` | name: const std::string&, value: const T& value) { if (source_material_) { source_material_->set_param(name, | `template<typename T> void` | 未提供说明 |
| `source_material_->set_param(name, value)` | name: name, value: value | `source_material_->` | 未提供说明 |
| `std::shared_ptr<texture> get_texture(texture_slot slot) const { auto slot_it = slot_overrides_.find(slot); if (slot_it != slot_overrides_.end()) { return slot_it->second; } if (source_material_) { return source_material_->get_texture(slot); } return nullptr; }` | texture_slot slot) const { auto slot_it = slot_overrides_.find(slot); if (slot_it !: texture_slot slot) const { auto slot_it = slot_overrides_.find(slot); if (slot_it ! = slot_overrides_.end()) { return slot_it->second; } if (source_material_) { return source_material_->get_texture(slot | `std::shared_ptr<texture>` | 获取最终纹理（实例覆盖 > 源材质值） |
| `auto slot_it = slot_overrides_.find(slot)` | slot: slot | `auto slot_it = slot_overrides_.` | 优先返回槽位覆盖 |
| `return source_material_->get_texture(slot)` | slot: slot | `return source_material_->` | 未提供说明 |
| `std::shared_ptr<texture> get_texture_by_name(const std::string& param_name) const { auto name_it = texture_overrides_.find(param_name); if (name_it != texture_overrides_.end()) { return name_it->second; } return nullptr; }` | const std::string& param_name) const { auto name_it = texture_overrides_.find(param_name); if (name_it !: const std::string& param_name) const { auto name_it = texture_overrides_.find(param_name); if (name_it ! = texture_overrides_.end() | `std::shared_ptr<texture>` | 按名称获取最终纹理（检查名称覆盖） |
| `void set_override_active(const std::string& param_name, bool active) { auto it = overrides_.find(param_name); if (it != overrides_.end()) { it->second.active = active; } }` | param_name: const std::string&, bool active) { auto it = overrides_.find(param_name); if (it !: bool active) { auto it = overrides_.find(param_name); if (it ! = overrides_.end() | `void` | 激活/停用某个覆盖 |
| `void set_all_overrides_active(bool active) { for (auto& [_, ov] : overrides_) { ov.active = active; } }` | overrides_: bool active) { for (auto& [_, ov] : | `void` | 批量激活/停用所有覆盖 |
| `bool initialize() override { if (initialized_) return true; if (!source_material_) { print(MES::_err, "<MaterialInstance::initialize> 源材质为空"); return false; } if (!source_material_->is_initialized()) { source_material_->initialize(); } initialized_ = true; return true; }` | _err: ) override { if (initialized_) return true; if (!source_material_) { print(MES::, "<MaterialInstance::initialize> 源材质为空"); return false; } if (!source_material_->is_initialized()) { source_material_->initialize(: "<MaterialInstance::initialize> 源材质为空"); return false; } if (!source_material_->is_initialized()) { source_material_->initialize( | `bool` | 初始化（委托给源材质） |
| `print(MES::_err, "<MaterialInstance::initialize> 源材质为空")` | _err: MES::, "<MaterialInstance::initialize> 源材质为空": "<MaterialInstance::initialize> 源材质为空" | `构造` | 未提供说明 |
| `source_material_->initialize()` | 无 | `source_material_->` | 未提供说明 |
| `void shutdown() override { overrides_.clear(); texture_overrides_.clear(); slot_overrides_.clear(); initialized_ = false; }` | ) override { overrides_.clear(); texture_overrides_.clear(); slot_overrides_.clear(: ) override { overrides_.clear(); texture_overrides_.clear(); slot_overrides_.clear( | `void` | 关闭（不会关闭源材质） |
| `bool equals(const material_base& other) const override { if (get_type_name() != other.get_type_name()) return false; const auto& inst_other = static_cast<const material_instance&>(other); return source_material_ == inst_other.source_material_ && get_override_count() == inst_other.get_override_count(); }` | const material_base& other) const override { if (get_type_name() != other.get_type_name()) return false; const auto& inst_other = static_cast<const material_instance&>(other); return source_material_ == inst_other.source_material_ && get_override_count() =: const material_base& other) const override { if (get_type_name() != other.get_type_name()) return false; const auto& inst_other = static_cast<const material_instance&>(other); return source_material_ == inst_other.source_material_ && get_override_count() = = inst_other.get_override_count( | `bool` | 比较 |
| `return source_material_ == inst_other.source_material_ && get_override_count() == inst_other.get_override_count()` | ) =: ) = = inst_other.get_override_count( | `return source_material_ == inst_other.source_material_ &&` | 未提供说明 |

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

