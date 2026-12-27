#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file gltf_loader.h
 * @deprecated 模型解析职责已移交 engine::asset 模型层（engine::asset::modelDispatcher 分发 +
 * engine 自研 glTF/GLB 解析 gltf_model，见 docs/开发手册/engine/asset/model/；D11 裁决
 * 「不复用本加载器」）。本头保留不删不迁；「rhi/asset 退役/回归后端抽象层」另立 backlog
 * （2026-10-23 用户裁决），勿在新代码使用。本次仅加注，代码逻辑零改动。
 */

#include "mesh_data.h"
#include "material_data.h"
#include <string>
#include <vector>
#include <memory>
#include <fstream>
#include <sstream>
#include <cstring>
#include <nlohmann/json.hpp>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
    namespace asset {

        // glTF组件类型枚举
        enum class gltf_component_type {
            byte_type = 5120,           // GL_BYTE
            unsigned_byte_type = 5121,  // GL_UNSIGNED_BYTE
            short_type = 5122,          // GL_SHORT
            unsigned_short_type = 5123, // GL_UNSIGNED_SHORT
            unsigned_int_type = 5125,   // GL_UNSIGNED_INT
            float_type = 5126           // GL_FLOAT
        };

        // glTF访问器类型
        enum class gltf_accessor_type {
            scalar,  // 1 个分量
            vec2,    // 2 个分量
            vec3,    // 3 个分量
            vec4,    // 4 个分量
            mat2,    // 4 个分量（2x2 矩阵）
            mat3,    // 9 个分量（3x3 矩阵）
            mat4     // 16 个分量（4x4 矩阵）
        };

        // glTF加载器
        // 支持glTF 2.0格式(.gltf和.glb)
        class gltf_loader {
        public:
            // 加载结果
            struct load_result {
                bool success;
                std::string error_message;
                std::vector<mesh_data> meshes;
                std::vector<material_data> materials;
                std::vector<std::string> texture_paths;

                load_result() : success(false) {}

                bool is_valid() const {
                    return success && !meshes.empty();
                }
            };

            // 加载配置
            struct load_config {
                bool calculate_normals;        // 是否计算法线(如果缺失)
                bool calculate_tangents;       // 是否计算切线(如果缺失)
                bool flip_uvs;                 // 是否翻转UV坐标
                bool optimize_meshes;          // 是否优化网格
                float scale;                   // 缩放因子

                load_config()
                    : calculate_normals(true)
                    , calculate_tangents(true)
                    , flip_uvs(false)
                    , optimize_meshes(false)
                    , scale(1.0f) {
                }
            };

            // 构造函数
            gltf_loader() = default;

            // 加载glTF文件
            load_result load(const std::string& file_path, const load_config& config = load_config()) {
                load_result result;

                // 检查文件扩展名
                std::string extension = get_file_extension(file_path);
                if (extension == ".gltf") {
                    result = load_gltf(file_path, config);
                } else if (extension == ".glb") {
                    result = load_glb(file_path, config);
                } else {
                    result.error_message = "不支持的文件格式: " + extension;
                    return result;
                }

                return result;
            }

        private:
            // 加载.gltf文件(JSON格式)
            load_result load_gltf(const std::string& file_path, const load_config& config) {
                load_result result;

                // 读取JSON文件
                std::ifstream file(file_path);
                if (!file.is_open()) {
                    result.error_message = "无法打开文件: " + file_path;
                    return result;
                }

                // 解析JSON
                nlohmann::json json;
                try {
                    file >> json;
                } catch (const std::exception& e) {
                    result.error_message = "JSON解析失败: " + std::string(e.what());
                    return result;
                }

                // 获取文件目录
                std::string base_dir = get_directory(file_path);

                // 加载缓冲区数据
                std::vector<std::vector<uint8_t>> buffers;
                if (!load_buffers(json, base_dir, buffers)) {
                    result.error_message = "缓冲区数据加载失败";
                    return result;
                }

                // 提取材质
                if (json.contains("materials")) {
                    result.materials = extract_materials(json["materials"]);
                }

                // 提取网格
                if (json.contains("meshes")) {
                    result.meshes = extract_meshes(json, json["meshes"], buffers, config);
                }

                // 提取纹理路径
                if (json.contains("images")) {
                    result.texture_paths = extract_texture_paths(json["images"], base_dir);
                }

                result.success = true;
                return result;
            }

            // 加载.glb文件(二进制格式)
            load_result load_glb(const std::string& file_path, const load_config& config) {
                load_result result;

                // 打开文件
                std::ifstream file(file_path, std::ios::binary);
                if (!file.is_open()) {
                    result.error_message = "无法打开文件: " + file_path;
                    return result;
                }

                // 读取GLB头部（12字节）
                struct glb_header {
                    uint32_t magic;         // 魔数 0x46546C67 ("glTF")
                    uint32_t version;       // 版本号，应为2
                    uint32_t length;        // 文件总长度
                } header;

                file.read(reinterpret_cast<char*>(&header), sizeof(header));

                // 验证魔数和版本
                if (header.magic != 0x46546C67) {
                    result.error_message = "无效的GLB文件：魔数不匹配";
                    return result;
                }
                if (header.version != 2) {
                    result.error_message = "不支持的GLB版本：" + std::to_string(header.version);
                    return result;
                }

                // 读取JSON块头部
                struct glb_chunk_header {
                    uint32_t chunk_length;
                    uint32_t chunk_type;    // 0x4E4F534A ("JSON") 或 0x004E4942 ("BIN\0")
                } json_chunk_header;

                file.read(reinterpret_cast<char*>(&json_chunk_header), sizeof(json_chunk_header));

                if (json_chunk_header.chunk_type != 0x4E4F534A) {
                    result.error_message = "GLB文件格式错误：第一个块不是JSON";
                    return result;
                }

                // 读取JSON数据
                std::vector<char> json_data(json_chunk_header.chunk_length);
                file.read(json_data.data(), json_chunk_header.chunk_length);

                // 解析JSON
                nlohmann::json json;
                try {
                    json = nlohmann::json::parse(json_data.data(), json_data.data() + json_data.size());
                } catch (const std::exception& e) {
                    result.error_message = "GLB JSON解析失败: " + std::string(e.what());
                    return result;
                }

                // 读取BIN块（如果有）
                std::vector<std::vector<uint8_t>> buffers;

                // 检查是否有BIN块
                if (file.peek() != std::ifstream::traits_type::eof()) {
                    glb_chunk_header bin_chunk_header;
                    file.read(reinterpret_cast<char*>(&bin_chunk_header), sizeof(bin_chunk_header));

                    if (bin_chunk_header.chunk_type == 0x004E4942) {
                        std::vector<uint8_t> bin_data(bin_chunk_header.chunk_length);
                        file.read(reinterpret_cast<char*>(bin_data.data()), bin_chunk_header.chunk_length);
                        buffers.push_back(std::move(bin_data));
                    }
                }

                // 加载外部缓冲区（如果有）
                std::string base_dir = get_directory(file_path);
                if (json.contains("buffers")) {
                    for (size_t i = buffers.size(); i < json["buffers"].size(); ++i) {
                        const auto& buffer_json = json["buffers"][i];
                        if (buffer_json.contains("uri")) {
                            std::string uri = buffer_json["uri"];
                            std::string buffer_path = base_dir + "/" + uri;

                            std::ifstream buffer_file(buffer_path, std::ios::binary);
                            if (buffer_file.is_open()) {
                                buffer_file.seekg(0, std::ios::end);
                                size_t file_size = buffer_file.tellg();
                                buffer_file.seekg(0, std::ios::beg);

                                std::vector<uint8_t> buffer_data(file_size);
                                buffer_file.read(reinterpret_cast<char*>(buffer_data.data()), file_size);
                                buffers.push_back(std::move(buffer_data));
                            }
                        }
                    }
                }

                // 提取材质
                if (json.contains("materials")) {
                    result.materials = extract_materials(json["materials"]);
                }

                // 提取网格
                if (json.contains("meshes")) {
                    result.meshes = extract_meshes(json, json["meshes"], buffers, config);
                }

                // 提取纹理路径
                if (json.contains("images")) {
                    result.texture_paths = extract_texture_paths(json["images"], base_dir);
                }

                result.success = true;
                return result;
            }

            // 加载缓冲区数据
            bool load_buffers(const nlohmann::json& json, const std::string& base_dir,
                            std::vector<std::vector<uint8_t>>& buffers) {
                if (!json.contains("buffers")) {
                    return true;  // 没有缓冲区数据
                }

                for (const auto& buffer_json : json["buffers"]) {
                    std::vector<uint8_t> buffer_data;

                    if (buffer_json.contains("uri")) {
                        std::string uri = buffer_json["uri"];
                        std::string buffer_path = base_dir + "/" + uri;

                        // 读取二进制文件
                        std::ifstream file(buffer_path, std::ios::binary);
                        if (!file.is_open()) {
                            return false;
                        }

                        // 获取文件大小
                        file.seekg(0, std::ios::end);
                        size_t file_size = file.tellg();
                        file.seekg(0, std::ios::beg);

                        // 读取数据
                        buffer_data.resize(file_size);
                        file.read(reinterpret_cast<char*>(buffer_data.data()), file_size);

                        buffers.push_back(std::move(buffer_data));
                    }
                }

                return true;
            }

            // 提取材质
            std::vector<material_data> extract_materials(const nlohmann::json& materials_json) {
                std::vector<material_data> materials;

                for (const auto& mat_json : materials_json) {
                    material_data mat;

                    // 名称
                    if (mat_json.contains("name")) {
                        mat.name = mat_json["name"];
                    }

                    // PBR金属粗糙度工作流
                    if (mat_json.contains("pbrMetallicRoughness")) {
                        const auto& pbr = mat_json["pbrMetallicRoughness"];

                        // 基础颜色
                        if (pbr.contains("baseColorFactor")) {
                            auto color = pbr["baseColorFactor"];
                            mat.base_color_factor = glm::vec4(
                                color[0], color[1], color[2], color[3]
                            );
                        }

                        // 金属度
                        if (pbr.contains("metallicFactor")) {
                            mat.metallic_factor = pbr["metallicFactor"];
                        }

                        // 粗糙度
                        if (pbr.contains("roughnessFactor")) {
                            mat.roughness_factor = pbr["roughnessFactor"];
                        }

                        // 基础颜色纹理
                        if (pbr.contains("baseColorTexture")) {
                            const auto& tex = pbr["baseColorTexture"];
                            if (tex.contains("index")) {
                                mat.base_color_texture.path = std::to_string(tex["index"].get<int>());
                            }
                        }

                        // 金属度粗糙度纹理
                        if (pbr.contains("metallicRoughnessTexture")) {
                            const auto& tex = pbr["metallicRoughnessTexture"];
                            if (tex.contains("index")) {
                                mat.metallic_roughness_texture.path = std::to_string(tex["index"].get<int>());
                            }
                        }
                    }

                    // 法线纹理
                    if (mat_json.contains("normalTexture")) {
                        const auto& tex = mat_json["normalTexture"];
                        if (tex.contains("index")) {
                            mat.normal_texture.path = std::to_string(tex["index"].get<int>());
                        }
                        if (tex.contains("scale")) {
                            mat.normal_scale = tex["scale"];
                        }
                    }

                    // 遮挡纹理
                    if (mat_json.contains("occlusionTexture")) {
                        const auto& tex = mat_json["occlusionTexture"];
                        if (tex.contains("index")) {
                            mat.occlusion_texture.path = std::to_string(tex["index"].get<int>());
                        }
                        if (tex.contains("strength")) {
                            mat.occlusion_strength = tex["strength"];
                        }
                    }

                    // 自发光
                    if (mat_json.contains("emissiveFactor")) {
                        auto emissive = mat_json["emissiveFactor"];
                        mat.emissive_factor = glm::vec3(
                            emissive[0], emissive[1], emissive[2]
                        );
                    }

                    if (mat_json.contains("emissiveTexture")) {
                        const auto& tex = mat_json["emissiveTexture"];
                        if (tex.contains("index")) {
                            mat.emissive_texture.path = std::to_string(tex["index"].get<int>());
                        }
                    }

                    // 透明模式
                    if (mat_json.contains("alphaMode")) {
                        std::string mode = mat_json["alphaMode"];
                        if (mode == "OPAQUE") {
                            mat.alpha_mode_value = alpha_mode::opaque;
                        } else if (mode == "MASK") {
                            mat.alpha_mode_value = alpha_mode::mask;
                        } else if (mode == "BLEND") {
                            mat.alpha_mode_value = alpha_mode::blend;
                        }
                    }

                    if (mat_json.contains("alphaCutoff")) {
                        mat.alpha_cutoff = mat_json["alphaCutoff"];
                    }

                    // 双面渲染
                    if (mat_json.contains("doubleSided")) {
                        mat.double_sided = mat_json["doubleSided"];
                    }

                    materials.push_back(mat);
                }

                return materials;
            }

            // 提取网格
            std::vector<mesh_data> extract_meshes(const nlohmann::json& json,
                                                  const nlohmann::json& meshes_json,
                                                  const std::vector<std::vector<uint8_t>>& buffers,
                                                  const load_config& config) {
                std::vector<mesh_data> meshes;

                for (const auto& mesh_json : meshes_json) {
                    mesh_data mesh;

                    // 名称
                    if (mesh_json.contains("name")) {
                        mesh.name = mesh_json["name"];
                    }

                    // 原语
                    if (mesh_json.contains("primitives")) {
                        for (const auto& prim_json : mesh_json["primitives"]) {
                            sub_mesh sub;
                            sub.material_index = prim_json.value("material", -1);

                            // 提取顶点和索引数据
                            extract_primitive_data(json, prim_json, buffers, mesh, sub, config);

                            mesh.sub_meshes.push_back(sub);
                        }
                    }

                    // 计算包围盒
                    mesh.calculate_bounds();

                    // 计算法线和切线
                    if (config.calculate_normals) {
                        mesh.calculate_normals();
                    }
                    if (config.calculate_tangents) {
                        mesh.calculate_tangents();
                    }

                    meshes.push_back(mesh);
                }

                return meshes;
            }

            // 提取原语数据
            void extract_primitive_data(const nlohmann::json& json,
                                       const nlohmann::json& prim_json,
                                       const std::vector<std::vector<uint8_t>>& buffers,
                                       mesh_data& mesh,
                                       sub_mesh& sub,
                                       const load_config& config) {
                if (!prim_json.contains("attributes")) {
                    return;
                }

                const auto& attributes = prim_json["attributes"];

                // 获取访问器信息
                auto get_accessor = [&json](int index) -> const nlohmann::json& {
                    return json["accessors"][index];
                };

                auto get_buffer_view = [&json](int index) -> const nlohmann::json& {
                    return json["bufferViews"][index];
                };

                // 提取顶点数据
                std::vector<glm::vec3> positions;
                std::vector<glm::vec3> normals;
                std::vector<glm::vec2> tex_coords;
                std::vector<glm::vec4> tangents;

                // 位置(必需)
                if (attributes.contains("POSITION")) {
                    int pos_accessor_index = attributes["POSITION"];
                    extract_accessor_data_vec3(get_accessor(pos_accessor_index),
                                              get_buffer_view, buffers, positions);
                }

                // 法线
                if (attributes.contains("NORMAL")) {
                    int norm_accessor_index = attributes["NORMAL"];
                    extract_accessor_data_vec3(get_accessor(norm_accessor_index),
                                              get_buffer_view, buffers, normals);
                }

                // 纹理坐标
                if (attributes.contains("TEXCOORD_0")) {
                    int uv_accessor_index = attributes["TEXCOORD_0"];
                    extract_accessor_data_vec2(get_accessor(uv_accessor_index),
                                              get_buffer_view, buffers, tex_coords);
                }

                // 切线
                if (attributes.contains("TANGENT")) {
                    int tan_accessor_index = attributes["TANGENT"];
                    extract_accessor_data_vec4(get_accessor(tan_accessor_index),
                                              get_buffer_view, buffers, tangents);
                }

                // 创建顶点
                sub.vertex_start = static_cast<uint32_t>(mesh.vertices.size());
                for (size_t i = 0; i < positions.size(); ++i) {
                    vertex v;
                    v.position = positions[i] * config.scale;

                    if (i < normals.size()) {
                        v.normal = normals[i];
                    }

                    if (i < tex_coords.size()) {
                        v.tex_coord = tex_coords[i];
                        if (config.flip_uvs) {
                            v.tex_coord.y = 1.0f - v.tex_coord.y;
                        }
                    }

                    if (i < tangents.size()) {
                        v.tangent = tangents[i];
                    }

                    mesh.vertices.push_back(v);
                }
                sub.vertex_count = static_cast<uint32_t>(positions.size());

                // 提取索引数据
                if (prim_json.contains("indices")) {
                    int index_accessor_index = prim_json["indices"];
                    std::vector<uint32_t> indices;
                    extract_accessor_data_indices(get_accessor(index_accessor_index),
                                                 get_buffer_view, buffers, indices);

                    sub.index_start = static_cast<uint32_t>(mesh.indices.size());
                    mesh.indices.insert(mesh.indices.end(), indices.begin(), indices.end());
                    sub.index_count = static_cast<uint32_t>(indices.size());
                } else {
                    // 没有索引,生成顺序索引
                    sub.index_start = static_cast<uint32_t>(mesh.indices.size());
                    for (uint32_t i = 0; i < sub.vertex_count; ++i) {
                        mesh.indices.push_back(sub.vertex_start + i);
                    }
                    sub.index_count = sub.vertex_count;
                }
            }

            // ==================== 数据类型解析辅助函数 ====================

            // 获取组件类型大小（字节）
            static size_t get_component_type_size(int component_type) {
                switch (component_type) {
                    case 5120: return 1;  // GL_BYTE
                    case 5121: return 1;  // GL_UNSIGNED_BYTE
                    case 5122: return 2;  // GL_SHORT
                    case 5123: return 2;  // GL_UNSIGNED_SHORT
                    case 5125: return 4;  // GL_UNSIGNED_INT
                    case 5126: return 4;  // GL_FLOAT
                    default: return 0;
                }
            }

            // 获取访问器类型的分量数量
            static size_t get_type_component_count(const std::string& type) {
                if (type == "SCALAR") return 1;
                if (type == "VEC2") return 2;
                if (type == "VEC3") return 3;
                if (type == "VEC4") return 4;
                if (type == "MAT2") return 4;
                if (type == "MAT3") return 9;
                if (type == "MAT4") return 16;
                return 0;
            }

            // 读取标量值
            static float read_scalar(const uint8_t* data, int component_type) {
                switch (component_type) {
                    case 5120: return static_cast<float>(*reinterpret_cast<const int8_t*>(data));
                    case 5121: return static_cast<float>(*reinterpret_cast<const uint8_t*>(data));
                    case 5122: return static_cast<float>(*reinterpret_cast<const int16_t*>(data));
                    case 5123: return static_cast<float>(*reinterpret_cast<const uint16_t*>(data));
                    case 5125: return static_cast<float>(*reinterpret_cast<const uint32_t*>(data));
                    case 5126: return *reinterpret_cast<const float*>(data);
                    default: return 0.0f;
                }
            }

            // 提取VEC3数据
            void extract_accessor_data_vec3(const nlohmann::json& accessor,
                                           const std::function<const nlohmann::json&(int)>& get_buffer_view,
                                           const std::vector<std::vector<uint8_t>>& buffers,
                                           std::vector<glm::vec3>& output) {
                if (!accessor.contains("bufferView")) {
                    return;
                }

                // 获取缓冲区视图索引
                int buffer_view_index = accessor["bufferView"];
                const auto& buffer_view = get_buffer_view(buffer_view_index);

                // 获取缓冲区索引
                int buffer_index = buffer_view["buffer"];
                if (buffer_index >= static_cast<int>(buffers.size())) {
                    return;
                }
                const auto& buffer_data = buffers[buffer_index];

                // 获取偏移和大小
                size_t byte_offset = buffer_view.value("byteOffset", 0);
                size_t accessor_offset = accessor.value("byteOffset", 0);
                size_t total_offset = byte_offset + accessor_offset;

                // 获取组件类型和数量
                int component_type = accessor["componentType"];
                size_t count = accessor["count"];
                std::string type = accessor["type"];

                // 计算步长
                size_t component_size = get_component_type_size(component_type);
                size_t component_count = get_type_component_count(type);
                size_t element_size = component_size * component_count;
                size_t stride = buffer_view.value("byteStride", element_size);

                // 提取数据
                output.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t* element_ptr = buffer_data.data() + total_offset + i * stride;

                    glm::vec3 value(0.0f);
                    for (size_t j = 0; j < component_count && j < 3; ++j) {
                        value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type);
                    }
                    output.push_back(value);
                }
            }

            // 提取VEC2数据
            void extract_accessor_data_vec2(const nlohmann::json& accessor,
                                           const std::function<const nlohmann::json&(int)>& get_buffer_view,
                                           const std::vector<std::vector<uint8_t>>& buffers,
                                           std::vector<glm::vec2>& output) {
                if (!accessor.contains("bufferView")) {
                    return;
                }

                int buffer_view_index = accessor["bufferView"];
                const auto& buffer_view = get_buffer_view(buffer_view_index);

                int buffer_index = buffer_view["buffer"];
                if (buffer_index >= static_cast<int>(buffers.size())) {
                    return;
                }
                const auto& buffer_data = buffers[buffer_index];

                size_t byte_offset = buffer_view.value("byteOffset", 0);
                size_t accessor_offset = accessor.value("byteOffset", 0);
                size_t total_offset = byte_offset + accessor_offset;

                int component_type = accessor["componentType"];
                size_t count = accessor["count"];
                std::string type = accessor["type"];

                size_t component_size = get_component_type_size(component_type);
                size_t component_count = get_type_component_count(type);
                size_t element_size = component_size * component_count;
                size_t stride = buffer_view.value("byteStride", element_size);

                output.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t* element_ptr = buffer_data.data() + total_offset + i * stride;

                    glm::vec2 value(0.0f);
                    for (size_t j = 0; j < component_count && j < 2; ++j) {
                        value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type);
                    }
                    output.push_back(value);
                }
            }

            // 提取VEC4数据
            void extract_accessor_data_vec4(const nlohmann::json& accessor,
                                           const std::function<const nlohmann::json&(int)>& get_buffer_view,
                                           const std::vector<std::vector<uint8_t>>& buffers,
                                           std::vector<glm::vec4>& output) {
                if (!accessor.contains("bufferView")) {
                    return;
                }

                int buffer_view_index = accessor["bufferView"];
                const auto& buffer_view = get_buffer_view(buffer_view_index);

                int buffer_index = buffer_view["buffer"];
                if (buffer_index >= static_cast<int>(buffers.size())) {
                    return;
                }
                const auto& buffer_data = buffers[buffer_index];

                size_t byte_offset = buffer_view.value("byteOffset", 0);
                size_t accessor_offset = accessor.value("byteOffset", 0);
                size_t total_offset = byte_offset + accessor_offset;

                int component_type = accessor["componentType"];
                size_t count = accessor["count"];
                std::string type = accessor["type"];

                size_t component_size = get_component_type_size(component_type);
                size_t component_count = get_type_component_count(type);
                size_t element_size = component_size * component_count;
                size_t stride = buffer_view.value("byteStride", element_size);

                output.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t* element_ptr = buffer_data.data() + total_offset + i * stride;

                    glm::vec4 value(0.0f);
                    for (size_t j = 0; j < component_count && j < 4; ++j) {
                        value[static_cast<glm::length_t>(j)] = read_scalar(element_ptr + j * component_size, component_type);
                    }
                    output.push_back(value);
                }
            }

            // 提取索引数据
            void extract_accessor_data_indices(const nlohmann::json& accessor,
                                              const std::function<const nlohmann::json&(int)>& get_buffer_view,
                                              const std::vector<std::vector<uint8_t>>& buffers,
                                              std::vector<uint32_t>& output) {
                if (!accessor.contains("bufferView")) {
                    return;
                }

                int buffer_view_index = accessor["bufferView"];
                const auto& buffer_view = get_buffer_view(buffer_view_index);

                int buffer_index = buffer_view["buffer"];
                if (buffer_index >= static_cast<int>(buffers.size())) {
                    return;
                }
                const auto& buffer_data = buffers[buffer_index];

                size_t byte_offset = buffer_view.value("byteOffset", 0);
                size_t accessor_offset = accessor.value("byteOffset", 0);
                size_t total_offset = byte_offset + accessor_offset;

                int component_type = accessor["componentType"];
                size_t count = accessor["count"];

                size_t component_size = get_component_type_size(component_type);

                output.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t* element_ptr = buffer_data.data() + total_offset + i * component_size;
                    output.push_back(static_cast<uint32_t>(read_scalar(element_ptr, component_type)));
                }
            }

            // 提取纹理路径
            std::vector<std::string> extract_texture_paths(const nlohmann::json& images_json,
                                                          const std::string& base_dir) {
                std::vector<std::string> paths;

                for (const auto& image_json : images_json) {
                    std::string path;

                    if (image_json.contains("uri")) {
                        path = base_dir + "/" + image_json["uri"].get<std::string>();
                    }

                    paths.push_back(path);
                }

                return paths;
            }

            // 工具函数
            std::string get_file_extension(const std::string& path) {
                size_t pos = path.find_last_of('.');
                if (pos != std::string::npos) {
                    std::string ext = path.substr(pos);
                    // 转换为小写
                    for (char& c : ext) {
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    }
                    return ext;
                }
                return "";
            }

            std::string get_directory(const std::string& path) {
                size_t pos = path.find_last_of("/\\");
                if (pos != std::string::npos) {
                    return path.substr(0, pos);
                }
                return ".";
            }
        };

    }
}
