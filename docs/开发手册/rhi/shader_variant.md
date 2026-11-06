# shader_variant

> 模块文件：`include/rhi/shader_variant.h`（声明） / 无独立 `.cpp`
> 职责：定义 shader_keyword、shader_variant_key、shader_variant_definition、shader_variant_compile_result、shader_variant_collection 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/shader_variant.h` 的职责是：定义 shader_keyword、shader_variant_key、shader_variant_definition、shader_variant_compile_result、shader_variant_collection 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `shader_keyword` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `shader_variant_key` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `shader_variant_definition` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `shader_variant_compile_result` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `shader_variant_collection` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `shader_variant_manager` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/shader_variant.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `resources.h` | 由源码声明引入 |
| `#include` | `shader_reflection.h` | 由源码声明引入 |
| `#include` | `../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `unordered_set` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `bitset` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |
| `#include` | `optional` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `keyword_type`

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `bool_keyword` | `0` | 未提供说明 |
| `enum_keyword` | `1` | 未提供说明 |
| `range_keyword` | `2` | 未提供说明 |

### `struct shader_keyword`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `type` | `keyword_type` | `keyword_type::bool_keyword` | 未提供说明 |
| `options` | `std::vector<std::string>` | `见定义` | 未提供说明 |
| `default_value` | `std::string` | `见定义` | 未提供说明 |
| `description` | `std::string` | `见定义` | 未提供说明 |

### `class shader_variant_key`

无公开字段。

### `struct shader_variant_definition`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `keywords` | `std::vector<shader_keyword>` | `见定义` | 未提供说明 |

### `struct shader_variant_compile_result`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `success` | `bool` | `false` | 未提供说明 |
| `error_message` | `std::string` | `见定义` | 未提供说明 |
| `compiled_shader` | `std::unique_ptr<shader>` | `见定义` | 未提供说明 |
| `key` | `shader_variant_key` | `见定义` | 未提供说明 |
| `reflection` | `shader_reflection_data` | `见定义` | 未提供说明 |

### `class shader_variant_collection`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `definition_` | `shader_variant_definition` | `见定义` | 未提供说明 |
| `compile_func_` | `shader_compile_callback` | `见定义` | 未提供说明 |
| `variants_` | `std::unordered_map<size_t, std::unique_ptr<shader>>` | `见定义` | 未提供说明 |
| `key_lookup_` | `std::unordered_map<size_t, shader_variant_key>` | `见定义` | 未提供说明 |

### `class shader_variant_manager`

无公开字段。

### `struct hash`

无公开字段。

## 4. API 参考

