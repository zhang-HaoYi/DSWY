#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "transform_node.h"
#include "camera_node.h"
#include "../asset/mesh_data.h"
#include "../asset/material_data.h"
#include <memory>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
    namespace scene {

        // 网格节点
        // 管理网格数据、材质引用、包围盒，支持视锥体剔除
        class mesh_node : public transform_node {
        public:
            using ptr = std::shared_ptr<mesh_node>;

            // 构造函数
            explicit mesh_node(const std::string& name = "mesh_node")
                : transform_node(name)
                , m_mesh(nullptr)
                , m_material(nullptr)
                , m_cast_shadows(true)
                , m_receive_shadows(true)
                , m_visible_in_frustum(true) {
            }

            // 工厂方法
            static ptr create(const std::string& name = "mesh_node") {
                return std::make_shared<mesh_node>(name);
            }

            // 从网格数据创建
            static ptr create_from_mesh(
                const std::string& name,
                std::shared_ptr<asset::mesh_data> mesh,
                std::shared_ptr<asset::material_data> material = nullptr
            ) {
                auto node = std::make_shared<mesh_node>(name);
                node->set_mesh(mesh);
                node->set_material(material);
                return node;
            }

            // 虚析构函数
            ~mesh_node() override = default;

            // ==================== 网格管理 ====================

            // 获取网格数据
            std::shared_ptr<asset::mesh_data> get_mesh() const {
                return m_mesh;
            }

            // 设置网格数据
            void set_mesh(std::shared_ptr<asset::mesh_data> mesh) {
                m_mesh = mesh;
                update_bounds_from_mesh();
            }

            // 检查是否有网格
            bool has_mesh() const {
                return m_mesh != nullptr && m_mesh->is_valid();
            }

            // ==================== 材质管理 ====================

            // 获取材质
            std::shared_ptr<asset::material_data> get_material() const {
                return m_material;
            }

            // 设置材质
            void set_material(std::shared_ptr<asset::material_data> material) {
                m_material = material;
            }

            // 检查是否有材质
            bool has_material() const {
                return m_material != nullptr;
            }

            // 获取子网格材质（支持多材质）
            std::shared_ptr<asset::material_data> get_sub_mesh_material(size_t index) const {
                if (index < m_sub_mesh_materials.size()) {
                    return m_sub_mesh_materials[index];
                }
                return m_material;
            }

            // 设置子网格材质
            void set_sub_mesh_material(size_t index, std::shared_ptr<asset::material_data> material) {
                if (m_mesh && index < m_mesh->sub_meshes.size()) {
                    if (index >= m_sub_mesh_materials.size()) {
                        m_sub_mesh_materials.resize(index + 1);
                    }
                    m_sub_mesh_materials[index] = material;
                }
            }

            // ==================== 包围盒 ====================

            // 获取本地包围盒
            const asset::bounding_box& get_local_bounds() const {
                return m_local_bounds;
            }

            // 获取世界包围盒
            asset::bounding_box get_world_bounds() const {
                if (!m_local_bounds.is_valid()) {
                    return asset::bounding_box();
                }
                return m_local_bounds.transform(get_world_transform());
            }

            // 获取包围球（用于快速剔除）
            std::pair<glm::vec3, float> get_bounding_sphere() const {
                asset::bounding_box world_bounds = get_world_bounds();
                glm::vec3 center = world_bounds.get_center();
                float radius = glm::length(world_bounds.get_half_size());
                return { center, radius };
            }

            // ==================== 视锥体剔除 ====================

            // 检查是否在视锥体内
            bool is_visible_in_frustum(const frustum& f) const {
                if (!is_visible_in_hierarchy() || !has_mesh()) {
                    return false;
                }

                // 先用包围球快速测试
                auto [center, radius] = get_bounding_sphere();
                if (!f.is_sphere_inside(center, radius)) {
                    return false;
                }

                // 再用 AABB 精确测试
                asset::bounding_box world_bounds = get_world_bounds();
                return f.is_aabb_inside(world_bounds.min, world_bounds.max);
            }

            // 更新可见性状态（由渲染器调用）
            void update_frustum_visibility(const frustum& f) {
                m_visible_in_frustum = is_visible_in_frustum(f);
            }

            // 获取视锥体可见性
            bool is_visible_in_frustum_cached() const {
                return m_visible_in_frustum;
            }

            // ==================== 阴影 ====================

            // 是否投射阴影
            bool get_cast_shadows() const {
                return m_cast_shadows;
            }

            void set_cast_shadows(bool cast) {
                m_cast_shadows = cast;
            }

            // 是否接收阴影
            bool get_receive_shadows() const {
                return m_receive_shadows;
            }

            void set_receive_shadows(bool receive) {
                m_receive_shadows = receive;
            }

            // ==================== 渲染信息 ====================

            // 获取顶点数量
            size_t get_vertex_count() const {
                return m_mesh ? m_mesh->get_vertex_count() : 0;
            }

            // 获取索引数量
            size_t get_index_count() const {
                return m_mesh ? m_mesh->get_index_count() : 0;
            }

            // 获取三角形数量
            size_t get_triangle_count() const {
                return m_mesh ? m_mesh->get_triangle_count() : 0;
            }

            // 获取子网格数量
            size_t get_sub_mesh_count() const {
                return m_mesh ? m_mesh->sub_meshes.size() : 0;
            }

            // 获取渲染批次数量（按材质分组）
            size_t get_batch_count() const {
                if (!has_mesh()) return 0;
                return m_mesh->sub_meshes.size();
            }

            // ==================== 重写基类方法 ====================

            // 克隆节点
            scene_node::ptr clone() const override {
                auto node = std::make_shared<mesh_node>(get_name());
                node->m_mesh = m_mesh;
                node->m_material = m_material;
                node->m_sub_mesh_materials = m_sub_mesh_materials;
                node->m_local_bounds = m_local_bounds;
                node->m_cast_shadows = m_cast_shadows;
                node->m_receive_shadows = m_receive_shadows;
                node->set_position(get_position());
                node->set_rotation(get_rotation());
                node->set_scale(get_scale());
                node->set_visible(is_visible());
                node->set_user_data(get_user_data());
                return node;
            }

            // ==================== 工具函数 ====================

            // 计算网格表面积
            float calculate_surface_area() const {
                if (!has_mesh()) return 0.0f;

                float area = 0.0f;
                const auto& vertices = m_mesh->vertices;
                const auto& indices = m_mesh->indices;

                for (size_t i = 0; i < indices.size(); i += 3) {
                    const auto& v0 = vertices[indices[i]];
                    const auto& v1 = vertices[indices[i + 1]];
                    const auto& v2 = vertices[indices[i + 2]];

                    glm::vec3 edge1 = v1.position - v0.position;
                    glm::vec3 edge2 = v2.position - v0.position;
                    area += glm::length(glm::cross(edge1, edge2)) * 0.5f;
                }

                return area;
            }

            // 计算网格体积（仅适用于封闭网格）
            float calculate_volume() const {
                if (!has_mesh()) return 0.0f;

                float volume = 0.0f;
                const auto& vertices = m_mesh->vertices;
                const auto& indices = m_mesh->indices;

                for (size_t i = 0; i < indices.size(); i += 3) {
                    const auto& v0 = vertices[indices[i]];
                    const auto& v1 = vertices[indices[i + 1]];
                    const auto& v2 = vertices[indices[i + 2]];

                    // 使用有符号四面体体积
                    volume += glm::dot(v0.position, glm::cross(v1.position, v2.position)) / 6.0f;
                }

                return std::abs(volume);
            }

            // 获取网格统计信息
            struct mesh_stats {
                size_t vertex_count;
                size_t index_count;
                size_t triangle_count;
                size_t sub_mesh_count;
                float surface_area;
                float volume;
                asset::bounding_box bounds;
            };

            mesh_stats get_stats() const {
                mesh_stats stats{};
                stats.vertex_count = get_vertex_count();
                stats.index_count = get_index_count();
                stats.triangle_count = get_triangle_count();
                stats.sub_mesh_count = get_sub_mesh_count();
                stats.surface_area = calculate_surface_area();
                stats.volume = calculate_volume();
                stats.bounds = m_local_bounds;
                return stats;
            }

        private:
            std::shared_ptr<asset::mesh_data> m_mesh;
            std::shared_ptr<asset::material_data> m_material;
            std::vector<std::shared_ptr<asset::material_data>> m_sub_mesh_materials;

            asset::bounding_box m_local_bounds;

            bool m_cast_shadows;
            bool m_receive_shadows;
            mutable bool m_visible_in_frustum;

            // 从网格更新包围盒
            void update_bounds_from_mesh() {
                if (m_mesh && m_mesh->is_valid()) {
                    m_local_bounds = m_mesh->bounds;
                } else {
                    m_local_bounds.reset();
                }
            }
        };

    }
}
