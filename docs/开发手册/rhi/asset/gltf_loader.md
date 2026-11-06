# gltf_loader

> 模块文件：`include/rhi/asset/gltf_loader.h`（声明） / 无独立 `.cpp`
> 职责：定义 gltf_loader、load_result、load_config、glb_header、glb_chunk_header 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/asset/gltf_loader.h` 的职责是：定义 gltf_loader、load_result、load_config、glb_header、glb_chunk_header 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gltf_loader` | 支持glTF 2.0格式(.gltf和.glb) | 具体后端或调用方按接口使用 |
| `load_result` | 加载结果 | 具体后端或调用方按接口使用 |
| `load_config` | 加载配置 | 具体后端或调用方按接口使用 |
| `glb_header` | 读取GLB头部（12字节） | 具体后端或调用方按接口使用 |
| `glb_chunk_header` | 读取JSON块头部 | 具体后端或调用方按接口使用 |

设计要点：

- `gltf_loader`：支持glTF 2.0格式(.gltf和.glb)
- `load_result`：加载结果
- `load_config`：加载配置
- `glb_header`：读取GLB头部（12字节）

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/asset/gltf_loader.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `mesh_data.h` | 由源码声明引入 |
| `#include` | `material_data.h` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `fstream` | 由源码声明引入 |
| `#include` | `sstream` | 由源码声明引入 |
| `#include` | `cstring` | 由源码声明引入 |
| `#include` | `nlohmann/json.hpp` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `gltf_component_type`

glTF组件类型枚举

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `byte_type` | `5120` | GL_BYTE |
| `unsigned_byte_type` | `5121` | GL_UNSIGNED_BYTE |
| `short_type` | `5122` | GL_SHORT |
| `unsigned_short_type` | `5123` | GL_UNSIGNED_SHORT |
| `unsigned_int_type` | `5125` | GL_UNSIGNED_INT |
| `float_type` | `5126` | GL_FLOAT |

### `gltf_accessor_type`

glTF访问器类型

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `scalar` | `0` | 1 个分量 |
| `vec2` | `1` | 2 个分量 |
| `vec3` | `2` | 3 个分量 |
| `vec4` | `3` | 4 个分量 |
| `mat2` | `4` | 4 个分量（2x2 矩阵） |
| `mat3` | `5` | 9 个分量（3x3 矩阵） |
| `mat4` | `6` | 16 个分量（4x4 矩阵） |

### `class gltf_loader`

支持glTF 2.0格式(.gltf和.glb)

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `load_config` | `; struct` | `见定义` | 加载配置 |

### `struct load_result`

加载结果

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `success` | `bool` | `见定义` | 未提供说明 |
| `error_message` | `std::string` | `见定义` | 未提供说明 |
| `meshes` | `std::vector<mesh_data>` | `见定义` | 未提供说明 |
| `materials` | `std::vector<material_data>` | `见定义` | 未提供说明 |
| `texture_paths` | `std::vector<std::string>` | `见定义` | 未提供说明 |

### `struct load_config`

加载配置

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `calculate_normals` | `bool` | `见定义` | 是否计算法线(如果缺失) |
| `calculate_tangents` | `bool` | `见定义` | 是否计算切线(如果缺失) |
| `flip_uvs` | `bool` | `见定义` | 是否翻转UV坐标 |
| `optimize_meshes` | `bool` | `见定义` | 是否优化网格 |
| `scale` | `float` | `见定义` | 缩放因子 |

### `struct glb_header`

读取GLB头部（12字节）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `magic` | `uint32_t` | `见定义` | 魔数 0x46546C67 ("glTF") |
| `version` | `uint32_t` | `见定义` | 版本号，应为2 |
| `length` | `uint32_t` | `见定义` | 文件总长度 |

### `struct glb_chunk_header`

读取JSON块头部

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `chunk_length` | `uint32_t` | `见定义` | 未提供说明 |
| `chunk_type` | `uint32_t` | `见定义` | 0x4E4F534A ("JSON") 或 0x004E4942 ("BIN\0") |

## 4. API 参考

