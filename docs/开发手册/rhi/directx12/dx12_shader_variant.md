# dx12_shader_variant

> 模块文件：`include/rhi/directx12/dx12_shader_variant.h`（声明） / 无独立 `.cpp`
> 职责：定义 dx12_shader_variant_compiler、dx12_shader_variant_cache、VSInput、VSOutput 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/directx12/dx12_shader_variant.h` 的职责是：定义 dx12_shader_variant_compiler、dx12_shader_variant_cache、VSInput、VSOutput 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `dx12_shader_variant_compiler` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_shader_variant_cache` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `VSInput` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `VSOutput` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_shader_variant.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../shader_variant.h` | 由源码声明引入 |
| `#include` | `dx12_shader.h` | 由源码声明引入 |
| `#include` | `dx12_utils.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `d3d12.h` | 由源码声明引入 |
| `#include` | `d3dcompiler.h` | 由源码声明引入 |
| `#include` | `wrl/client.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `functional` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class dx12_shader_variant_compiler`

无公开字段。

### `class dx12_shader_variant_cache`

无公开字段。

### `struct VSInput`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `ATTRIBUTE0` | `float3 position :` | `见定义` | 未提供说明 |
| `ATTRIBUTE1` | `float3 normal :` | `见定义` | 未提供说明 |
| `ATTRIBUTE2` | `float2 texcoord :` | `见定义` | 未提供说明 |
| `ATTRIBUTE3` | `#ifdef USE_NORMAL_MAP float4 tangent :` | `见定义` | 未提供说明 |
| `endif` | `#` | `见定义` | 未提供说明 |

### `struct VSOutput`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `SV_POSITION` | `float4 position :` | `见定义` | 未提供说明 |
| `TEXCOORD0` | `float3 world_pos :` | `见定义` | 未提供说明 |
| `TEXCOORD1` | `float3 normal :` | `见定义` | 未提供说明 |
| `TEXCOORD2` | `float2 texcoord :` | `见定义` | 未提供说明 |
| `TEXCOORD3` | `#ifdef USE_NORMAL_MAP float3 tangent :` | `见定义` | 未提供说明 |
| `TEXCOORD4` | `float3 bitangent :` | `见定义` | 未提供说明 |
| `endif` | `#` | `见定义` | 未提供说明 |

## 4. API 参考