### `shader_keyword`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static shader_keyword make_bool(const std::string& name, bool default_val = false, const std::string& desc = "")` | name: const std::string&, default_val: bool = false, desc: const std::string& = "" | `shader_keyword` | 未提供说明 |
| `static shader_keyword make_enum(const std::string& name, const std::vector<std::string>& options, const std::string& default_val = "", const std::string& desc = "")` | name: const std::string&, options: const std::vector<std::string>&, default_val: const std::string& = "", desc: const std::string& = "" | `shader_keyword` | 未提供说明 |
| `static shader_keyword make_enum(const std::string& name, const std::vector<std::string>& options, const std::string& default_val = "", const std::string& desc = "") { shader_keyword kw; kw.name = name; kw.type = keyword_type::enum_keyword; kw.options = options; kw.default_value = default_val.empty() && !options.empty() ? options[0] : default_val; kw.description = desc; return kw; }` | name: const std::string&, options: const std::vector<std::string>&, default_val: const std::string& = "", default_value: const std::string& desc = "") { shader_keyword kw; kw.name = name; kw.type = keyword_type::enum_keyword; kw.options = options; kw. = default_val.empty() && !options.empty( | `shader_keyword` | 未提供说明 |
| `static shader_keyword make_range(const std::string& name, int min_val, int max_val, int default_val = 0, const std::string& desc = "") { shader_keyword kw; kw.name = name; kw.type = keyword_type::range_keyword; kw.default_value = std::to_string(default_val); kw.description = desc; for (int i = min_val; i <= max_val; ++i) { kw.options.push_back(std::to_string(i)); } return kw; }` | name: const std::string&, min_val: int, max_val: int, default_val: int = 0, const std::string& desc = "") { shader_keyword kw; kw.name = name; kw.type = keyword_type::range_keyword; kw.default_value = std::to_string(default_val); kw.description = desc; for (int i = min_val; i <: const std::string& desc = "") { shader_keyword kw; kw.name = name; kw.type = keyword_type::range_keyword; kw.default_value = std::to_string(default_val); kw.description = desc; for (int i = min_val; i < = max_val; ++i) { kw.options.push_back(std::to_string(i) | `shader_keyword` | 未提供说明 |
| `kw.default_value = std::to_string(default_val)` | default_val: default_val | `kw.default_value =` | 未提供说明 |
| `kw.options.push_back(std::to_string(i))` | std::to_string(i): std::to_string(i) | `kw.options.` | 未提供说明 |

### `shader_variant_key`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void set_keyword(const std::string& name, const std::string& value)` | name: const std::string&, value: const std::string& | `void` | 未提供说明 |
| `std::string get_keyword(const std::string& name, const std::string& default_val = "") const` | name: const std::string&, default_val: const std::string& = "" | `std::string` | 未提供说明 |
| `void remove_keyword(const std::string& name)` | name: const std::string& | `void` | 未提供说明 |
| `public: shader_variant_key() = default` | 无 | `public:` | 未提供说明 |
| `std::string get_keyword(const std::string& name, const std::string& default_val = "") const { auto it = keywords_.find(name); return it != keywords_.end() ? it->second : default_val; }` | name: const std::string&, const std::string& default_val = "") const { auto it = keywords_.find(name); return it !: const std::string& default_val = "") const { auto it = keywords_.find(name); return it ! = keywords_.end( | `std::string` | 未提供说明 |
| `auto it = keywords_.find(name)` | name: name | `auto it = keywords_.` | 未提供说明 |
| `bool has_keyword(const std::string& name) const { return keywords_.find(name) != keywords_.end(); }` | const std::string& name) const { return keywords_.find(name) !: const std::string& name) const { return keywords_.find(name) ! = keywords_.end( | `bool` | 未提供说明 |
| `return keywords_.find(name) != keywords_.end()` | name) !: name) ! = keywords_.end( | `return keywords_.` | 未提供说明 |
| `void remove_keyword(const std::string& name) { keywords_.erase(name); }` | name: const std::string& name) { keywords_.erase( | `void` | 未提供说明 |
| `keywords_.erase(name)` | name: name | `keywords_.` | 未提供说明 |
| `void clear() { keywords_.clear(); }` | ) { keywords_.clear(: ) { keywords_.clear( | `void` | 未提供说明 |
| `keywords_.clear()` | 无 | `keywords_.` | 未提供说明 |
| `size_t hash() const { size_t h = 0; for (const auto& [name, value] : keywords_) { h ^= std::hash<std::string>{}(name) ^ (std::hash<std::string>{}(value) << 1); } return h; }` | ) const { size_t h = 0; for (const auto& [name, value] : keywords_) { h ^: ) const { size_t h = 0; for (const auto& [name, value] : keywords_) { h ^ = std::hash<std::string>{}(name) ^ (std::hash<std::string>{}(value) << 1 | `size_t` | 未提供说明 |
| `const std::unordered_map<std::string, std::string>& get_keywords() const { return keywords_; }` | 无 | `const std::unordered_map<std::string, std::string>&` | 未提供说明 |
| `std::string to_define_string() const { std::string result; for (const auto& [name, value] : keywords_) { if (!result.empty()) result += "\n"; result += "#define " + name + " " + value + "\n"; } return result; }` | ) const { std::string result; for (const auto& [name, value] : keywords_) { if (!result.empty(): ) const { std::string result; for (const auto& [name, value] : keywords_) { if (!result.empty() | `std::string` | 未提供说明 |
| `std::vector<std::string> to_define_lines() const { std::vector<std::string> lines; for (const auto& [name, value] : keywords_) { lines.push_back("#define " + name + " " + value); } return lines; }` | value: ) const { std::vector<std::string> lines; for (const auto& [name, value] : keywords_) { lines.push_back("#define " + name + " " + | `std::vector<std::string>` | 未提供说明 |
| `lines.push_back("#define " + name + " " + value)` | value: "#define " + name + " " + | `lines.` | 未提供说明 |

### `shader_variant_definition`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `shader_variant_definition& add_bool_keyword(const std::string& keyword_name, bool default_val = false, const std::string& desc = "")` | keyword_name: const std::string&, default_val: bool = false, desc: const std::string& = "" | `shader_variant_definition&` | 未提供说明 |
| `shader_variant_definition& add_enum_keyword(const std::string& keyword_name, const std::vector<std::string>& options, const std::string& default_val = "", const std::string& desc = "")` | keyword_name: const std::string&, options: const std::vector<std::string>&, default_val: const std::string& = "", desc: const std::string& = "" | `shader_variant_definition&` | 未提供说明 |
| `keywords.push_back(shader_keyword::make_bool(keyword_name, default_val, desc))` | shader_keyword::make_bool(keyword_name, default_val, desc): shader_keyword::make_bool(keyword_name, default_val, desc) | `keywords.` | 未提供说明 |
| `keywords.push_back(shader_keyword::make_enum(keyword_name, options, default_val, desc))` | shader_keyword::make_enum(keyword_name, options, default_val, desc): shader_keyword::make_enum(keyword_name, options, default_val, desc) | `keywords.` | 未提供说明 |
| `shader_variant_definition& add_range_keyword(const std::string& keyword_name, int min_val, int max_val, int default_val = 0, const std::string& desc = "") { keywords.push_back(shader_keyword::make_range(keyword_name, min_val, max_val, default_val, desc)); return *this; }` | keyword_name: const std::string&, min_val: int, max_val: int, default_val: int = 0, desc: const std::string& = "") { keywords.push_back(shader_keyword::make_range(keyword_name, min_val, max_val, default_val, desc) | `shader_variant_definition&` | 未提供说明 |
| `keywords.push_back(shader_keyword::make_range(keyword_name, min_val, max_val, default_val, desc))` | shader_keyword::make_range(keyword_name, min_val, max_val, default_val, desc): shader_keyword::make_range(keyword_name, min_val, max_val, default_val, desc) | `keywords.` | 未提供说明 |
| `shader_variant_key get_default_key() const { shader_variant_key key; for (const auto& kw : keywords) { key.set_keyword(kw.name, kw.default_value); } return key; }` | name: ) const { shader_variant_key key; for (const auto& kw : keywords) { key.set_keyword(kw., default_value: kw. | `shader_variant_key` | 未提供说明 |
| `key.set_keyword(kw.name, kw.default_value)` | name: kw., default_value: kw. | `key.` | 未提供说明 |
| `bool validate_key(const shader_variant_key& key) const { for (const auto& kw : keywords) { if (!key.has_keyword(kw.name)) { print(MES::_war, "<Shader_Variant> 缺少关键字: " + kw.name); return false; } const std::string& value = key.get_keyword(kw.name); switch (kw.type) { case keyword_type::bool_keyword: if (value != "0" && value != "1") { print(MES::_war, "<Shader_Variant> 布尔关键字值无效: " + kw.name + "=" + value); return false; } break; case keyword_type::enum_keyword: case keyword_type::range_keyword: if (std::find(kw.options.begin(), kw.options.end(), value) == kw.options.end()) { print(MES::_war, "<Shader_Variant> 枚举/范围关键字值无效: " + kw.name + "=" + value); return false; } break; } } return true; }` | _war: const shader_variant_key& key) const { for (const auto& kw : keywords) { if (!key.has_keyword(kw.name)) { print(MES::, "<Shader_Variant> 缺少关键字: " + kw.name); return false; } const std::string& value = key.get_keyword(kw.name); switch (kw.type) { case keyword_type::bool_keyword: if (value != "0" && value !: "<Shader_Variant> 缺少关键字: " + kw.name); return false; } const std::string& value = key.get_keyword(kw.name); switch (kw.type) { case keyword_type::bool_keyword: if (value != "0" && value ! = "1") { print(MES::_war, "<Shader_Variant> 布尔关键字值无效: " + kw.name + "=" + value); return false; } break; case keyword_type::enum_keyword: case keyword_type::range_keyword: if (std::find(kw.options.begin(), kw.options.end(), value) =: "<Shader_Variant> 布尔关键字值无效: " + kw.name + "=" + value); return false; } break; case keyword_type::enum_keyword: case keyword_type::range_keyword: if (std::find(kw.options.begin(), kw.options.end(), value) = = kw.options.end()) { print(MES::_war, "<Shader_Variant> 枚举/范围关键字值无效: " + kw.name + ": "<Shader_Variant> 枚举/范围关键字值无效: " + kw.name + " = " + value | `bool` | 未提供说明 |
| `print(MES::_war, "<Shader_Variant> 缺少关键字: " + kw.name)` | _war: MES::, name: "<Shader_Variant> 缺少关键字: " + kw. | `构造` | 未提供说明 |
| `const std::string& value = key.get_keyword(kw.name)` | name: kw. | `const std::string& value = key.` | 未提供说明 |
| `print(MES::_war, "<Shader_Variant> 布尔关键字值无效: " + kw.name + "=" + value)` | _war: MES::, "<Shader_Variant> 布尔关键字值无效: " + kw.name + ": "<Shader_Variant> 布尔关键字值无效: " + kw.name + " = " + value | `构造` | 未提供说明 |
| `print(MES::_war, "<Shader_Variant> 枚举/范围关键字值无效: " + kw.name + "=" + value)` | _war: MES::, "<Shader_Variant> 枚举/范围关键字值无效: " + kw.name + ": "<Shader_Variant> 枚举/范围关键字值无效: " + kw.name + " = " + value | `构造` | 未提供说明 |
| `shader_variant_key sanitize_key(const shader_variant_key& key) const { shader_variant_key result = key; for (const auto& kw : keywords) { if (!result.has_keyword(kw.name)) { result.set_keyword(kw.name, kw.default_value); } else { const std::string& value = result.get_keyword(kw.name); if (kw.type == keyword_type::bool_keyword) { if (value != "0" && value != "1") { result.set_keyword(kw.name, kw.default_value); } } else { if (std::find(kw.options.begin(), kw.options.end(), value) == kw.options.end()) { result.set_keyword(kw.name, kw.default_value); } } } } return result; }` | result: const shader_variant_key& key) const { shader_variant_key = key; for (const auto& kw : keywords) { if (!result.has_keyword(kw.name)) { result.set_keyword(kw.name, kw.default_value); } else { const std::string& value = result.get_keyword(kw.name); if (kw.type == keyword_type::bool_keyword) { if (value != "0" && value !: kw.default_value); } else { const std::string& value = result.get_keyword(kw.name); if (kw.type == keyword_type::bool_keyword) { if (value != "0" && value ! = "1") { result.set_keyword(kw.name, kw.default_value); } } else { if (std::find(kw.options.begin(), kw.options.end(), value) =: kw.default_value); } } else { if (std::find(kw.options.begin(), kw.options.end(), value) = = kw.options.end()) { result.set_keyword(kw.name, default_value: kw. | `shader_variant_key` | 未提供说明 |
| `size_t get_total_variant_count() const { size_t count = 1; for (const auto& kw : keywords) { switch (kw.type) { case keyword_type::bool_keyword: count *= 2; break; case keyword_type::enum_keyword: case keyword_type::range_keyword: count *= kw.options.size(); break; } } return count; }` | ) const { size_t count = 1; for (const auto& kw : keywords) { switch (kw.type) { case keyword_type::bool_keyword: count *= 2; break; case keyword_type::enum_keyword: case keyword_type::range_keyword: count *: ) const { size_t count = 1; for (const auto& kw : keywords) { switch (kw.type) { case keyword_type::bool_keyword: count *= 2; break; case keyword_type::enum_keyword: case keyword_type::range_keyword: count * = kw.options.size( | `size_t` | 未提供说明 |
| `case keyword_type::enum_keyword: case keyword_type::range_keyword: count *= kw.options.size()` | 无 | `case keyword_type::enum_keyword: case keyword_type::range_keyword: count *= kw.options.` | 未提供说明 |

### `shader_variant_collection`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~shader_variant_collection()` | 无 | `析构` | 未提供说明 |
| `bool has_variant(const shader_variant_key& key) const` | key: const shader_variant_key& | `bool` | 未提供说明 |
| `size_t get_cached_count() const` | 无 | `size_t` | 未提供说明 |
| `public: shader_variant_collection(const std::string& base_source, const shader_variant_definition& definition, shader_compile_callback compile_func) : base_source_(base_source) , definition_(definition) , compile_func_(std::move(compile_func)) { print(MES::_inf, "<Shader_Variant_Collection> 创建变体集合: " + definition.name); }` | base_source: const std::string&, definition: const shader_variant_definition&, _inf: shader_compile_callback compile_func) : base_source_(base_source) , definition_(definition) , compile_func_(std::move(compile_func)) { print(MES::, name: "<Shader_Variant_Collection> 创建变体集合: " + definition. | `public:` | 未提供说明 |
| `print(MES::_inf, "<Shader_Variant_Collection> 创建变体集合: " + definition.name)` | _inf: MES::, name: "<Shader_Variant_Collection> 创建变体集合: " + definition. | `构造` | 未提供说明 |
| `print(MES::_inf, "<Shader_Variant_Collection> 销毁变体集合")` | _inf: MES::, "<Shader_Variant_Collection> 销毁变体集合": "<Shader_Variant_Collection> 销毁变体集合" | `构造` | 未提供说明 |
| `shader* get_or_compile(const shader_variant_key& key) { auto sanitized = definition_.sanitize_key(key); size_t hash = sanitized.hash(); auto it = variants_.find(hash); if (it != variants_.end()) { return it->second.get(); } return compile_variant(sanitized); }` | const shader_variant_key& key) { auto sanitized = definition_.sanitize_key(key); size_t hash = sanitized.hash(); auto it = variants_.find(hash); if (it !: const shader_variant_key& key) { auto sanitized = definition_.sanitize_key(key); size_t hash = sanitized.hash(); auto it = variants_.find(hash); if (it ! = variants_.end()) { return it->second.get(); } return compile_variant(sanitized | `shader*` | 未提供说明 |
| `auto sanitized = definition_.sanitize_key(key)` | key: key | `auto sanitized = definition_.` | 未提供说明 |
| `size_t hash = sanitized.hash()` | 无 | `size_t hash = sanitized.` | 未提供说明 |
| `auto it = variants_.find(hash)` | hash: hash | `auto it = variants_.` | 未提供说明 |
| `return it->second.get()` | 无 | `return it->second.` | 未提供说明 |
| `return compile_variant(sanitized)` | sanitized: sanitized | `return` | 未提供说明 |
| `shader* get_variant(const shader_variant_key& key) const { auto sanitized = definition_.sanitize_key(key); size_t hash = sanitized.hash(); auto it = variants_.find(hash); return it != variants_.end() ? it->second.get() : nullptr; }` | const shader_variant_key& key) const { auto sanitized = definition_.sanitize_key(key); size_t hash = sanitized.hash(); auto it = variants_.find(hash); return it !: const shader_variant_key& key) const { auto sanitized = definition_.sanitize_key(key); size_t hash = sanitized.hash(); auto it = variants_.find(hash); return it ! = variants_.end() ? it->second.get( | `shader*` | 未提供说明 |
| `bool has_variant(const shader_variant_key& key) const { auto sanitized = definition_.sanitize_key(key); size_t hash = sanitized.hash(); return variants_.find(hash) != variants_.end(); }` | const shader_variant_key& key) const { auto sanitized = definition_.sanitize_key(key); size_t hash = sanitized.hash(); return variants_.find(hash) !: const shader_variant_key& key) const { auto sanitized = definition_.sanitize_key(key); size_t hash = sanitized.hash(); return variants_.find(hash) ! = variants_.end( | `bool` | 未提供说明 |
| `return variants_.find(hash) != variants_.end()` | hash) !: hash) ! = variants_.end( | `return variants_.` | 未提供说明 |
| `shader* get_default() { return get_or_compile(definition_.get_default_key()); }` | ) { return get_or_compile(definition_.get_default_key(): ) { return get_or_compile(definition_.get_default_key() | `shader*` | 未提供说明 |
| `return get_or_compile(definition_.get_default_key())` | definition_.get_default_key(): definition_.get_default_key() | `return` | 未提供说明 |
| `void preload_all_variants() { preload_variants(MAX_PRELOAD_VARIANTS); }` | MAX_PRELOAD_VARIANTS: ) { preload_variants( | `void` | 未提供说明 |
| `preload_variants(MAX_PRELOAD_VARIANTS)` | MAX_PRELOAD_VARIANTS: MAX_PRELOAD_VARIANTS | `构造` | 未提供说明 |
| `void preload_variants(size_t max_count = MAX_PRELOAD_VARIANTS) { size_t total = definition_.get_total_variant_count(); if (total > max_count) { print(MES::_war, "<Shader_Variant_Collection> 变体数量(" + std::to_string(total) + ")超过预加载限制(" + std::to_string(max_count) + ")"); return; } std::vector<shader_keyword> enum_keywords; for (const auto& kw : definition_.keywords) { if (kw.type != keyword_type::bool_keyword) { enum_keywords.push_back(kw); } } preload_recursive(shader_variant_key(), enum_keywords, 0); }` | size_t max_count = MAX_PRELOAD_VARIANTS) { size_t total = definition_.get_total_variant_count(); if (total > max_count) { print(MES::_war, "<Shader_Variant_Collection> 变体数量(" + std::to_string(total) + ")超过预加载限制(" + std::to_string(max_count) + ")"); return; } std::vector<shader_keyword> enum_keywords; for (const auto& kw : definition_.keywords) { if (kw.type !: size_t max_count = MAX_PRELOAD_VARIANTS) { size_t total = definition_.get_total_variant_count(); if (total > max_count) { print(MES::_war, "<Shader_Variant_Collection> 变体数量(" + std::to_string(total) + ")超过预加载限制(" + std::to_string(max_count) + ")"); return; } std::vector<shader_keyword> enum_keywords; for (const auto& kw : definition_.keywords) { if (kw.type ! = keyword_type::bool_keyword) { enum_keywords.push_back(kw); } } preload_recursive(shader_variant_key(), enum_keywords, 0 | `void` | 未提供说明 |
| `size_t total = definition_.get_total_variant_count()` | 无 | `size_t total = definition_.` | 未提供说明 |
| `print(MES::_war, "<Shader_Variant_Collection> 变体数量(" + std::to_string(total) + ")超过预加载限制(" + std::to_string(max_count) + ")")` | _war: MES::, "<Shader_Variant_Collection> 变体数量(" + std::to_string(total) + ")超过预加载限制(" + std::to_string(max_count) + ")": "<Shader_Variant_Collection> 变体数量(" + std::to_string(total) + ")超过预加载限制(" + std::to_string(max_count) + ")" | `构造` | 未提供说明 |
| `enum_keywords.push_back(kw)` | kw: kw | `enum_keywords.` | 未提供说明 |
| `preload_recursive(shader_variant_key(), enum_keywords, 0)` | shader_variant_key(): shader_variant_key(), enum_keywords: enum_keywords, 0: 0 | `构造` | 未提供说明 |
| `void clear_cache() { variants_.clear(); print(MES::_log, "<Shader_Variant_Collection> 清空变体缓存"); }` | _log: ) { variants_.clear(); print(MES::, "<Shader_Variant_Collection> 清空变体缓存": "<Shader_Variant_Collection> 清空变体缓存" | `void` | 未提供说明 |
| `variants_.clear()` | 无 | `variants_.` | 未提供说明 |
| `print(MES::_log, "<Shader_Variant_Collection> 清空变体缓存")` | _log: MES::, "<Shader_Variant_Collection> 清空变体缓存": "<Shader_Variant_Collection> 清空变体缓存" | `构造` | 未提供说明 |
| `size_t get_cached_count() const { return variants_.size(); }` | ) const { return variants_.size(: ) const { return variants_.size( | `size_t` | 未提供说明 |
| `return variants_.size()` | 无 | `return variants_.` | 未提供说明 |
| `size_t get_total_count() const { return definition_.get_total_variant_count(); }` | ) const { return definition_.get_total_variant_count(: ) const { return definition_.get_total_variant_count( | `size_t` | 未提供说明 |
| `const shader_variant_definition& get_definition() const { return definition_; }` | 无 | `const shader_variant_definition&` | 未提供说明 |
| `const std::string& get_base_source() const { return base_source_; }` | 无 | `const std::string&` | 未提供说明 |
| `std::vector<shader_variant_key> get_all_cached_keys() const { std::vector<shader_variant_key> keys; for (const auto& [hash, shader] : variants_) { for (const auto& [h, k] : key_lookup_) { if (h == hash) { keys.push_back(k); break; } } } return keys; }` | ) const { std::vector<shader_variant_key> keys; for (const auto& [hash, shader] : variants_) { for (const auto& [h, k] : key_lookup_) { if (h =: ) const { std::vector<shader_variant_key> keys; for (const auto& [hash, shader] : variants_) { for (const auto& [h, k] : key_lookup_) { if (h = = hash) { keys.push_back(k | `std::vector<shader_variant_key>` | 未提供说明 |
| `keys.push_back(k)` | k: k | `keys.` | 未提供说明 |
| `shader* compile_variant(const shader_variant_key& key) { if (!compile_func_) { print(MES::_err, "<Shader_Variant_Collection> 未设置编译回调"); return nullptr; } std::vector<std::string> defines = key.to_define_lines(); print(MES::_log, "<Shader_Variant_Collection> 编译变体: " + key.to_define_string()); auto compiled = compile_func_(base_source_, defines); if (!compiled) { print(MES::_err, "<Shader_Variant_Collection> 编译失败"); return nullptr; } size_t hash = key.hash(); variants_[hash] = std::move(compiled); key_lookup_[hash] = key; return variants_[hash].get(); }` | _err: const shader_variant_key& key) { if (!compile_func_) { print(MES::, defines: "<Shader_Variant_Collection> 未设置编译回调"); return nullptr; } std::vector<std::string> = key.to_define_lines(); print(MES::_log, compiled: "<Shader_Variant_Collection> 编译变体: " + key.to_define_string()); auto = compile_func_(base_source_, _err: defines); if (!compiled) { print(MES::, key_lookup_: "<Shader_Variant_Collection> 编译失败"); return nullptr; } size_t hash = key.hash(); variants_[hash] = std::move(compiled); key_lookup_[hash] = key; return variants_[hash].get( | `shader*` | 未提供说明 |
| `print(MES::_err, "<Shader_Variant_Collection> 未设置编译回调")` | _err: MES::, "<Shader_Variant_Collection> 未设置编译回调": "<Shader_Variant_Collection> 未设置编译回调" | `构造` | 未提供说明 |
| `std::vector<std::string> defines = key.to_define_lines()` | 无 | `std::vector<std::string> defines = key.` | 未提供说明 |
| `print(MES::_log, "<Shader_Variant_Collection> 编译变体: " + key.to_define_string())` | _log: MES::, "<Shader_Variant_Collection> 编译变体: " + key.to_define_string(): "<Shader_Variant_Collection> 编译变体: " + key.to_define_string() | `构造` | 未提供说明 |
| `auto compiled = compile_func_(base_source_, defines)` | base_source_: base_source_, defines: defines | `auto compiled =` | 未提供说明 |
| `print(MES::_err, "<Shader_Variant_Collection> 编译失败")` | _err: MES::, "<Shader_Variant_Collection> 编译失败": "<Shader_Variant_Collection> 编译失败" | `构造` | 未提供说明 |
| `variants_[hash] = std::move(compiled)` | compiled: compiled | `variants_[hash] =` | 未提供说明 |
| `void preload_recursive(shader_variant_key current, const std::vector<shader_keyword>& enum_keywords, size_t index) { if (index >= enum_keywords.size()) { for (const auto& kw : definition_.keywords) { if (kw.type == keyword_type::bool_keyword) { current.set_keyword(kw.name, "0"); } } get_or_compile(current); for (const auto& kw : definition_.keywords) { if (kw.type == keyword_type::bool_keyword) { current.set_keyword(kw.name, "1"); } } get_or_compile(current); return; } const auto& kw = enum_keywords[index]; for (const auto& option : kw.options) { current.set_keyword(kw.name, option); preload_recursive(current, enum_keywords, index + 1); } }` | current: shader_variant_key, enum_keywords: const std::vector<shader_keyword>&, kw: size_t index) { if (index >= enum_keywords.size()) { for (const auto& kw : definition_.keywords) { if (kw.type == keyword_type::bool_keyword) { current.set_keyword(kw.name, "0"); } } get_or_compile(current); for (const auto& kw : definition_.keywords) { if (kw.type == keyword_type::bool_keyword) { current.set_keyword(kw.name, "1"); } } get_or_compile(current); return; } const auto& = enum_keywords[index]; for (const auto& option : kw.options) { current.set_keyword(kw.name, option); preload_recursive(current, enum_keywords, index + 1 | `void` | 未提供说明 |
| `current.set_keyword(kw.name, "0")` | name: kw., "0": "0" | `current.` | 未提供说明 |
| `get_or_compile(current)` | current: current | `构造` | 未提供说明 |
| `current.set_keyword(kw.name, "1")` | name: kw., "1": "1" | `current.` | 未提供说明 |
| `current.set_keyword(kw.name, option)` | name: kw., option: option | `current.` | 未提供说明 |
| `preload_recursive(current, enum_keywords, index + 1)` | current: current, enum_keywords: enum_keywords, index + 1: index + 1 | `构造` | 未提供说明 |

### `shader_variant_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::shared_ptr<shader_variant_collection> create_collection( const std::string& name, const std::string& base_source, const shader_variant_definition& definition, shader_compile_callback compile_func)` | name: const std::string&, base_source: const std::string&, definition: const shader_variant_definition&, compile_func: shader_compile_callback | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |
| `void remove_collection(const std::string& name)` | name: const std::string& | `void` | 未提供说明 |
| `public: static shader_variant_manager& get_instance() { static shader_variant_manager instance; return instance; }` | 无 | `public: static shader_variant_manager&` | 未提供说明 |
| `std::shared_ptr<shader_variant_collection> create_collection( const std::string& name, const std::string& base_source, const shader_variant_definition& definition, shader_compile_callback compile_func) { auto collection = std::make_shared<shader_variant_collection>( base_source, definition, std::move(compile_func)); collections_[name] = collection; print(MES::_inf, "<Shader_Variant_Manager> 注册变体集合: " + name); return collection; }` | name: const std::string&, base_source: const std::string&, definition: const shader_variant_definition&, collection: shader_compile_callback compile_func) { auto = std::make_shared<shader_variant_collection>( base_source, definition: definition, collections_: std::move(compile_func)); collections_[name] = collection; print(MES::_inf, name: "<Shader_Variant_Manager> 注册变体集合: " + | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |
| `print(MES::_inf, "<Shader_Variant_Manager> 注册变体集合: " + name)` | _inf: MES::, name: "<Shader_Variant_Manager> 注册变体集合: " + | `构造` | 未提供说明 |
| `std::shared_ptr<shader_variant_collection> get_collection(const std::string& name) const { auto it = collections_.find(name); return it != collections_.end() ? it->second : nullptr; }` | const std::string& name) const { auto it = collections_.find(name); return it !: const std::string& name) const { auto it = collections_.find(name); return it ! = collections_.end( | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |
| `auto it = collections_.find(name)` | name: name | `auto it = collections_.` | 未提供说明 |
| `bool has_collection(const std::string& name) const { return collections_.find(name) != collections_.end(); }` | const std::string& name) const { return collections_.find(name) !: const std::string& name) const { return collections_.find(name) ! = collections_.end( | `bool` | 未提供说明 |
| `return collections_.find(name) != collections_.end()` | name) !: name) ! = collections_.end( | `return collections_.` | 未提供说明 |
| `void remove_collection(const std::string& name) { collections_.erase(name); print(MES::_log, "<Shader_Variant_Manager> 移除变体集合: " + name); }` | _log: const std::string& name) { collections_.erase(name); print(MES::, name: "<Shader_Variant_Manager> 移除变体集合: " + | `void` | 未提供说明 |
| `collections_.erase(name)` | name: name | `collections_.` | 未提供说明 |
| `print(MES::_log, "<Shader_Variant_Manager> 移除变体集合: " + name)` | _log: MES::, name: "<Shader_Variant_Manager> 移除变体集合: " + | `构造` | 未提供说明 |
| `void clear_all() { collections_.clear(); print(MES::_log, "<Shader_Variant_Manager> 清空所有变体集合"); }` | _log: ) { collections_.clear(); print(MES::, "<Shader_Variant_Manager> 清空所有变体集合": "<Shader_Variant_Manager> 清空所有变体集合" | `void` | 未提供说明 |
| `collections_.clear()` | 无 | `collections_.` | 未提供说明 |
| `print(MES::_log, "<Shader_Variant_Manager> 清空所有变体集合")` | _log: MES::, "<Shader_Variant_Manager> 清空所有变体集合": "<Shader_Variant_Manager> 清空所有变体集合" | `构造` | 未提供说明 |
| `size_t get_collection_count() const { return collections_.size(); }` | ) const { return collections_.size(: ) const { return collections_.size( | `size_t` | 未提供说明 |
| `return collections_.size()` | 无 | `return collections_.` | 未提供说明 |
| `std::vector<std::string> get_collection_names() const { std::vector<std::string> names; for (const auto& [name, _] : collections_) { names.push_back(name); } return names; }` | name: ) const { std::vector<std::string> names; for (const auto& [name, _] : collections_) { names.push_back( | `std::vector<std::string>` | 未提供说明 |
| `names.push_back(name)` | name: name | `names.` | 未提供说明 |
| `private: shader_variant_manager() = default` | 无 | `private:` | 未提供说明 |
| `~shader_variant_manager() = default` | 无 | `析构` | 未提供说明 |

### `hash`

继承关系：`:shader_variant_key>`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `size_t operator()(const rhi::shader_variant_key& key) const` | key: )(const rhi::shader_variant_key& | `size_t` | 未提供说明 |
| `return key.hash()` | 无 | `return key.` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `shader_variant_definition create_pbr_definition()` | 无 | `shader_variant_definition` | 未提供说明 |
| `shader_variant_definition create_terrain_definition()` | 无 | `shader_variant_definition` | 未提供说明 |
| `shader_variant_definition create_particle_definition()` | 无 | `shader_variant_definition` | 未提供说明 |
| `shader_variant_definition create_fog_definition()` | 无 | `shader_variant_definition` | 未提供说明 |
| `shader_variant_definition create_shadow_definition()` | 无 | `shader_variant_definition` | 未提供说明 |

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

