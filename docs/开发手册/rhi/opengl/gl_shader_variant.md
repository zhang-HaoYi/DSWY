# gl_shader_variant

> 模块文件：`include/rhi/opengl/gl_shader_variant.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_shader_variant_compiler、gl_shader_variant_cache 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_shader_variant.h` 的职责是：定义 gl_shader_variant_compiler、gl_shader_variant_cache 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_shader_variant_compiler` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `gl_shader_variant_cache` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_shader_variant.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../shader_variant.h` | 由源码声明引入 |
| `#include` | `gl_shader.h` | 由源码声明引入 |
| `#include` | `gl_utils.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_shader_variant_compiler`

无公开字段。

### `class gl_shader_variant_cache`

无公开字段。

## 4. API 参考

### `gl_shader_variant_compiler`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static std::string inject_defines(const std::string& source, const std::vector<std::string>& defines)` | source: const std::string&, defines: const std::vector<std::string>& | `std::string` | 未提供说明 |
| `public: static std::unique_ptr<shader> compile_with_defines( const std::string& base_source, const std::vector<std::string>& defines) { std::string modified_source = inject_defines(base_source, defines); try { return std::make_unique<gl_shader>(modified_source, "main"); } catch (const rhi_error& e) { print(MES::_err, "<GL_Shader_Variant> 编译失败: " + std::string(e.what())); return nullptr; } }` | base_source: const std::string&, modified_source: const std::vector<std::string>& defines) { std::string = inject_defines(base_source, modified_source: defines); try { return std::make_unique<gl_shader>(, _err: "main"); } catch (const rhi_error& e) { print(MES::, "<GL_Shader_Variant> 编译失败: " + std::string(e.what()): "<GL_Shader_Variant> 编译失败: " + std::string(e.what()) | `public: static std::unique_ptr<shader>` | 未提供说明 |
| `std::string modified_source = inject_defines(base_source, defines)` | base_source: base_source, defines: defines | `std::string modified_source =` | 未提供说明 |
| `print(MES::_err, "<GL_Shader_Variant> 编译失败: " + std::string(e.what()))` | _err: MES::, "<GL_Shader_Variant> 编译失败: " + std::string(e.what()): "<GL_Shader_Variant> 编译失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `static std::string inject_defines(const std::string& source, const std::vector<std::string>& defines) { if (defines.empty()) { return source; } std::string define_block; for (const auto& def : defines) { define_block += def + "\n"; } size_t version_pos = source.find("#version"); if (version_pos == std::string::npos) { return define_block + source; } size_t version_end = source.find('\n', version_pos); if (version_end == std::string::npos) { return source + "\n" + define_block; } std::string version_line = source.substr(version_pos, version_end - version_pos + 1); std::string rest_of_source = source.substr(version_end + 1); return version_line + "\n" + define_block + rest_of_source; }` | source: const std::string&, version_end: const std::vector<std::string>& defines) { if (defines.empty()) { return source; } std::string define_block; for (const auto& def : defines) { define_block += def + "\n"; } size_t version_pos = source.find("#version"); if (version_pos == std::string::npos) { return define_block + source; } size_t = source.find('\n', version_line: version_pos); if (version_end == std::string::npos) { return source + "\n" + define_block; } std::string = source.substr(version_pos, rest_of_source: version_end - version_pos + 1); std::string = source.substr(version_end + 1 | `std::string` | 未提供说明 |
| `size_t version_pos = source.find("#version")` | "#version": "#version" | `size_t version_pos = source.` | 未提供说明 |
| `size_t version_end = source.find('\n', version_pos)` | '\n': '\n', version_pos: version_pos | `size_t version_end = source.` | 未提供说明 |
| `std::string version_line = source.substr(version_pos, version_end - version_pos + 1)` | version_pos: version_pos, version_end - version_pos + 1: version_end - version_pos + 1 | `std::string version_line = source.` | 未提供说明 |
| `std::string rest_of_source = source.substr(version_end + 1)` | version_end + 1: version_end + 1 | `std::string rest_of_source = source.` | 未提供说明 |
| `static std::shared_ptr<shader_variant_collection> create_variant_collection( const std::string& name, const std::string& base_source, const shader_variant_definition& definition) { auto compile_func = [](const std::string& src, const std::vector<std::string>& defs) -> std::unique_ptr<shader> { return compile_with_defines(src, defs); }; return shader_variant_manager::get_instance().create_collection( name, base_source, definition, compile_func); }` | name: const std::string&, base_source: const std::string&, compile_func: const shader_variant_definition& definition) { auto = [](const std::string& src, compile_func: const std::vector<std::string>& defs) -> std::unique_ptr<shader> { return compile_with_defines(src, defs); }; return shader_variant_manager::get_instance().create_collection( name, base_source, definition, | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |
| `return compile_with_defines(src, defs)` | src: src, defs: defs | `return` | 未提供说明 |
| `return shader_variant_manager::get_instance().create_collection( name, base_source, definition, compile_func)` | name: ).create_collection(, base_source: base_source, definition: definition, compile_func: compile_func | `return` | 未提供说明 |

### `gl_shader_variant_cache`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `gl_shader* get_shader(const shader_variant_key& key)` | key: const shader_variant_key& | `gl_shader*` | 未提供说明 |
| `void clear_cache()` | 无 | `void` | 未提供说明 |
| `const shader_variant_definition& get_definition() const` | 无 | `const shader_variant_definition&` | 未提供说明 |
| `public: gl_shader_variant_cache(const std::string& name, const std::string& base_source, const shader_variant_definition& definition) : name_(name) { collection_ = gl_shader_variant_compiler::create_variant_collection( name, base_source, definition); }` | name: const std::string&, base_source: const std::string&, collection_: const shader_variant_definition& definition) : name_(name) { = gl_shader_variant_compiler::create_variant_collection( name, base_source: base_source, definition: definition | `public:` | 未提供说明 |
| `collection_ = gl_shader_variant_compiler::create_variant_collection( name, base_source, definition)` | name: name, base_source: base_source, definition: definition | `collection_ =` | 未提供说明 |
| `gl_shader* get_shader(const shader_variant_key& key) { if (!collection_) return nullptr; auto* shader_ptr = collection_->get_or_compile(key); if (!shader_ptr) return nullptr; return dynamic_cast<gl_shader*>(shader_ptr); }` | shader_ptr: const shader_variant_key& key) { if (!collection_) return nullptr; auto* = collection_->get_or_compile(key); if (!shader_ptr) return nullptr; return dynamic_cast<gl_shader*>(shader_ptr | `gl_shader*` | 未提供说明 |
| `auto* shader_ptr = collection_->get_or_compile(key)` | key: key | `auto* shader_ptr = collection_->` | 未提供说明 |
| `gl_shader* get_default_shader() { if (!collection_) return nullptr; auto* shader_ptr = collection_->get_default(); if (!shader_ptr) return nullptr; return dynamic_cast<gl_shader*>(shader_ptr); }` | shader_ptr: ) { if (!collection_) return nullptr; auto* = collection_->get_default(); if (!shader_ptr) return nullptr; return dynamic_cast<gl_shader*>(shader_ptr | `gl_shader*` | 未提供说明 |
| `auto* shader_ptr = collection_->get_default()` | 无 | `auto* shader_ptr = collection_->` | 未提供说明 |
| `void clear_cache() { if (collection_) { collection_->clear_cache(); } }` | ) { if (collection_) { collection_->clear_cache(: ) { if (collection_) { collection_->clear_cache( | `void` | 未提供说明 |
| `size_t get_cached_count() const { return collection_ ? collection_->get_cached_count() : 0; }` | ) const { return collection_ ? collection_->get_cached_count(: ) const { return collection_ ? collection_->get_cached_count( | `size_t` | 未提供说明 |
| `const shader_variant_definition& get_definition() const { static shader_variant_definition empty_def; return collection_ ? collection_->get_definition() : empty_def; }` | ) const { static shader_variant_definition empty_def; return collection_ ? collection_->get_definition(: ) const { static shader_variant_definition empty_def; return collection_ ? collection_->get_definition( | `const shader_variant_definition&` | 未提供说明 |
| `std::shared_ptr<shader_variant_collection> get_collection() const { return collection_; }` | 无 | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::string create_pbr_shader_source()` | 无 | `std::string` | 未提供说明 |
| `void main()` | 无 | `void` | 未提供说明 |
| `float distribution_ggx(vec3 N, vec3 H, float roughness)` | N: vec3, H: vec3, roughness: float | `float` | 未提供说明 |
| `float geometry_schlick_ggx(float NdotV, float roughness)` | NdotV: float, roughness: float | `float` | 未提供说明 |
| `float geometry_smith(vec3 N, vec3 V, vec3 L, float roughness)` | N: vec3, V: vec3, L: vec3, roughness: float | `float` | 未提供说明 |
| `vec3 fresnel_schlick(float cosTheta, vec3 F0)` | cosTheta: float, F0: vec3 | `vec3` | 未提供说明 |
| `void main()` | 无 | `void` | 未提供说明 |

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