### `gltf_loader`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `std::string base_dir = get_directory(file_path); std::vector<std::vector<uint8_t>> buffers; if (!load_buffers(json, base_dir, buffers))` | file_path); std::vector<std::vector<uint8_t>> buffers; if (!load_buffers(json, base_dir, buffers): file_path); std::vector<std::vector<uint8_t>> buffers; if (!load_buffers(json, base_dir, buffers) | `std::string base_dir =` | 获取文件目录 |
| `bool load_buffers(const nlohmann::json& json, const std::string& base_dir, std::vector<std::vector<uint8_t>>& buffers)` | json: const nlohmann::json&, base_dir: const std::string&, buffers: std::vector<std::vector<uint8_t>>& | `bool` | 未提供说明 |
| `; std::vector<glm::vec3> positions; std::vector<glm::vec3> normals; std::vector<glm::vec2> tex_coords; std::vector<glm::vec4> tangents; if (attributes.contains("POSITION"))` | attributes.contains("POSITION"): attributes.contains("POSITION") | `; std::vector<glm::vec3> positions; std::vector<glm::vec3> normals; std::vector<glm::vec2> tex_coords; std::vector<glm::vec4> tangents;` | 未提供说明 |
| `load_result() : success(false) {}` | false: ) : success( | `构造` | 未提供说明 |
| `bool is_valid() const { return success && !meshes.empty(); }` | ) const { return success && !meshes.empty(: ) const { return success && !meshes.empty( | `bool` | 未提供说明 |
| `return success && !meshes.empty()` | 无 | `return success && !meshes.` | 未提供说明 |
| `load_config() : calculate_normals(true) , calculate_tangents(true) , flip_uvs(false) , optimize_meshes(false) , scale(1.0f) { }` | f: ) : calculate_normals(true) , calculate_tangents(true) , flip_uvs(false) , optimize_meshes(false) , scale(1.0 | `构造` | 未提供说明 |
| `gltf_loader() = default` | 无 | `构造` | 构造函数 |
| `load_result load(const std::string& file_path, const load_config& config = load_config()) { load_result result; std::string extension = get_file_extension(file_path); if (extension == ".gltf") { result = load_gltf(file_path, config); } else if (extension == ".glb") { result = load_glb(file_path, config); } else { result.error_message = "不支持的文件格式: " + extension; return result; } return result; }` | file_path: const std::string&, result: const load_config& config = load_config()) { load_result result; std::string extension = get_file_extension(file_path); if (extension == ".gltf") { = load_gltf(file_path, result: config); } else if (extension == ".glb") { = load_glb(file_path, config: config | `load_result` | 加载glTF文件 |
| `std::string extension = get_file_extension(file_path)` | file_path: file_path | `std::string extension =` | 检查文件扩展名 |
| `result = load_gltf(file_path, config)` | file_path: file_path, config: config | `result =` | 未提供说明 |
| `result = load_glb(file_path, config)` | file_path: file_path, config: config | `result =` | 未提供说明 |
| `private: load_result load_gltf(const std::string& file_path, const load_config& config) { load_result result; std::ifstream file(file_path); if (!file.is_open()) { result.error_message = "无法打开文件: " + file_path; return result; } nlohmann::json json; try { file >> json; } catch (const std::exception& e) { result.error_message = "JSON解析失败: " + std::string(e.what()); return result; } std::string base_dir = get_directory(file_path); std::vector<std::vector<uint8_t>> buffers; if (!load_buffers(json, base_dir, buffers)) { result.error_message = "缓冲区数据加载失败"; return result; } if (json.contains("materials")) { result.materials = extract_materials(json["materials"]); } if (json.contains("meshes")) { result.meshes = extract_meshes(json, json["meshes"], buffers, config); } if (json.contains("images")) { result.texture_paths = extract_texture_paths(json["images"], base_dir); } result.success = true; return result; }` | file_path: const std::string&, texture_paths: const load_config& config) { load_result result; std::ifstream file(file_path); if (!file.is_open()) { result.error_message = "无法打开文件: " + file_path; return result; } nlohmann::json json; try { file >> json; } catch (const std::exception& e) { result.error_message = "JSON解析失败: " + std::string(e.what()); return result; } std::string base_dir = get_directory(file_path); std::vector<std::vector<uint8_t>> buffers; if (!load_buffers(json, base_dir, buffers)) { result.error_message = "缓冲区数据加载失败"; return result; } if (json.contains("materials")) { result.materials = extract_materials(json["materials"]); } if (json.contains("meshes")) { result.meshes = extract_meshes(json, json["meshes"], buffers, config); } if (json.contains("images")) { result. = extract_texture_paths(json["images"], base_dir | `private: load_result` | 加载.gltf文件(JSON格式) |
| `std::ifstream file(file_path)` | file_path: file_path | `std::ifstream` | 读取JSON文件 |
| `result.error_message = "JSON解析失败: " + std::string(e.what())` | e.what(): e.what() | `result.error_message = "JSON解析失败: " +` | 未提供说明 |
| `std::string base_dir = get_directory(file_path)` | file_path: file_path | `std::string base_dir =` | 获取文件目录 |
| `result.materials = extract_materials(json["materials"])` | json: json["materials"] | `result.materials =` | 未提供说明 |
| `result.meshes = extract_meshes(json, json["meshes"], buffers, config)` | json: json, json: json["meshes"], buffers: buffers, config: config | `result.meshes =` | 未提供说明 |
| `result.texture_paths = extract_texture_paths(json["images"], base_dir)` | json: json["images"], base_dir: base_dir | `result.texture_paths =` | 未提供说明 |
| `load_result load_glb(const std::string& file_path, const load_config& config) { load_result result; std::ifstream file(file_path, std::ios::binary); if (!file.is_open()) { result.error_message = "无法打开文件: " + file_path; return result; } struct glb_header { uint32_t magic; uint32_t version; uint32_t length; } header; file.read(reinterpret_cast<char*>(&header), sizeof(header)); if (header.magic != 0x46546C67) { result.error_message = "无效的GLB文件：魔数不匹配"; return result; } if (header.version != 2) { result.error_message = "不支持的GLB版本：" + std::to_string(header.version); return result; } struct glb_chunk_header { uint32_t chunk_length; uint32_t chunk_type; } json_chunk_header; file.read(reinterpret_cast<char*>(&json_chunk_header), sizeof(json_chunk_header)); if (json_chunk_header.chunk_type != 0x4E4F534A) { result.error_message = "GLB文件格式错误：第一个块不是JSON"; return result; } std::vector<char> json_data(json_chunk_header.chunk_length); file.read(json_data.data(), json_chunk_header.chunk_length); nlohmann::json json; try { json = nlohmann::json::parse(json_data.data(), json_data.data() + json_data.size()); } catch (const std::exception& e) { result.error_message = "GLB JSON解析失败: " + std::string(e.what()); return result; } std::vector<std::vector<uint8_t>> buffers; if (file.peek() != std::ifstream::traits_type::eof()) { glb_chunk_header bin_chunk_header; file.read(reinterpret_cast<char*>(&bin_chunk_header), sizeof(bin_chunk_header)); if (bin_chunk_header.chunk_type == 0x004E4942) { std::vector<uint8_t> bin_data(bin_chunk_header.chunk_length); file.read(reinterpret_cast<char*>(bin_data.data()), bin_chunk_header.chunk_length); buffers.push_back(std::move(bin_data)); } } std::string base_dir = get_directory(file_path); if (json.contains("buffers")) { for (size_t i = buffers.size(); i < json["buffers"].size(); ++i) { const auto& buffer_json = json["buffers"][i]; if (buffer_json.contains("uri")) { std::string uri = buffer_json["uri"]; std::string buffer_path = base_dir + "/" + uri; std::ifstream buffer_file(buffer_path, std::ios::binary); if (buffer_file.is_open()) { buffer_file.seekg(0, std::ios::end); size_t file_size = buffer_file.tellg(); buffer_file.seekg(0, std::ios::beg); std::vector<uint8_t> buffer_data(file_size); buffer_file.read(reinterpret_cast<char*>(buffer_data.data()), file_size); buffers.push_back(std::move(buffer_data)); } } } } if (json.contains("materials")) { result.materials = extract_materials(json["materials"]); } if (json.contains("meshes")) { result.meshes = extract_meshes(json, json["meshes"], buffers, config); } if (json.contains("images")) { result.texture_paths = extract_texture_paths(json["images"], base_dir); } result.success = true; return result; }` | file_path: const std::string&, file_path: const load_config& config) { load_result result; std::ifstream file(, error_message: std::ios::binary); if (!file.is_open()) { result. = "无法打开文件: " + file_path; return result; } struct glb_header { uint32_t magic; uint32_t version; uint32_t length; } header; file.read(reinterpret_cast<char*>(&header), error_message: sizeof(header)); if (header.magic != 0x46546C67) { result.error_message = "无效的GLB文件：魔数不匹配"; return result; } if (header.version != 2) { result. = "不支持的GLB版本：" + std::to_string(header.version); return result; } struct glb_chunk_header { uint32_t chunk_length; uint32_t chunk_type; } json_chunk_header; file.read(reinterpret_cast<char*>(&json_chunk_header), error_message: sizeof(json_chunk_header)); if (json_chunk_header.chunk_type != 0x4E4F534A) { result. = "GLB文件格式错误：第一个块不是JSON"; return result; } std::vector<char> json_data(json_chunk_header.chunk_length); file.read(json_data.data(), json: json_chunk_header.chunk_length); nlohmann::json json; try { = nlohmann::json::parse(json_data.data(), json_data.data() + json_data.size()); } catch (const std::exception& e) { result.error_message = "GLB JSON解析失败: " + std::string(e.what()); return result; } std::vector<std::vector<uint8_t>> buffers; if (file.peek() !: json_data.data() + json_data.size()); } catch (const std::exception& e) { result.error_message = "GLB JSON解析失败: " + std::string(e.what()); return result; } std::vector<std::vector<uint8_t>> buffers; if (file.peek() ! = std::ifstream::traits_type::eof()) { glb_chunk_header bin_chunk_header; file.read(reinterpret_cast<char*>(&bin_chunk_header), sizeof(bin_chunk_header)); if (bin_chunk_header.chunk_type =: sizeof(bin_chunk_header)); if (bin_chunk_header.chunk_type = = 0x004E4942) { std::vector<uint8_t> bin_data(bin_chunk_header.chunk_length); file.read(reinterpret_cast<char*>(bin_data.data()), texture_paths: bin_chunk_header.chunk_length); buffers.push_back(std::move(bin_data)); } } std::string base_dir = get_directory(file_path); if (json.contains("buffers")) { for (size_t i = buffers.size(); i < json["buffers"].size(); ++i) { const auto& buffer_json = json["buffers"][i]; if (buffer_json.contains("uri")) { std::string uri = buffer_json["uri"]; std::string buffer_path = base_dir + "/" + uri; std::ifstream buffer_file(buffer_path, std::ios::binary); if (buffer_file.is_open()) { buffer_file.seekg(0, std::ios::end); size_t file_size = buffer_file.tellg(); buffer_file.seekg(0, std::ios::beg); std::vector<uint8_t> buffer_data(file_size); buffer_file.read(reinterpret_cast<char*>(buffer_data.data()), file_size); buffers.push_back(std::move(buffer_data)); } } } } if (json.contains("materials")) { result.materials = extract_materials(json["materials"]); } if (json.contains("meshes")) { result.meshes = extract_meshes(json, json["meshes"], buffers, config); } if (json.contains("images")) { result. = extract_texture_paths(json["images"], base_dir | `load_result` | 加载.glb文件(二进制格式) |
| `std::ifstream file(file_path, std::ios::binary)` | file_path: file_path, binary: std::ios:: | `std::ifstream` | 打开文件 |
| `file.read(reinterpret_cast<char*>(&header), sizeof(header))` | reinterpret_cast<char*>(&header): reinterpret_cast<char*>(&header), sizeof(header): sizeof(header) | `file.` | 未提供说明 |
| `result.error_message = "不支持的GLB版本：" + std::to_string(header.version)` | version: header. | `result.error_message = "不支持的GLB版本：" +` | 未提供说明 |
| `file.read(reinterpret_cast<char*>(&json_chunk_header), sizeof(json_chunk_header))` | reinterpret_cast<char*>(&json_chunk_header): reinterpret_cast<char*>(&json_chunk_header), sizeof(json_chunk_header): sizeof(json_chunk_header) | `file.` | 未提供说明 |
| `std::vector<char> json_data(json_chunk_header.chunk_length)` | chunk_length: json_chunk_header. | `std::vector<char>` | 读取JSON数据 |
| `file.read(json_data.data(), json_chunk_header.chunk_length)` | json_data.data(): json_data.data(), chunk_length: json_chunk_header. | `file.` | 未提供说明 |
| `json = nlohmann::json::parse(json_data.data(), json_data.data() + json_data.size())` | json_data.data(): json_data.data(), json_data.data() + json_data.size(): json_data.data() + json_data.size() | `json =` | 未提供说明 |
| `file.read(reinterpret_cast<char*>(&bin_chunk_header), sizeof(bin_chunk_header))` | reinterpret_cast<char*>(&bin_chunk_header): reinterpret_cast<char*>(&bin_chunk_header), sizeof(bin_chunk_header): sizeof(bin_chunk_header) | `file.` | 未提供说明 |
| `std::vector<uint8_t> bin_data(bin_chunk_header.chunk_length)` | chunk_length: bin_chunk_header. | `std::vector<uint8_t>` | 未提供说明 |
| `file.read(reinterpret_cast<char*>(bin_data.data()), bin_chunk_header.chunk_length)` | reinterpret_cast<char*>(bin_data.data()): reinterpret_cast<char*>(bin_data.data()), chunk_length: bin_chunk_header. | `file.` | 未提供说明 |
| `buffers.push_back(std::move(bin_data))` | std::move(bin_data): std::move(bin_data) | `buffers.` | 未提供说明 |
| `for (size_t i = buffers.size()` | i: size_t = buffers.size( | `构造` | 未提供说明 |
| `i < json["buffers"].size()` | 无 | `i < json["buffers"].` | 未提供说明 |
| `std::ifstream buffer_file(buffer_path, std::ios::binary)` | buffer_path: buffer_path, binary: std::ios:: | `std::ifstream` | 未提供说明 |
| `buffer_file.seekg(0, std::ios::end)` | 0: 0, end: std::ios:: | `buffer_file.` | 未提供说明 |
| `size_t file_size = buffer_file.tellg()` | 无 | `size_t file_size = buffer_file.` | 未提供说明 |
| `std::vector<uint8_t> buffer_data(file_size)` | file_size: file_size | `std::vector<uint8_t>` | 未提供说明 |
| `buffer_file.read(reinterpret_cast<char*>(buffer_data.data()), file_size)` | reinterpret_cast<char*>(buffer_data.data()): reinterpret_cast<char*>(buffer_data.data()), file_size: file_size | `buffer_file.` | 未提供说明 |
| `buffers.push_back(std::move(buffer_data))` | std::move(buffer_data): std::move(buffer_data) | `buffers.` | 未提供说明 |
| `bool load_buffers(const nlohmann::json& json, const std::string& base_dir, std::vector<std::vector<uint8_t>>& buffers) { if (!json.contains("buffers")) { return true; } for (const auto& buffer_json : json["buffers"]) { std::vector<uint8_t> buffer_data; if (buffer_json.contains("uri")) { std::string uri = buffer_json["uri"]; std::string buffer_path = base_dir + "/" + uri; std::ifstream file(buffer_path, std::ios::binary); if (!file.is_open()) { return false; } file.seekg(0, std::ios::end); size_t file_size = file.tellg(); file.seekg(0, std::ios::beg); buffer_data.resize(file_size); file.read(reinterpret_cast<char*>(buffer_data.data()), file_size); buffers.push_back(std::move(buffer_data)); } } return true; }` | json: const nlohmann::json&, base_dir: const std::string&, buffer_path: std::vector<std::vector<uint8_t>>& buffers) { if (!json.contains("buffers")) { return true; } for (const auto& buffer_json : json["buffers"]) { std::vector<uint8_t> buffer_data; if (buffer_json.contains("uri")) { std::string uri = buffer_json["uri"]; std::string = base_dir + "/" + uri; std::ifstream file(buffer_path, std::ios::binary); if (!file.is_open()) { return false; } file.seekg(0: std::ios::binary); if (!file.is_open()) { return false; } file.seekg(0, file_size: std::ios::end); size_t = file.tellg(); file.seekg(0, std::ios::beg); buffer_data.resize(file_size); file.read(reinterpret_cast<char*>(buffer_data.data()): std::ios::beg); buffer_data.resize(file_size); file.read(reinterpret_cast<char*>(buffer_data.data()), file_size); buffers.push_back(std::move(buffer_data): file_size); buffers.push_back(std::move(buffer_data) | `bool` | 加载缓冲区数据 |
| `std::ifstream file(buffer_path, std::ios::binary)` | buffer_path: buffer_path, binary: std::ios:: | `std::ifstream` | 读取二进制文件 |
| `buffer_data.resize(file_size)` | file_size: file_size | `buffer_data.` | 读取数据 |
| `std::vector<material_data> extract_materials(const nlohmann::json& materials_json) { std::vector<material_data> materials; for (const auto& mat_json : materials_json) { material_data mat; if (mat_json.contains("name")) { mat.name = mat_json["name"]; } if (mat_json.contains("pbrMetallicRoughness")) { const auto& pbr = mat_json["pbrMetallicRoughness"]; if (pbr.contains("baseColorFactor")) { auto color = pbr["baseColorFactor"]; mat.base_color_factor = glm::vec4( color[0], color[1], color[2], color[3] ); } if (pbr.contains("metallicFactor")) { mat.metallic_factor = pbr["metallicFactor"]; } if (pbr.contains("roughnessFactor")) { mat.roughness_factor = pbr["roughnessFactor"]; } if (pbr.contains("baseColorTexture")) { const auto& tex = pbr["baseColorTexture"]; if (tex.contains("index")) { mat.base_color_texture.path = std::to_string(tex["index"].get<int>()); } } if (pbr.contains("metallicRoughnessTexture")) { const auto& tex = pbr["metallicRoughnessTexture"]; if (tex.contains("index")) { mat.metallic_roughness_texture.path = std::to_string(tex["index"].get<int>()); } } } if (mat_json.contains("normalTexture")) { const auto& tex = mat_json["normalTexture"]; if (tex.contains("index")) { mat.normal_texture.path = std::to_string(tex["index"].get<int>()); } if (tex.contains("scale")) { mat.normal_scale = tex["scale"]; } } if (mat_json.contains("occlusionTexture")) { const auto& tex = mat_json["occlusionTexture"]; if (tex.contains("index")) { mat.occlusion_texture.path = std::to_string(tex["index"].get<int>()); } if (tex.contains("strength")) { mat.occlusion_strength = tex["strength"]; } } if (mat_json.contains("emissiveFactor")) { auto emissive = mat_json["emissiveFactor"]; mat.emissive_factor = glm::vec3( emissive[0], emissive[1], emissive[2] ); } if (mat_json.contains("emissiveTexture")) { const auto& tex = mat_json["emissiveTexture"]; if (tex.contains("index")) { mat.emissive_texture.path = std::to_string(tex["index"].get<int>()); } } if (mat_json.contains("alphaMode")) { std::string mode = mat_json["alphaMode"]; if (mode == "OPAQUE") { mat.alpha_mode_value = alpha_mode::opaque; } else if (mode == "MASK") { mat.alpha_mode_value = alpha_mode::mask; } else if (mode == "BLEND") { mat.alpha_mode_value = alpha_mode::blend; } } if (mat_json.contains("alphaCutoff")) { mat.alpha_cutoff = mat_json["alphaCutoff"]; } if (mat_json.contains("doubleSided")) { mat.double_sided = mat_json["doubleSided"]; } materials.push_back(mat); } return materials; }` | base_color_factor: const nlohmann::json& materials_json) { std::vector<material_data> materials; for (const auto& mat_json : materials_json) { material_data mat; if (mat_json.contains("name")) { mat.name = mat_json["name"]; } if (mat_json.contains("pbrMetallicRoughness")) { const auto& pbr = mat_json["pbrMetallicRoughness"]; if (pbr.contains("baseColorFactor")) { auto color = pbr["baseColorFactor"]; mat. = glm::vec4( color[0], color: color[1], color: color[2], emissive_factor: color[3] ); } if (pbr.contains("metallicFactor")) { mat.metallic_factor = pbr["metallicFactor"]; } if (pbr.contains("roughnessFactor")) { mat.roughness_factor = pbr["roughnessFactor"]; } if (pbr.contains("baseColorTexture")) { const auto& tex = pbr["baseColorTexture"]; if (tex.contains("index")) { mat.base_color_texture.path = std::to_string(tex["index"].get<int>()); } } if (pbr.contains("metallicRoughnessTexture")) { const auto& tex = pbr["metallicRoughnessTexture"]; if (tex.contains("index")) { mat.metallic_roughness_texture.path = std::to_string(tex["index"].get<int>()); } } } if (mat_json.contains("normalTexture")) { const auto& tex = mat_json["normalTexture"]; if (tex.contains("index")) { mat.normal_texture.path = std::to_string(tex["index"].get<int>()); } if (tex.contains("scale")) { mat.normal_scale = tex["scale"]; } } if (mat_json.contains("occlusionTexture")) { const auto& tex = mat_json["occlusionTexture"]; if (tex.contains("index")) { mat.occlusion_texture.path = std::to_string(tex["index"].get<int>()); } if (tex.contains("strength")) { mat.occlusion_strength = tex["strength"]; } } if (mat_json.contains("emissiveFactor")) { auto emissive = mat_json["emissiveFactor"]; mat. = glm::vec3( emissive[0], emissive: emissive[1], double_sided: emissive[2] ); } if (mat_json.contains("emissiveTexture")) { const auto& tex = mat_json["emissiveTexture"]; if (tex.contains("index")) { mat.emissive_texture.path = std::to_string(tex["index"].get<int>()); } } if (mat_json.contains("alphaMode")) { std::string mode = mat_json["alphaMode"]; if (mode == "OPAQUE") { mat.alpha_mode_value = alpha_mode::opaque; } else if (mode == "MASK") { mat.alpha_mode_value = alpha_mode::mask; } else if (mode == "BLEND") { mat.alpha_mode_value = alpha_mode::blend; } } if (mat_json.contains("alphaCutoff")) { mat.alpha_cutoff = mat_json["alphaCutoff"]; } if (mat_json.contains("doubleSided")) { mat. = mat_json["doubleSided"]; } materials.push_back(mat | `std::vector<material_data>` | 提取材质 |
| `mat.base_color_factor = glm::vec4( color[0], color[1], color[2], color[3] )` | color: color[0], color: color[1], color: color[2], color: color[3] | `mat.base_color_factor =` | 未提供说明 |
| `mat.base_color_texture.path = std::to_string(tex["index"].get<int>())` | tex["index"].get<int>(): tex["index"].get<int>() | `mat.base_color_texture.path =` | 未提供说明 |
| `mat.emissive_factor = glm::vec3( emissive[0], emissive[1], emissive[2] )` | emissive: emissive[0], emissive: emissive[1], emissive: emissive[2] | `mat.emissive_factor =` | 未提供说明 |
| `materials.push_back(mat)` | mat: mat | `materials.` | 未提供说明 |
| `std::vector<mesh_data> extract_meshes(const nlohmann::json& json, const nlohmann::json& meshes_json, const std::vector<std::vector<uint8_t>>& buffers, const load_config& config) { std::vector<mesh_data> meshes; for (const auto& mesh_json : meshes_json) { mesh_data mesh; if (mesh_json.contains("name")) { mesh.name = mesh_json["name"]; } if (mesh_json.contains("primitives")) { for (const auto& prim_json : mesh_json["primitives"]) { sub_mesh sub; sub.material_index = prim_json.value("material", -1); extract_primitive_data(json, prim_json, buffers, mesh, sub, config); mesh.sub_meshes.push_back(sub); } } mesh.calculate_bounds(); if (config.calculate_normals) { mesh.calculate_normals(); } if (config.calculate_tangents) { mesh.calculate_tangents(); } meshes.push_back(mesh); } return meshes; }` | json: const nlohmann::json&, meshes_json: const nlohmann::json&, buffers: const std::vector<std::vector<uint8_t>>&, material_index: const load_config& config) { std::vector<mesh_data> meshes; for (const auto& mesh_json : meshes_json) { mesh_data mesh; if (mesh_json.contains("name")) { mesh.name = mesh_json["name"]; } if (mesh_json.contains("primitives")) { for (const auto& prim_json : mesh_json["primitives"]) { sub_mesh sub; sub. = prim_json.value("material", json: -1); extract_primitive_data(, prim_json: prim_json, buffers: buffers, mesh: mesh, sub: sub, mesh: config); mesh.sub_meshes.push_back(sub); } } mesh.calculate_bounds(); if (config.calculate_normals) { mesh.calculate_normals(); } if (config.calculate_tangents) { mesh.calculate_tangents(); } meshes.push_back( | `std::vector<mesh_data>` | 提取网格 |
| `sub.material_index = prim_json.value("material", -1)` | "material": "material", -1: -1 | `sub.material_index = prim_json.` | 未提供说明 |
| `extract_primitive_data(json, prim_json, buffers, mesh, sub, config)` | json: json, prim_json: prim_json, buffers: buffers, mesh: mesh, sub: sub, config: config | `构造` | 提取顶点和索引数据 |
| `mesh.sub_meshes.push_back(sub)` | sub: sub | `mesh.sub_meshes.` | 未提供说明 |
| `mesh.calculate_bounds()` | 无 | `mesh.` | 计算包围盒 |
| `mesh.calculate_normals()` | 无 | `mesh.` | 未提供说明 |
| `mesh.calculate_tangents()` | 无 | `mesh.` | 未提供说明 |
| `meshes.push_back(mesh)` | mesh: mesh | `meshes.` | 未提供说明 |
| `void extract_primitive_data(const nlohmann::json& json, const nlohmann::json& prim_json, const std::vector<std::vector<uint8_t>>& buffers, mesh_data& mesh, sub_mesh& sub, const load_config& config) { if (!prim_json.contains("attributes")) { return; } const auto& attributes = prim_json["attributes"]; auto get_accessor = [&json](int index) -> const nlohmann::json& { return json["accessors"][index]; }; auto get_buffer_view = [&json](int index) -> const nlohmann::json& { return json["bufferViews"][index]; }; std::vector<glm::vec3> positions; std::vector<glm::vec3> normals; std::vector<glm::vec2> tex_coords; std::vector<glm::vec4> tangents; if (attributes.contains("POSITION")) { int pos_accessor_index = attributes["POSITION"]; extract_accessor_data_vec3(get_accessor(pos_accessor_index), get_buffer_view, buffers, positions); } if (attributes.contains("NORMAL")) { int norm_accessor_index = attributes["NORMAL"]; extract_accessor_data_vec3(get_accessor(norm_accessor_index), get_buffer_view, buffers, normals); } if (attributes.contains("TEXCOORD_0")) { int uv_accessor_index = attributes["TEXCOORD_0"]; extract_accessor_data_vec2(get_accessor(uv_accessor_index), get_buffer_view, buffers, tex_coords); } if (attributes.contains("TANGENT")) { int tan_accessor_index = attributes["TANGENT"]; extract_accessor_data_vec4(get_accessor(tan_accessor_index), get_buffer_view, buffers, tangents); } sub.vertex_start = static_cast<uint32_t>(mesh.vertices.size()); for (size_t i = 0; i < positions.size(); ++i) { vertex v; v.position = positions[i] * config.scale; if (i < normals.size()) { v.normal = normals[i]; } if (i < tex_coords.size()) { v.tex_coord = tex_coords[i]; if (config.flip_uvs) { v.tex_coord.y = 1.0f - v.tex_coord.y; } } if (i < tangents.size()) { v.tangent = tangents[i]; } mesh.vertices.push_back(v); } sub.vertex_count = static_cast<uint32_t>(positions.size()); if (prim_json.contains("indices")) { int index_accessor_index = prim_json["indices"]; std::vector<uint32_t> indices; extract_accessor_data_indices(get_accessor(index_accessor_index), get_buffer_view, buffers, indices); sub.index_start = static_cast<uint32_t>(mesh.indices.size()); mesh.indices.insert(mesh.indices.end(), indices.begin(), indices.end()); sub.index_count = static_cast<uint32_t>(indices.size()); } else { sub.index_start = static_cast<uint32_t>(mesh.indices.size()); for (uint32_t i = 0; i < sub.vertex_count; ++i) { mesh.indices.push_back(sub.vertex_start + i); } sub.index_count = sub.vertex_count; } }` | json: const nlohmann::json&, prim_json: const nlohmann::json&, buffers: const std::vector<std::vector<uint8_t>>&, mesh: mesh_data&, sub: sub_mesh&, i: const load_config& config) { if (!prim_json.contains("attributes")) { return; } const auto& attributes = prim_json["attributes"]; auto get_accessor = [&json](int index) -> const nlohmann::json& { return json["accessors"][index]; }; auto get_buffer_view = [&json](int index) -> const nlohmann::json& { return json["bufferViews"][index]; }; std::vector<glm::vec3> positions; std::vector<glm::vec3> normals; std::vector<glm::vec2> tex_coords; std::vector<glm::vec4> tangents; if (attributes.contains("POSITION")) { int pos_accessor_index = attributes["POSITION"]; extract_accessor_data_vec3(get_accessor(pos_accessor_index), get_buffer_view, buffers, positions); } if (attributes.contains("NORMAL")) { int norm_accessor_index = attributes["NORMAL"]; extract_accessor_data_vec3(get_accessor(norm_accessor_index), get_buffer_view, buffers, normals); } if (attributes.contains("TEXCOORD_0")) { int uv_accessor_index = attributes["TEXCOORD_0"]; extract_accessor_data_vec2(get_accessor(uv_accessor_index), get_buffer_view, buffers, tex_coords); } if (attributes.contains("TANGENT")) { int tan_accessor_index = attributes["TANGENT"]; extract_accessor_data_vec4(get_accessor(tan_accessor_index), get_buffer_view, buffers, tangents); } sub.vertex_start = static_cast<uint32_t>(mesh.vertices.size()); for (size_t i = 0; i < positions.size(); ++i) { vertex v; v.position = positions[i] * config.scale; if (i < normals.size()) { v.normal = normals[i]; } if (i < tex_coords.size()) { v.tex_coord = tex_coords[i]; if (config.flip_uvs) { v.tex_coord.y = 1.0f - v.tex_coord.y; } } if (i < tangents.size()) { v.tangent = tangents[i]; } mesh.vertices.push_back(v); } sub.vertex_count = static_cast<uint32_t>(positions.size()); if (prim_json.contains("indices")) { int index_accessor_index = prim_json["indices"]; std::vector<uint32_t> indices; extract_accessor_data_indices(get_accessor(index_accessor_index), get_buffer_view, buffers, indices); sub.index_start = static_cast<uint32_t>(mesh.indices.size()); mesh.indices.insert(mesh.indices.end(), indices.begin(), indices.end()); sub.index_count = static_cast<uint32_t>(indices.size()); } else { sub.index_start = static_cast<uint32_t>(mesh.indices.size()); for (uint32_t = 0; i < sub.vertex_count; ++i) { mesh.indices.push_back(sub.vertex_start + i | `void` | 提取原语数据 |
| `extract_accessor_data_vec3(get_accessor(pos_accessor_index), get_buffer_view, buffers, positions)` | get_accessor(pos_accessor_index): get_accessor(pos_accessor_index), get_buffer_view: get_buffer_view, buffers: buffers, positions: positions | `构造` | 未提供说明 |
| `extract_accessor_data_vec3(get_accessor(norm_accessor_index), get_buffer_view, buffers, normals)` | get_accessor(norm_accessor_index): get_accessor(norm_accessor_index), get_buffer_view: get_buffer_view, buffers: buffers, normals: normals | `构造` | 未提供说明 |
| `extract_accessor_data_vec2(get_accessor(uv_accessor_index), get_buffer_view, buffers, tex_coords)` | get_accessor(uv_accessor_index): get_accessor(uv_accessor_index), get_buffer_view: get_buffer_view, buffers: buffers, tex_coords: tex_coords | `构造` | 未提供说明 |
| `extract_accessor_data_vec4(get_accessor(tan_accessor_index), get_buffer_view, buffers, tangents)` | get_accessor(tan_accessor_index): get_accessor(tan_accessor_index), get_buffer_view: get_buffer_view, buffers: buffers, tangents: tangents | `构造` | 未提供说明 |
| `mesh.vertices.push_back(v)` | v: v | `mesh.vertices.` | 未提供说明 |
| `extract_accessor_data_indices(get_accessor(index_accessor_index), get_buffer_view, buffers, indices)` | get_accessor(index_accessor_index): get_accessor(index_accessor_index), get_buffer_view: get_buffer_view, buffers: buffers, indices: indices | `构造` | 未提供说明 |
| `mesh.indices.insert(mesh.indices.end(), indices.begin(), indices.end())` | mesh.indices.end(): mesh.indices.end(), indices.begin(): indices.begin(), indices.end(): indices.end() | `mesh.indices.` | 未提供说明 |
| `mesh.indices.push_back(sub.vertex_start + i)` | i: sub.vertex_start + | `mesh.indices.` | 未提供说明 |
| `static size_t get_component_type_size(int component_type) { switch (component_type) { case 5120: return 1; case 5121: return 1; case 5122: return 2; case 5123: return 2; case 5125: return 4; case 5126: return 4; default: return 0; } }` | component_type: int component_type) { switch ( | `size_t` | 获取组件类型大小（字节） |
| `static size_t get_type_component_count(const std::string& type) { if (type == "SCALAR") return 1; if (type == "VEC2") return 2; if (type == "VEC3") return 3; if (type == "VEC4") return 4; if (type == "MAT2") return 4; if (type == "MAT3") return 9; if (type == "MAT4") return 16; return 0; }` | const std::string& type) { if (type == "SCALAR") return 1; if (type == "VEC2") return 2; if (type == "VEC3") return 3; if (type == "VEC4") return 4; if (type == "MAT2") return 4; if (type == "MAT3") return 9; if (type =: const std::string& type) { if (type == "SCALAR") return 1; if (type == "VEC2") return 2; if (type == "VEC3") return 3; if (type == "VEC4") return 4; if (type == "MAT2") return 4; if (type == "MAT3") return 9; if (type = = "MAT4" | `size_t` | 获取访问器类型的分量数量 |
| `static float read_scalar(const uint8_t* data, int component_type) { switch (component_type) { case 5120: return static_cast<float>(*reinterpret_cast<const int8_t*>(data)); case 5121: return static_cast<float>(*reinterpret_cast<const uint8_t*>(data)); case 5122: return static_cast<float>(*reinterpret_cast<const int16_t*>(data)); case 5123: return static_cast<float>(*reinterpret_cast<const uint16_t*>(data)); case 5125: return static_cast<float>(*reinterpret_cast<const uint32_t*>(data)); case 5126: return *reinterpret_cast<const float*>(data); default: return 0.0f; } }` | data: const uint8_t*, data: int component_type) { switch (component_type) { case 5120: return static_cast<float>(*reinterpret_cast<const int8_t*>(data)); case 5121: return static_cast<float>(*reinterpret_cast<const uint8_t*>(data)); case 5122: return static_cast<float>(*reinterpret_cast<const int16_t*>(data)); case 5123: return static_cast<float>(*reinterpret_cast<const uint16_t*>(data)); case 5125: return static_cast<float>(*reinterpret_cast<const uint32_t*>(data)); case 5126: return *reinterpret_cast<const float*>( | `float` | 读取标量值 |
| `void extract_accessor_data_vec3(const nlohmann::json& accessor, const std::function<const nlohmann::json&(int)>& get_buffer_view, const std::vector<std::vector<uint8_t>>& buffers, std::vector<glm::vec3>& output) { if (!accessor.contains("bufferView")) { return; } int buffer_view_index = accessor["bufferView"]; const auto& buffer_view = get_buffer_view(buffer_view_index); int buffer_index = buffer_view["buffer"]; if (buffer_index >= static_cast<int>(buffers.size())) { return; } const auto& buffer_data = buffers[buffer_index]; size_t byte_offset = buffer_view.value("byteOffset", 0); size_t accessor_offset = accessor.value("byteOffset", 0); size_t total_offset = byte_offset + accessor_offset; int component_type = accessor["componentType"]; size_t count = accessor["count"]; std::string type = accessor["type"]; size_t component_size = get_component_type_size(component_type); size_t component_count = get_type_component_count(type); size_t element_size = component_size * component_count; size_t stride = buffer_view.value("byteStride", element_size); output.reserve(count); for (size_t i = 0; i < count; ++i) { const uint8_t* element_ptr = buffer_data.data() + total_offset + i * stride; glm::vec3 value(0.0f); for (size_t j = 0; j < component_count && j < 3; ++j) { value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type); } output.push_back(value); } }` | accessor: const nlohmann::json&, get_buffer_view: const std::function<const nlohmann::json&(int)>&, buffers: const std::vector<std::vector<uint8_t>>&, value: std::vector<glm::vec3>& output) { if (!accessor.contains("bufferView")) { return; } int buffer_view_index = accessor["bufferView"]; const auto& buffer_view = get_buffer_view(buffer_view_index); int buffer_index = buffer_view["buffer"]; if (buffer_index >= static_cast<int>(buffers.size())) { return; } const auto& buffer_data = buffers[buffer_index]; size_t byte_offset = buffer_view.value("byteOffset", 0); size_t accessor_offset = accessor.value("byteOffset", 0); size_t total_offset = byte_offset + accessor_offset; int component_type = accessor["componentType"]; size_t count = accessor["count"]; std::string type = accessor["type"]; size_t component_size = get_component_type_size(component_type); size_t component_count = get_type_component_count(type); size_t element_size = component_size * component_count; size_t stride = buffer_view.value("byteStride", element_size); output.reserve(count); for (size_t i = 0; i < count; ++i) { const uint8_t* element_ptr = buffer_data.data() + total_offset + i * stride; glm::vec3 value(0.0f); for (size_t j = 0; j < component_count && j < 3; ++j) { value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type); } output.push_back(value | `void` | 提取VEC3数据 |
| `const auto& buffer_view = get_buffer_view(buffer_view_index)` | buffer_view_index: buffer_view_index | `const auto& buffer_view =` | 未提供说明 |
| `size_t byte_offset = buffer_view.value("byteOffset", 0)` | "byteOffset": "byteOffset", 0: 0 | `size_t byte_offset = buffer_view.` | 获取偏移和大小 |
| `size_t component_size = get_component_type_size(component_type)` | component_type: component_type | `size_t component_size =` | 计算步长 |
| `size_t component_count = get_type_component_count(type)` | type: type | `size_t component_count =` | 未提供说明 |
| `size_t stride = buffer_view.value("byteStride", element_size)` | "byteStride": "byteStride", element_size: element_size | `size_t stride = buffer_view.` | 未提供说明 |
| `output.reserve(count)` | count: count | `output.` | 提取数据 |
| `glm::vec3 value(0.0f)` | f: 0.0 | `glm::vec3` | 未提供说明 |
| `value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type)` | j)]: j)] = read_scalar(element_ptr + j * component_size, component_type | `value[` | 未提供说明 |
| `output.push_back(value)` | value: value | `output.` | 未提供说明 |
| `void extract_accessor_data_vec2(const nlohmann::json& accessor, const std::function<const nlohmann::json&(int)>& get_buffer_view, const std::vector<std::vector<uint8_t>>& buffers, std::vector<glm::vec2>& output) { if (!accessor.contains("bufferView")) { return; } int buffer_view_index = accessor["bufferView"]; const auto& buffer_view = get_buffer_view(buffer_view_index); int buffer_index = buffer_view["buffer"]; if (buffer_index >= static_cast<int>(buffers.size())) { return; } const auto& buffer_data = buffers[buffer_index]; size_t byte_offset = buffer_view.value("byteOffset", 0); size_t accessor_offset = accessor.value("byteOffset", 0); size_t total_offset = byte_offset + accessor_offset; int component_type = accessor["componentType"]; size_t count = accessor["count"]; std::string type = accessor["type"]; size_t component_size = get_component_type_size(component_type); size_t component_count = get_type_component_count(type); size_t element_size = component_size * component_count; size_t stride = buffer_view.value("byteStride", element_size); output.reserve(count); for (size_t i = 0; i < count; ++i) { const uint8_t* element_ptr = buffer_data.data() + total_offset + i * stride; glm::vec2 value(0.0f); for (size_t j = 0; j < component_count && j < 2; ++j) { value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type); } output.push_back(value); } }` | accessor: const nlohmann::json&, get_buffer_view: const std::function<const nlohmann::json&(int)>&, buffers: const std::vector<std::vector<uint8_t>>&, value: std::vector<glm::vec2>& output) { if (!accessor.contains("bufferView")) { return; } int buffer_view_index = accessor["bufferView"]; const auto& buffer_view = get_buffer_view(buffer_view_index); int buffer_index = buffer_view["buffer"]; if (buffer_index >= static_cast<int>(buffers.size())) { return; } const auto& buffer_data = buffers[buffer_index]; size_t byte_offset = buffer_view.value("byteOffset", 0); size_t accessor_offset = accessor.value("byteOffset", 0); size_t total_offset = byte_offset + accessor_offset; int component_type = accessor["componentType"]; size_t count = accessor["count"]; std::string type = accessor["type"]; size_t component_size = get_component_type_size(component_type); size_t component_count = get_type_component_count(type); size_t element_size = component_size * component_count; size_t stride = buffer_view.value("byteStride", element_size); output.reserve(count); for (size_t i = 0; i < count; ++i) { const uint8_t* element_ptr = buffer_data.data() + total_offset + i * stride; glm::vec2 value(0.0f); for (size_t j = 0; j < component_count && j < 2; ++j) { value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type); } output.push_back(value | `void` | 提取VEC2数据 |
| `void extract_accessor_data_vec4(const nlohmann::json& accessor, const std::function<const nlohmann::json&(int)>& get_buffer_view, const std::vector<std::vector<uint8_t>>& buffers, std::vector<glm::vec4>& output) { if (!accessor.contains("bufferView")) { return; } int buffer_view_index = accessor["bufferView"]; const auto& buffer_view = get_buffer_view(buffer_view_index); int buffer_index = buffer_view["buffer"]; if (buffer_index >= static_cast<int>(buffers.size())) { return; } const auto& buffer_data = buffers[buffer_index]; size_t byte_offset = buffer_view.value("byteOffset", 0); size_t accessor_offset = accessor.value("byteOffset", 0); size_t total_offset = byte_offset + accessor_offset; int component_type = accessor["componentType"]; size_t count = accessor["count"]; std::string type = accessor["type"]; size_t component_size = get_component_type_size(component_type); size_t component_count = get_type_component_count(type); size_t element_size = component_size * component_count; size_t stride = buffer_view.value("byteStride", element_size); output.reserve(count); for (size_t i = 0; i < count; ++i) { const uint8_t* element_ptr = buffer_data.data() + total_offset + i * stride; glm::vec4 value(0.0f); for (size_t j = 0; j < component_count && j < 4; ++j) { value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type); } output.push_back(value); } }` | accessor: const nlohmann::json&, get_buffer_view: const std::function<const nlohmann::json&(int)>&, buffers: const std::vector<std::vector<uint8_t>>&, value: std::vector<glm::vec4>& output) { if (!accessor.contains("bufferView")) { return; } int buffer_view_index = accessor["bufferView"]; const auto& buffer_view = get_buffer_view(buffer_view_index); int buffer_index = buffer_view["buffer"]; if (buffer_index >= static_cast<int>(buffers.size())) { return; } const auto& buffer_data = buffers[buffer_index]; size_t byte_offset = buffer_view.value("byteOffset", 0); size_t accessor_offset = accessor.value("byteOffset", 0); size_t total_offset = byte_offset + accessor_offset; int component_type = accessor["componentType"]; size_t count = accessor["count"]; std::string type = accessor["type"]; size_t component_size = get_component_type_size(component_type); size_t component_count = get_type_component_count(type); size_t element_size = component_size * component_count; size_t stride = buffer_view.value("byteStride", element_size); output.reserve(count); for (size_t i = 0; i < count; ++i) { const uint8_t* element_ptr = buffer_data.data() + total_offset + i * stride; glm::vec4 value(0.0f); for (size_t j = 0; j < component_count && j < 4; ++j) { value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type); } output.push_back(value | `void` | 提取VEC4数据 |
| `void extract_accessor_data_indices(const nlohmann::json& accessor, const std::function<const nlohmann::json&(int)>& get_buffer_view, const std::vector<std::vector<uint8_t>>& buffers, std::vector<uint32_t>& output) { if (!accessor.contains("bufferView")) { return; } int buffer_view_index = accessor["bufferView"]; const auto& buffer_view = get_buffer_view(buffer_view_index); int buffer_index = buffer_view["buffer"]; if (buffer_index >= static_cast<int>(buffers.size())) { return; } const auto& buffer_data = buffers[buffer_index]; size_t byte_offset = buffer_view.value("byteOffset", 0); size_t accessor_offset = accessor.value("byteOffset", 0); size_t total_offset = byte_offset + accessor_offset; int component_type = accessor["componentType"]; size_t count = accessor["count"]; size_t component_size = get_component_type_size(component_type); output.reserve(count); for (size_t i = 0; i < count; ++i) { const uint8_t* element_ptr = buffer_data.data() + total_offset + i * component_size; output.push_back(static_cast<uint32_t>(read_scalar(element_ptr, component_type))); } }` | accessor: const nlohmann::json&, get_buffer_view: const std::function<const nlohmann::json&(int)>&, buffers: const std::vector<std::vector<uint8_t>>&, element_ptr: std::vector<uint32_t>& output) { if (!accessor.contains("bufferView")) { return; } int buffer_view_index = accessor["bufferView"]; const auto& buffer_view = get_buffer_view(buffer_view_index); int buffer_index = buffer_view["buffer"]; if (buffer_index >= static_cast<int>(buffers.size())) { return; } const auto& buffer_data = buffers[buffer_index]; size_t byte_offset = buffer_view.value("byteOffset", 0); size_t accessor_offset = accessor.value("byteOffset", 0); size_t total_offset = byte_offset + accessor_offset; int component_type = accessor["componentType"]; size_t count = accessor["count"]; size_t component_size = get_component_type_size(component_type); output.reserve(count); for (size_t i = 0; i < count; ++i) { const uint8_t* = buffer_data.data() + total_offset + i * component_size; output.push_back(static_cast<uint32_t>(read_scalar(element_ptr, component_type)) | `void` | 提取索引数据 |
| `output.push_back(static_cast<uint32_t>(read_scalar(element_ptr, component_type)))` | static_cast<uint32_t>(read_scalar(element_ptr, component_type)): static_cast<uint32_t>(read_scalar(element_ptr, component_type)) | `output.` | 未提供说明 |
| `std::vector<std::string> extract_texture_paths(const nlohmann::json& images_json, const std::string& base_dir) { std::vector<std::string> paths; for (const auto& image_json : images_json) { std::string path; if (image_json.contains("uri")) { path = base_dir + "/" + image_json["uri"].get<std::string>(); } paths.push_back(path); } return paths; }` | images_json: const nlohmann::json&, path: const std::string& base_dir) { std::vector<std::string> paths; for (const auto& image_json : images_json) { std::string path; if (image_json.contains("uri")) { = base_dir + "/" + image_json["uri"].get<std::string>(); } paths.push_back(path | `std::vector<std::string>` | 提取纹理路径 |
| `paths.push_back(path)` | path: path | `paths.` | 未提供说明 |
| `std::string get_file_extension(const std::string& path) { size_t pos = path.find_last_of('.'); if (pos != std::string::npos) { std::string ext = path.substr(pos); for (char& c : ext) { c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); } return ext; } return ""; }` | c: const std::string& path) { size_t pos = path.find_last_of('.'); if (pos != std::string::npos) { std::string ext = path.substr(pos); for (char& c : ext) { = static_cast<char>(std::tolower(static_cast<unsigned char>(c)) | `std::string` | 工具函数 |
| `size_t pos = path.find_last_of('.')` | '.': '.' | `size_t pos = path.` | 未提供说明 |
| `std::string ext = path.substr(pos)` | pos: pos | `std::string ext = path.` | 未提供说明 |
| `std::string get_directory(const std::string& path) { size_t pos = path.find_last_of("/\\"); if (pos != std::string::npos) { return path.substr(0, pos); } return "."; }` | const std::string& path) { size_t pos = path.find_last_of("/\\"); if (pos !: const std::string& path) { size_t pos = path.find_last_of("/\\"); if (pos ! = std::string::npos) { return path.substr(0, pos: pos | `std::string` | 未提供说明 |
| `size_t pos = path.find_last_of("/\\")` | "/\\": "/\\" | `size_t pos = path.` | 未提供说明 |
| `return path.substr(0, pos)` | 0: 0, pos: pos | `return path.` | 未提供说明 |

### `load_result`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `load_result() : success(false)` | false: ) : success( | `构造` | 未提供说明 |
| `bool is_valid() const` | 无 | `bool` | 未提供说明 |
| `bool is_valid() const { return success && !meshes.empty(); }` | ) const { return success && !meshes.empty(: ) const { return success && !meshes.empty( | `bool` | 未提供说明 |
| `return success && !meshes.empty()` | 无 | `return success && !meshes.` | 未提供说明 |

### `load_config`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `load_config() : calculate_normals(true) , calculate_tangents(true) , flip_uvs(false) , optimize_meshes(false) , scale(1.0f)` | f: ) : calculate_normals(true) , calculate_tangents(true) , flip_uvs(false) , optimize_meshes(false) , scale(1.0 | `构造` | 未提供说明 |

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