### `dx12_shader_variant_compiler`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static std::string inject_defines_glsl(const std::string& source, const std::vector<std::string>& defines)` | source: const std::string&, defines: const std::vector<std::string>& | `std::string` | 未提供说明 |
| `public: static std::unique_ptr<shader> compile_with_defines( const std::string& base_source, const std::vector<std::string>& defines) { try { return std::make_unique<dx12_shader>(base_source, "main"); } catch (const rhi_error& e) { print(MES::_err, "<DX12_Shader_Variant> 编译失败: " + std::string(e.what())); return nullptr; } }` | base_source: const std::string&, base_source: const std::vector<std::string>& defines) { try { return std::make_unique<dx12_shader>(, _err: "main"); } catch (const rhi_error& e) { print(MES::, "<DX12_Shader_Variant> 编译失败: " + std::string(e.what()): "<DX12_Shader_Variant> 编译失败: " + std::string(e.what()) | `public: static std::unique_ptr<shader>` | 未提供说明 |
| `print(MES::_err, "<DX12_Shader_Variant> 编译失败: " + std::string(e.what()))` | _err: MES::, "<DX12_Shader_Variant> 编译失败: " + std::string(e.what()): "<DX12_Shader_Variant> 编译失败: " + std::string(e.what()) | `构造` | 未提供说明 |
| `static std::string inject_defines_glsl(const std::string& source, const std::vector<std::string>& defines) { if (defines.empty()) { return source; } std::string define_block; for (const auto& def : defines) { define_block += def + "\n"; } size_t version_pos = source.find("#version"); if (version_pos == std::string::npos) { return define_block + source; } size_t version_end = source.find('\n', version_pos); if (version_end == std::string::npos) { return source + "\n" + define_block; } std::string version_line = source.substr(version_pos, version_end - version_pos + 1); std::string rest_of_source = source.substr(version_end + 1); return version_line + "\n" + define_block + rest_of_source; }` | source: const std::string&, version_end: const std::vector<std::string>& defines) { if (defines.empty()) { return source; } std::string define_block; for (const auto& def : defines) { define_block += def + "\n"; } size_t version_pos = source.find("#version"); if (version_pos == std::string::npos) { return define_block + source; } size_t = source.find('\n', version_line: version_pos); if (version_end == std::string::npos) { return source + "\n" + define_block; } std::string = source.substr(version_pos, rest_of_source: version_end - version_pos + 1); std::string = source.substr(version_end + 1 | `std::string` | 未提供说明 |
| `size_t version_pos = source.find("#version")` | "#version": "#version" | `size_t version_pos = source.` | 未提供说明 |
| `size_t version_end = source.find('\n', version_pos)` | '\n': '\n', version_pos: version_pos | `size_t version_end = source.` | 未提供说明 |
| `std::string version_line = source.substr(version_pos, version_end - version_pos + 1)` | version_pos: version_pos, version_end - version_pos + 1: version_end - version_pos + 1 | `std::string version_line = source.` | 未提供说明 |
| `std::string rest_of_source = source.substr(version_end + 1)` | version_end + 1: version_end + 1 | `std::string rest_of_source = source.` | 未提供说明 |
| `static std::string inject_defines_hlsl(const std::string& source, const std::vector<std::string>& defines) { if (defines.empty()) { return source; } std::string define_block; for (const auto& def : defines) { define_block += def + "\n"; } size_t insert_pos = 0; size_t cbuffer_pos = source.find("cbuffer"); size_t struct_pos = source.find("struct"); size_t constant_pos = source.find("ConstantBuffer"); if (cbuffer_pos != std::string::npos) { insert_pos = cbuffer_pos; } else if (constant_pos != std::string::npos) { insert_pos = constant_pos; } else if (struct_pos != std::string::npos) { insert_pos = struct_pos; } if (insert_pos == 0) { return define_block + source; } return source.substr(0, insert_pos) + "\n" + define_block + "\n" + source.substr(insert_pos); }` | source: const std::string&, const std::vector<std::string>& defines) { if (defines.empty()) { return source; } std::string define_block; for (const auto& def : defines) { define_block += def + "\n"; } size_t insert_pos = 0; size_t cbuffer_pos = source.find("cbuffer"); size_t struct_pos = source.find("struct"); size_t constant_pos = source.find("ConstantBuffer"); if (cbuffer_pos != std::string::npos) { insert_pos = cbuffer_pos; } else if (constant_pos != std::string::npos) { insert_pos = constant_pos; } else if (struct_pos != std::string::npos) { insert_pos = struct_pos; } if (insert_pos =: const std::vector<std::string>& defines) { if (defines.empty()) { return source; } std::string define_block; for (const auto& def : defines) { define_block += def + "\n"; } size_t insert_pos = 0; size_t cbuffer_pos = source.find("cbuffer"); size_t struct_pos = source.find("struct"); size_t constant_pos = source.find("ConstantBuffer"); if (cbuffer_pos != std::string::npos) { insert_pos = cbuffer_pos; } else if (constant_pos != std::string::npos) { insert_pos = constant_pos; } else if (struct_pos != std::string::npos) { insert_pos = struct_pos; } if (insert_pos = = 0) { return define_block + source; } return source.substr(0, insert_pos: insert_pos) + "\n" + define_block + "\n" + source.substr( | `std::string` | 未提供说明 |
| `size_t cbuffer_pos = source.find("cbuffer")` | "cbuffer": "cbuffer" | `size_t cbuffer_pos = source.` | 未提供说明 |
| `size_t struct_pos = source.find("struct")` | "struct": "struct" | `size_t struct_pos = source.` | 未提供说明 |
| `size_t constant_pos = source.find("ConstantBuffer")` | "ConstantBuffer": "ConstantBuffer" | `size_t constant_pos = source.` | 未提供说明 |
| `return source.substr(0, insert_pos) + "\n" + define_block + "\n" + source.substr(insert_pos)` | 0: 0, insert_pos: insert_pos) + "\n" + define_block + "\n" + source.substr( | `return source.` | 未提供说明 |
| `static std::shared_ptr<shader_variant_collection> create_variant_collection( const std::string& name, const std::string& base_source, const shader_variant_definition& definition) { auto compile_func = [](const std::string& src, const std::vector<std::string>& defs) -> std::unique_ptr<shader> { return compile_with_defines(src, defs); }; return shader_variant_manager::get_instance().create_collection( name, base_source, definition, compile_func); }` | name: const std::string&, base_source: const std::string&, compile_func: const shader_variant_definition& definition) { auto = [](const std::string& src, compile_func: const std::vector<std::string>& defs) -> std::unique_ptr<shader> { return compile_with_defines(src, defs); }; return shader_variant_manager::get_instance().create_collection( name, base_source, definition, | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |
| `return compile_with_defines(src, defs)` | src: src, defs: defs | `return` | 未提供说明 |
| `return shader_variant_manager::get_instance().create_collection( name, base_source, definition, compile_func)` | name: ).create_collection(, base_source: base_source, definition: definition, compile_func: compile_func | `return` | 未提供说明 |
| `static ComPtr<ID3DBlob> compile_hlsl_with_defines( const std::string& hlsl_source, shader_stage stage, const std::vector<std::string>& defines, const std::string& entry_point = "main") { const char* target = nullptr; switch (stage) { case shader_stage::vertex: target = "vs_5_1"; break; case shader_stage::fragment: target = "ps_5_1"; break; case shader_stage::geometry: target = "gs_5_1"; break; case shader_stage::compute: target = "cs_5_1"; break; default: return nullptr; } std::vector<D3D_SHADER_MACRO> macros; for (const auto& def : defines) { size_t space_pos = def.find(' '); if (space_pos != std::string::npos) { std::string name = def.substr(0, space_pos); size_t value_start = def.find_first_not_of(' ', space_pos); std::string value = (value_start != std::string::npos) ? def.substr(value_start) : "1"; D3D_SHADER_MACRO macro; macro.Name = _strdup(name.c_str()); macro.Definition = _strdup(value.c_str()); macros.push_back(macro); } else { D3D_SHADER_MACRO macro; macro.Name = _strdup(def.c_str()); macro.Definition = "1"; macros.push_back(macro); } } D3D_SHADER_MACRO null_macro = { nullptr, nullptr }; macros.push_back(null_macro); UINT flags = D3DCOMPILE_ENABLE_STRICTNESS; #ifdef _DEBUG flags \|= D3DCOMPILE_DEBUG \| D3DCOMPILE_SKIP_OPTIMIZATION; #endif ComPtr<ID3DBlob> shader_blob; ComPtr<ID3DBlob> error_blob; HRESULT hr = D3DCompile( hlsl_source.c_str(), hlsl_source.size(), nullptr, macros.data(), nullptr, entry_point.c_str(), target, flags, 0, &shader_blob, &error_blob ); for (auto& macro : macros) { if (macro.Name) free((void*)macro.Name); if (macro.Definition) free((void*)macro.Definition); } if (FAILED(hr)) { std::string error_msg; if (error_blob) { error_msg = static_cast<const char*>(error_blob->GetBufferPointer()); } print(MES::_err, "<DX12_Shader_Variant> HLSL编译失败: " + error_msg); return nullptr; } return shader_blob; }` | hlsl_source: const std::string&, stage: shader_stage, defines: const std::vector<std::string>&, name: const std::string& entry_point = "main") { const char* target = nullptr; switch (stage) { case shader_stage::vertex: target = "vs_5_1"; break; case shader_stage::fragment: target = "ps_5_1"; break; case shader_stage::geometry: target = "gs_5_1"; break; case shader_stage::compute: target = "cs_5_1"; break; default: return nullptr; } std::vector<D3D_SHADER_MACRO> macros; for (const auto& def : defines) { size_t space_pos = def.find(' '); if (space_pos != std::string::npos) { std::string = def.substr(0, value_start: space_pos); size_t = def.find_first_not_of(' ', hr: space_pos); std::string value = (value_start != std::string::npos) ? def.substr(value_start) : "1"; D3D_SHADER_MACRO macro; macro.Name = _strdup(name.c_str()); macro.Definition = _strdup(value.c_str()); macros.push_back(macro); } else { D3D_SHADER_MACRO macro; macro.Name = _strdup(def.c_str()); macro.Definition = "1"; macros.push_back(macro); } } D3D_SHADER_MACRO null_macro = { nullptr, nullptr }; macros.push_back(null_macro); UINT flags = D3DCOMPILE_ENABLE_STRICTNESS; #ifdef _DEBUG flags \|= D3DCOMPILE_DEBUG \| D3DCOMPILE_SKIP_OPTIMIZATION; #endif ComPtr<ID3DBlob> shader_blob; ComPtr<ID3DBlob> error_blob; HRESULT = D3DCompile( hlsl_source.c_str(), hlsl_source.size(): hlsl_source.size(), nullptr: nullptr, macros.data(): macros.data(), nullptr: nullptr, entry_point.c_str(): entry_point.c_str(), target: target, flags: flags, 0: 0, shader_blob: &, error_msg: &error_blob ); for (auto& macro : macros) { if (macro.Name) free((void*)macro.Name); if (macro.Definition) free((void*)macro.Definition); } if (FAILED(hr)) { std::string error_msg; if (error_blob) { = static_cast<const char*>(error_blob->GetBufferPointer()); } print(MES::_err, "<DX12_Shader_Variant> HLSL编译失败: " + error_msg | `ComPtr<ID3DBlob>` | 未提供说明 |
| `size_t space_pos = def.find(' ')` | ' ': ' ' | `size_t space_pos = def.` | 未提供说明 |
| `std::string name = def.substr(0, space_pos)` | 0: 0, space_pos: space_pos | `std::string name = def.` | 未提供说明 |
| `size_t value_start = def.find_first_not_of(' ', space_pos)` | ' ': ' ', space_pos: space_pos | `size_t value_start = def.` | 未提供说明 |
| `macro.Name = _strdup(name.c_str())` | name.c_str(): name.c_str() | `macro.Name =` | 未提供说明 |
| `macro.Definition = _strdup(value.c_str())` | value.c_str(): value.c_str() | `macro.Definition =` | 未提供说明 |
| `macros.push_back(macro)` | macro: macro | `macros.` | 未提供说明 |
| `macro.Name = _strdup(def.c_str())` | def.c_str(): def.c_str() | `macro.Name =` | 未提供说明 |
| `macros.push_back(null_macro)` | null_macro: null_macro | `macros.` | 未提供说明 |
| `HRESULT hr = D3DCompile( hlsl_source.c_str(), hlsl_source.size(), nullptr, macros.data(), nullptr, entry_point.c_str(), target, flags, 0, &shader_blob, &error_blob )` | hlsl_source.c_str(): hlsl_source.c_str(), hlsl_source.size(): hlsl_source.size(), nullptr: nullptr, macros.data(): macros.data(), nullptr: nullptr, entry_point.c_str(): entry_point.c_str(), target: target, flags: flags, 0: 0, shader_blob: &, error_blob: & | `HRESULT hr =` | 未提供说明 |
| `if (macro.Name) free((void*)macro.Name)` | Name: macro.Name) free((void*)macro. | `构造` | 未提供说明 |
| `if (macro.Definition) free((void*)macro.Definition)` | Definition: macro.Definition) free((void*)macro. | `构造` | 未提供说明 |
| `print(MES::_err, "<DX12_Shader_Variant> HLSL编译失败: " + error_msg)` | _err: MES::, error_msg: "<DX12_Shader_Variant> HLSL编译失败: " + | `构造` | 未提供说明 |

### `dx12_shader_variant_cache`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `dx12_shader* get_shader(const shader_variant_key& key)` | key: const shader_variant_key& | `dx12_shader*` | 未提供说明 |
| `void clear_cache()` | 无 | `void` | 未提供说明 |
| `const shader_variant_definition& get_definition() const` | 无 | `const shader_variant_definition&` | 未提供说明 |
| `public: dx12_shader_variant_cache(const std::string& name, const std::string& base_source, const shader_variant_definition& definition) : name_(name) { collection_ = dx12_shader_variant_compiler::create_variant_collection( name, base_source, definition); }` | name: const std::string&, base_source: const std::string&, collection_: const shader_variant_definition& definition) : name_(name) { = dx12_shader_variant_compiler::create_variant_collection( name, base_source: base_source, definition: definition | `public:` | 未提供说明 |
| `collection_ = dx12_shader_variant_compiler::create_variant_collection( name, base_source, definition)` | name: name, base_source: base_source, definition: definition | `collection_ =` | 未提供说明 |
| `dx12_shader* get_shader(const shader_variant_key& key) { if (!collection_) return nullptr; auto* shader_ptr = collection_->get_or_compile(key); if (!shader_ptr) return nullptr; return dynamic_cast<dx12_shader*>(shader_ptr); }` | shader_ptr: const shader_variant_key& key) { if (!collection_) return nullptr; auto* = collection_->get_or_compile(key); if (!shader_ptr) return nullptr; return dynamic_cast<dx12_shader*>(shader_ptr | `dx12_shader*` | 未提供说明 |
| `auto* shader_ptr = collection_->get_or_compile(key)` | key: key | `auto* shader_ptr = collection_->` | 未提供说明 |
| `dx12_shader* get_default_shader() { if (!collection_) return nullptr; auto* shader_ptr = collection_->get_default(); if (!shader_ptr) return nullptr; return dynamic_cast<dx12_shader*>(shader_ptr); }` | shader_ptr: ) { if (!collection_) return nullptr; auto* = collection_->get_default(); if (!shader_ptr) return nullptr; return dynamic_cast<dx12_shader*>(shader_ptr | `dx12_shader*` | 未提供说明 |
| `auto* shader_ptr = collection_->get_default()` | 无 | `auto* shader_ptr = collection_->` | 未提供说明 |
| `void clear_cache() { if (collection_) { collection_->clear_cache(); } }` | ) { if (collection_) { collection_->clear_cache(: ) { if (collection_) { collection_->clear_cache( | `void` | 未提供说明 |
| `size_t get_cached_count() const { return collection_ ? collection_->get_cached_count() : 0; }` | ) const { return collection_ ? collection_->get_cached_count(: ) const { return collection_ ? collection_->get_cached_count( | `size_t` | 未提供说明 |
| `const shader_variant_definition& get_definition() const { static shader_variant_definition empty_def; return collection_ ? collection_->get_definition() : empty_def; }` | ) const { static shader_variant_definition empty_def; return collection_ ? collection_->get_definition(: ) const { static shader_variant_definition empty_def; return collection_ ? collection_->get_definition( | `const shader_variant_definition&` | 未提供说明 |
| `std::shared_ptr<shader_variant_collection> get_collection() const { return collection_; }` | 无 | `std::shared_ptr<shader_variant_collection>` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::string create_pbr_hlsl_source()` | 无 | `std::string` | 未提供说明 |
| `cbuffer PerFrame : register(b0)` | b0: b0 | `cbuffer PerFrame :` | 未提供说明 |
| `cbuffer PerObject : register(b1)` | b1: b1 | `cbuffer PerObject :` | 未提供说明 |
| `cbuffer Material : register(b2)` | b2: b2 | `cbuffer Material :` | 未提供说明 |
| `Texture2D u_base_color_map : register(t0)` | t0: t0 | `Texture2D u_base_color_map :` | 未提供说明 |
| `SamplerState u_base_color_sampler : register(s0)` | s0: s0 | `SamplerState u_base_color_sampler :` | 未提供说明 |
| `Texture2D u_metallic_map : register(t1)` | t1: t1 | `Texture2D u_metallic_map :` | 未提供说明 |
| `SamplerState u_metallic_sampler : register(s1)` | s1: s1 | `SamplerState u_metallic_sampler :` | 未提供说明 |
| `Texture2D u_roughness_map : register(t2)` | t2: t2 | `Texture2D u_roughness_map :` | 未提供说明 |
| `SamplerState u_roughness_sampler : register(s2)` | s2: s2 | `SamplerState u_roughness_sampler :` | 未提供说明 |
| `Texture2D u_normal_map : register(t3)` | t3: t3 | `Texture2D u_normal_map :` | 未提供说明 |
| `SamplerState u_normal_sampler : register(s3)` | s3: s3 | `SamplerState u_normal_sampler :` | 未提供说明 |
| `Texture2D u_occlusion_map : register(t4)` | t4: t4 | `Texture2D u_occlusion_map :` | 未提供说明 |
| `SamplerState u_occlusion_sampler : register(s4)` | s4: s4 | `SamplerState u_occlusion_sampler :` | 未提供说明 |
| `Texture2D u_emissive_map : register(t5)` | t5: t5 | `Texture2D u_emissive_map :` | 未提供说明 |
| `SamplerState u_emissive_sampler : register(s5)` | s5: s5 | `SamplerState u_emissive_sampler :` | 未提供说明 |
| `float DistributionGGX(float3 N, float3 H, float roughness)` | N: float3, H: float3, roughness: float | `float` | 未提供说明 |
| `float GeometrySchlickGGX(float NdotV, float roughness)` | NdotV: float, roughness: float | `float` | 未提供说明 |
| `float GeometrySmith(float3 N, float3 V, float3 L, float roughness)` | N: float3, V: float3, L: float3, roughness: float | `float` | 未提供说明 |
| `float3 FresnelSchlick(float cosTheta, float3 F0)` | cosTheta: float, F0: float3 | `float3` | 未提供说明 |
| `VSOutput VSMain(VSInput input)` | input: VSInput | `VSOutput` | 未提供说明 |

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

