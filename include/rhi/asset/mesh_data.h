#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <cmath>
#include <limits>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
    namespace asset {

        // 顶点数据
        struct vertex {
            glm::vec3 position;     // 位置
            glm::vec3 normal;       // 法线
            glm::vec2 tex_coord;    // 纹理坐标
            glm::vec4 tangent;      // 切线(w分量用于切线方向)

            // 默认构造
            vertex()
                : position(0.0f)
                , normal(0.0f, 1.0f, 0.0f)
                , tex_coord(0.0f)
                , tangent(1.0f, 0.0f, 0.0f, 1.0f) {
            }

            // 完整构造
            vertex(const glm::vec3& pos, const glm::vec3& norm, const glm::vec2& uv, const glm::vec4& tan)
                : position(pos)
                , normal(norm)
                , tex_coord(uv)
                , tangent(tan) {
            }

            // 简化构造(仅位置和法线)
            vertex(const glm::vec3& pos, const glm::vec3& norm)
                : position(pos)
                , normal(norm)
                , tex_coord(0.0f)
                , tangent(1.0f, 0.0f, 0.0f, 1.0f) {
            }

            // 计算顶点大小(字节)
            static size_t get_stride() {
                return sizeof(vertex);
            }
        };

        // 轴对齐包围盒
        struct bounding_box {
            glm::vec3 min;  // 最小点
            glm::vec3 max;  // 最大点

            // 默认构造(无效包围盒)
            bounding_box()
                : min(std::numeric_limits<float>::max())
                , max(std::numeric_limits<float>::lowest()) {
            }

            // 从两个点构造
            bounding_box(const glm::vec3& min_point, const glm::vec3& max_point)
                : min(min_point)
                , max(max_point) {
            }

            // 从点集构造
            explicit bounding_box(const std::vector<glm::vec3>& points) {
                reset();
                for (const auto& point : points) {
                    expand(point);
                }
            }

            // 重置为无效状态
            void reset() {
                min = glm::vec3(std::numeric_limits<float>::max());
                max = glm::vec3(std::numeric_limits<float>::lowest());
            }

            // 扩展包围盒以包含点
            void expand(const glm::vec3& point) {
                min = glm::min(min, point);
                max = glm::max(max, point);
            }

            // 扩展包围盒以包含另一个包围盒
            void expand(const bounding_box& other) {
                min = glm::min(min, other.min);
                max = glm::max(max, other.max);
            }

            // 获取中心点
            glm::vec3 get_center() const {
                return (min + max) * 0.5f;
            }

            // 获取尺寸
            glm::vec3 get_size() const {
                return max - min;
            }

            // 获取半尺寸
            glm::vec3 get_half_size() const {
                return get_size() * 0.5f;
            }

            // 获取体积
            float get_volume() const {
                glm::vec3 size = get_size();
                return size.x * size.y * size.z;
            }

            // 获取表面积
            float get_surface_area() const {
                glm::vec3 size = get_size();
                return 2.0f * (size.x * size.y + size.y * size.z + size.z * size.x);
            }

            // 获取最长轴
            int get_longest_axis() const {
                glm::vec3 size = get_size();
                if (size.x >= size.y && size.x >= size.z) {
                    return 0;  // X轴
                } else if (size.y >= size.z) {
                    return 1;  // Y轴
                } else {
                    return 2;  // Z轴
                }
            }

            // 检查是否有效
            bool is_valid() const {
                return min.x <= max.x && min.y <= max.y && min.z <= max.z;
            }

            // 检查点是否在包围盒内
            bool contains(const glm::vec3& point) const {
                return point.x >= min.x && point.x <= max.x &&
                       point.y >= min.y && point.y <= max.y &&
                       point.z >= min.z && point.z <= max.z;
            }

            // 检查是否与另一个包围盒相交
            bool intersects(const bounding_box& other) const {
                return (min.x <= other.max.x && max.x >= other.min.x) &&
                       (min.y <= other.max.y && max.y >= other.min.y) &&
                       (min.z <= other.max.z && max.z >= other.min.z);
            }

            // 与球体相交测试
            bool intersects_sphere(const glm::vec3& center, float radius) const {
                // 找到包围盒上离球心最近的点
                glm::vec3 closest = glm::clamp(center, min, max);
                
                // 计算距离平方
                float distance_sq = glm::dot(closest - center, closest - center);
                
                return distance_sq <= radius * radius;
            }

            // 与射线相交测试
            bool intersects_ray(const glm::vec3& origin, const glm::vec3& direction, float& t_min, float& t_max) const {
                t_min = 0.0f;
                t_max = std::numeric_limits<float>::max();

                for (int i = 0; i < 3; ++i) {
                    if (std::abs(direction[i]) < 1e-6f) {
                        // 射线与轴平行
                        if (origin[i] < min[i] || origin[i] > max[i]) {
                            return false;
                        }
                    } else {
                        float t1 = (min[i] - origin[i]) / direction[i];
                        float t2 = (max[i] - origin[i]) / direction[i];
                        
                        if (t1 > t2) {
                            std::swap(t1, t2);
                        }
                        
                        t_min = std::max(t_min, t1);
                        t_max = std::min(t_max, t2);
                        
                        if (t_min > t_max) {
                            return false;
                        }
                    }
                }

                return true;
            }

            // 变换包围盒
            bounding_box transform(const glm::mat4& matrix) const {
                bounding_box result;
                
                // 变换所有8个顶点
                for (int i = 0; i < 8; ++i) {
                    glm::vec3 corner(
                        (i & 1) ? max.x : min.x,
                        (i & 2) ? max.y : min.y,
                        (i & 4) ? max.z : min.z
                    );
                    
                    glm::vec4 transformed = matrix * glm::vec4(corner, 1.0f);
                    result.expand(glm::vec3(transformed));
                }
                
                return result;
            }
        };

        // 子网格
        struct sub_mesh {
            std::string name;               // 子网格名称
            uint32_t index_start;           // 索引起始位置
            uint32_t index_count;           // 索引数量
            uint32_t vertex_start;          // 顶点起始位置
            uint32_t vertex_count;          // 顶点数量
            int32_t material_index;         // 材质索引(-1表示无材质)
            bounding_box bounds;            // 包围盒

            sub_mesh()
                : index_start(0)
                , index_count(0)
                , vertex_start(0)
                , vertex_count(0)
                , material_index(-1) {
            }
        };

        // 网格数据
        struct mesh_data {
            std::string name;                       // 网格名称
            std::vector<vertex> vertices;           // 顶点数据
            std::vector<uint32_t> indices;          // 索引数据
            std::vector<sub_mesh> sub_meshes;       // 子网格列表
            bounding_box bounds;                    // 包围盒

            // 默认构造
            mesh_data() = default;

            // 带名称构造
            explicit mesh_data(const std::string& mesh_name)
                : name(mesh_name) {
            }

            // 计算包围盒
            void calculate_bounds() {
                bounds.reset();
                for (const auto& vertex : vertices) {
                    bounds.expand(vertex.position);
                }
                
                // 计算子网格包围盒（带索引边界检查）
                for (auto& sub : sub_meshes) {
                    sub.bounds.reset();
                    for (uint32_t i = 0; i < sub.index_count; ++i) {
                        uint32_t idx = sub.index_start + i;
                        if (idx < indices.size() && indices[idx] < vertices.size()) {
                            sub.bounds.expand(vertices[indices[idx]].position);
                        }
                    }
                }
            }

            // 计算切线(如果缺失)
            void calculate_tangents() {
                // 遍历所有三角形
                for (size_t i = 0; i + 2 < indices.size(); i += 3) {
                    uint32_t i0 = indices[i];
                    uint32_t i1 = indices[i + 1];
                    uint32_t i2 = indices[i + 2];

                    // 索引边界检查
                    if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) {
                        continue;
                    }

                    vertex& v0 = vertices[i0];
                    vertex& v1 = vertices[i1];
                    vertex& v2 = vertices[i2];

                    // 计算边
                    glm::vec3 edge1 = v1.position - v0.position;
                    glm::vec3 edge2 = v2.position - v0.position;

                    // 计算UV差
                    glm::vec2 delta_uv1 = v1.tex_coord - v0.tex_coord;
                    glm::vec2 delta_uv2 = v2.tex_coord - v0.tex_coord;

                    // 计算切线
                    float f = 1.0f / (delta_uv1.x * delta_uv2.y - delta_uv2.x * delta_uv1.y);
                    
                    glm::vec3 tangent;
                    tangent.x = f * (delta_uv2.y * edge1.x - delta_uv1.y * edge2.x);
                    tangent.y = f * (delta_uv2.y * edge1.y - delta_uv1.y * edge2.y);
                    tangent.z = f * (delta_uv2.y * edge1.z - delta_uv1.y * edge2.z);

                    // 累加切线到顶点
                    v0.tangent = glm::vec4(glm::normalize(tangent), 1.0f);
                    v1.tangent = glm::vec4(glm::normalize(tangent), 1.0f);
                    v2.tangent = glm::vec4(glm::normalize(tangent), 1.0f);
                }
            }

            // 计算法线(如果缺失)
            void calculate_normals() {
                // 清零所有法线
                for (auto& vertex : vertices) {
                    vertex.normal = glm::vec3(0.0f);
                }

                // 累加面法线到顶点
                for (size_t i = 0; i + 2 < indices.size(); i += 3) {
                    uint32_t i0 = indices[i];
                    uint32_t i1 = indices[i + 1];
                    uint32_t i2 = indices[i + 2];

                    // 索引边界检查
                    if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) {
                        continue;
                    }

                    const glm::vec3& p0 = vertices[i0].position;
                    const glm::vec3& p1 = vertices[i1].position;
                    const glm::vec3& p2 = vertices[i2].position;

                    // 计算面法线
                    glm::vec3 edge1 = p1 - p0;
                    glm::vec3 edge2 = p2 - p0;
                    glm::vec3 normal = glm::cross(edge1, edge2);

                    // 累加到顶点
                    vertices[i0].normal += normal;
                    vertices[i1].normal += normal;
                    vertices[i2].normal += normal;
                }

                // 归一化所有法线
                for (auto& vertex : vertices) {
                    vertex.normal = glm::normalize(vertex.normal);
                }
            }

            // 获取顶点数量
            size_t get_vertex_count() const {
                return vertices.size();
            }

            // 获取索引数量
            size_t get_index_count() const {
                return indices.size();
            }

            // 获取三角形数量
            size_t get_triangle_count() const {
                return indices.size() / 3;
            }

            // 获取顶点数据大小(字节)
            size_t get_vertex_data_size() const {
                return vertices.size() * sizeof(vertex);
            }

            // 获取索引数据大小(字节)
            size_t get_index_data_size() const {
                return indices.size() * sizeof(uint32_t);
            }

            // 检查是否有效
            bool is_valid() const {
                return !vertices.empty() && !indices.empty();
            }

            // 合并另一个网格
            void merge(const mesh_data& other) {
                uint32_t vertex_offset = static_cast<uint32_t>(vertices.size());
                uint32_t index_offset = static_cast<uint32_t>(indices.size());

                // 合并顶点
                vertices.insert(vertices.end(), other.vertices.begin(), other.vertices.end());

                // 合并索引(需要偏移)
                for (uint32_t index : other.indices) {
                    indices.push_back(index + vertex_offset);
                }

                // 合并子网格
                for (auto sub : other.sub_meshes) {
                    sub.index_start += index_offset;
                    sub.vertex_start += vertex_offset;
                    sub_meshes.push_back(sub);
                }

                // 扩展包围盒
                bounds.expand(other.bounds);
            }
        };

    }
}
