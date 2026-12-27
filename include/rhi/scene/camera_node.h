#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "transform_node.h"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
    namespace scene {

        // 投影类型
        enum class projection_type {
            perspective,    // 透视投影
            orthographic    // 正交投影
        };

        // 视锥体平面
        struct frustum_plane {
            glm::vec3 normal;    // 平面法线
            float distance;      // 平面距离

            // 计算点到平面的距离
            float distance_to_point(const glm::vec3& point) const {
                return glm::dot(normal, point) + distance;
            }

            // 判断点是否在平面的正方向
            bool is_point_in_front(const glm::vec3& point) const {
                return distance_to_point(point) >= 0.0f;
            }
        };

        // 视锥体(6个平面)
        class frustum {
        public:
            // 平面索引
            enum plane_index {
                left = 0,
                right = 1,
                top = 2,
                bottom = 3,
                near_plane = 4,
                far_plane = 5
            };

            // 从视图投影矩阵提取视锥体平面
            void extract_from_matrix(const glm::mat4& view_projection) {
                // 转置矩阵以便按列访问
                glm::mat4 m = glm::transpose(view_projection);

                // 提取6个裁剪平面
                m_planes[left]     = extract_plane(m[3] + m[0]);
                m_planes[right]    = extract_plane(m[3] - m[0]);
                m_planes[bottom]   = extract_plane(m[3] + m[1]);
                m_planes[top]      = extract_plane(m[3] - m[1]);
                m_planes[near_plane] = extract_plane(m[3] + m[2]);
                m_planes[far_plane]  = extract_plane(m[3] - m[2]);
            }

            // 测试点是否在视锥体内
            bool is_point_inside(const glm::vec3& point) const {
                for (const auto& plane : m_planes) {
                    if (plane.distance_to_point(point) < 0.0f) {
                        return false;
                    }
                }
                return true;
            }

            // 测试球体是否在视锥体内
            bool is_sphere_inside(const glm::vec3& center, float radius) const {
                for (const auto& plane : m_planes) {
                    if (plane.distance_to_point(center) < -radius) {
                        return false;
                    }
                }
                return true;
            }

            // 测试轴对齐包围盒是否在视锥体内
            bool is_aabb_inside(const glm::vec3& min, const glm::vec3& max) const {
                // 8个顶点
                std::array<glm::vec3, 8> corners = {
                    glm::vec3(min.x, min.y, min.z),
                    glm::vec3(min.x, min.y, max.z),
                    glm::vec3(min.x, max.y, min.z),
                    glm::vec3(min.x, max.y, max.z),
                    glm::vec3(max.x, min.y, min.z),
                    glm::vec3(max.x, min.y, max.z),
                    glm::vec3(max.x, max.y, min.z),
                    glm::vec3(max.x, max.y, max.z)
                };

                // 对每个平面测试
                for (const auto& plane : m_planes) {
                    bool all_outside = true;
                    for (const auto& corner : corners) {
                        if (plane.is_point_in_front(corner)) {
                            all_outside = false;
                            break;
                        }
                    }
                    if (all_outside) {
                        return false;
                    }
                }

                return true;
            }

            // 获取平面
            const frustum_plane& get_plane(plane_index index) const {
                return m_planes[index];
            }

        private:
            std::array<frustum_plane, 6> m_planes;

            // 从平面方程提取归一化平面
            frustum_plane extract_plane(const glm::vec4& plane_equation) const {
                float length = glm::length(glm::vec3(plane_equation));
                return {
                    glm::vec3(plane_equation) / length,
                    plane_equation.w / length
                };
            }
        };

        // 相机节点
        // 提供视图矩阵、投影矩阵、视锥体剔除等功能
        class camera_node : public transform_node {
        public:
            using ptr = std::shared_ptr<camera_node>;

            // 构造函数
            explicit camera_node(const std::string& name = "camera_node")
                : transform_node(name)
                , m_projection_type(projection_type::perspective)
                , m_fov(45.0f)
                , m_aspect_ratio(16.0f / 9.0f)
                , m_near_plane(0.1f)
                , m_far_plane(100.0f)
                , m_orthographic_size(10.0f)
                , m_view_matrix_dirty(true)
                , m_projection_matrix_dirty(true) {
            }

            // 工厂方法
            static ptr create(const std::string& name = "camera_node") {
                return std::make_shared<camera_node>(name);
            }

            // 虚析构函数
            ~camera_node() override = default;

            // ==================== 投影参数 ====================

            // 获取投影类型
            projection_type get_projection_type() const {
                return m_projection_type;
            }

            // 设置投影类型
            void set_projection_type(projection_type type) {
                m_projection_type = type;
                m_projection_matrix_dirty = true;
            }

            // 获取视场角(透视投影,角度)
            float get_fov() const {
                return m_fov;
            }

            // 设置视场角(角度)
            void set_fov(float fov) {
                m_fov = fov;
                m_projection_matrix_dirty = true;
            }

            // 获取宽高比
            float get_aspect_ratio() const {
                return m_aspect_ratio;
            }

            // 设置宽高比
            void set_aspect_ratio(float aspect_ratio) {
                m_aspect_ratio = aspect_ratio;
                m_projection_matrix_dirty = true;
            }

            // 获取近平面距离
            float get_near_plane() const {
                return m_near_plane;
            }

            // 设置近平面距离
            void set_near_plane(float near_plane) {
                m_near_plane = near_plane;
                m_projection_matrix_dirty = true;
            }

            // 获取远平面距离
            float get_far_plane() const {
                return m_far_plane;
            }

            // 设置远平面距离
            void set_far_plane(float far_plane) {
                m_far_plane = far_plane;
                m_projection_matrix_dirty = true;
            }

            // 获取正交投影尺寸
            float get_orthographic_size() const {
                return m_orthographic_size;
            }

            // 设置正交投影尺寸
            void set_orthographic_size(float size) {
                m_orthographic_size = size;
                m_projection_matrix_dirty = true;
            }

            // 根据视口大小自动设置宽高比
            void set_viewport_size(float width, float height) {
                m_aspect_ratio = width / height;
                m_projection_matrix_dirty = true;
            }

            // ==================== 矩阵计算 ====================

            // 获取视图矩阵
            const glm::mat4& get_view_matrix() {
                update_view_matrix();
                return m_view_matrix;
            }

            // 获取投影矩阵
            const glm::mat4& get_projection_matrix() {
                update_projection_matrix();
                return m_projection_matrix;
            }

            // 获取视图投影矩阵
            glm::mat4 get_view_projection_matrix() {
                return get_projection_matrix() * get_view_matrix();
            }

            // 获取逆视图矩阵
            glm::mat4 get_inverse_view_matrix() {
                return glm::inverse(get_view_matrix());
            }

            // 获取逆投影矩阵
            glm::mat4 get_inverse_projection_matrix() {
                return glm::inverse(get_projection_matrix());
            }

            // 获取逆视图投影矩阵
            glm::mat4 get_inverse_view_projection_matrix() {
                return glm::inverse(get_view_projection_matrix());
            }

            // ==================== 视锥体 ====================

            // 获取视锥体
            const frustum& get_frustum() {
                update_frustum();
                return m_frustum;
            }

            // 测试点是否可见
            bool is_point_visible(const glm::vec3& point) {
                return get_frustum().is_point_inside(point);
            }

            // 测试球体是否可见
            bool is_sphere_visible(const glm::vec3& center, float radius) {
                return get_frustum().is_sphere_inside(center, radius);
            }

            // 测试包围盒是否可见
            bool is_aabb_visible(const glm::vec3& min, const glm::vec3& max) {
                return get_frustum().is_aabb_inside(min, max);
            }

            // ==================== 坐标转换 ====================

            // 世界坐标转屏幕坐标
            glm::vec3 world_to_screen(const glm::vec3& world_pos) {
                glm::vec4 clip_pos = get_view_projection_matrix() * glm::vec4(world_pos, 1.0f);
                if (clip_pos.w == 0.0f) {
                    return glm::vec3(0.0f);
                }
                glm::vec3 ndc = glm::vec3(clip_pos) / clip_pos.w;
                return ndc;
            }

            // 屏幕坐标转世界坐标(需要深度值)
            glm::vec3 screen_to_world(const glm::vec3& screen_pos) {
                glm::vec4 ndc = glm::vec4(screen_pos, 1.0f);
                glm::vec4 world_pos = get_inverse_view_projection_matrix() * ndc;
                return glm::vec3(world_pos) / world_pos.w;
            }

            // 屏幕坐标转世界射线(用于拾取)
            std::pair<glm::vec3, glm::vec3> screen_to_ray(const glm::vec2& screen_pos) {
                // 近平面点
                glm::vec3 near_point = screen_to_world(glm::vec3(screen_pos, -1.0f));
                // 远平面点
                glm::vec3 far_point = screen_to_world(glm::vec3(screen_pos, 1.0f));
                
                // 射线方向
                glm::vec3 direction = glm::normalize(far_point - near_point);
                
                return {near_point, direction};
            }

            // ==================== 重写基类方法 ====================

            // 更新世界变换矩阵
            void update_world_transform(const glm::mat4& parent_world = glm::mat4(1.0f)) override {
                transform_node::update_world_transform(parent_world);
                m_view_matrix_dirty = true;
            }

            // 克隆节点
            scene_node::ptr clone() const override {
                auto node = std::make_shared<camera_node>(get_name());
                node->m_projection_type = m_projection_type;
                node->m_fov = m_fov;
                node->m_aspect_ratio = m_aspect_ratio;
                node->m_near_plane = m_near_plane;
                node->m_far_plane = m_far_plane;
                node->m_orthographic_size = m_orthographic_size;
                node->set_position(get_position());
                node->set_rotation(get_rotation());
                node->set_scale(get_scale());
                node->set_visible(is_visible());
                node->set_user_data(get_user_data());
                return node;
            }

            // ==================== 工具函数 ====================

            // 看向目标点
            void look_at_target(const glm::vec3& target, const glm::vec3& world_up = glm::vec3(0.0f, 1.0f, 0.0f)) {
                look_at(target, world_up);
                m_view_matrix_dirty = true;
            }

            // 重置相机参数
            void reset_camera() {
                reset_transform();
                m_fov = 45.0f;
                m_aspect_ratio = 16.0f / 9.0f;
                m_near_plane = 0.1f;
                m_far_plane = 100.0f;
                m_orthographic_size = 10.0f;
                m_view_matrix_dirty = true;
                m_projection_matrix_dirty = true;
            }

        private:
            // 投影参数
            projection_type m_projection_type;
            float m_fov;                    // 视场角(角度)
            float m_aspect_ratio;           // 宽高比
            float m_near_plane;             // 近平面距离
            float m_far_plane;              // 远平面距离
            float m_orthographic_size;      // 正交投影尺寸

            // 矩阵缓存
            glm::mat4 m_view_matrix;
            glm::mat4 m_projection_matrix;
            frustum m_frustum;
            
            // 脏标志
            bool m_view_matrix_dirty;
            bool m_projection_matrix_dirty;

            // 更新视图矩阵
            void update_view_matrix() {
                if (m_view_matrix_dirty) {
                    // 视图矩阵是相机世界变换矩阵的逆矩阵
                    m_view_matrix = glm::inverse(get_world_transform());
                    m_view_matrix_dirty = false;
                }
            }

            // 更新投影矩阵
            void update_projection_matrix() {
                if (m_projection_matrix_dirty) {
                    if (m_projection_type == projection_type::perspective) {
                        m_projection_matrix = glm::perspective(
                            glm::radians(m_fov),
                            m_aspect_ratio,
                            m_near_plane,
                            m_far_plane
                        );
                    } else {
                        float half_height = m_orthographic_size * 0.5f;
                        float half_width = half_height * m_aspect_ratio;
                        m_projection_matrix = glm::ortho(
                            -half_width, half_width,
                            -half_height, half_height,
                            m_near_plane, m_far_plane
                        );
                    }
                    m_projection_matrix_dirty = false;
                }
            }

            // 更新视锥体
            void update_frustum() {
                m_frustum.extract_from_matrix(get_view_projection_matrix());
            }
        };

    }
}
