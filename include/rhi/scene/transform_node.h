#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "scene_node.h"
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>
#include <glm/gtx/matrix_decompose.hpp>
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

        // 变换节点
        // 提供位置、旋转、缩放的管理,自动计算变换矩阵
        class transform_node : public scene_node {
        public:
            using ptr = std::shared_ptr<transform_node>;

            // 构造函数
            explicit transform_node(const std::string& name = "transform_node")
                : scene_node(name, node_type::transform)
                , m_position(0.0f)
                , m_rotation(1.0f, 0.0f, 0.0f, 0.0f)  // 单位四元数
                , m_scale(1.0f)
                , m_transform_dirty(true) {
            }

            // 虚析构函数
            ~transform_node() override = default;

            // ==================== 位置管理 ====================

            // 获取本地位置
            const glm::vec3& get_position() const {
                return m_position;
            }

            // 设置本地位置
            void set_position(const glm::vec3& position) {
                m_position = position;
                m_transform_dirty = true;
                mark_dirty();
            }

            // 设置本地位置(分量形式)
            void set_position(float x, float y, float z) {
                set_position(glm::vec3(x, y, z));
            }

            // 移动(相对位移)
            void translate(const glm::vec3& delta) {
                m_position += delta;
                m_transform_dirty = true;
                mark_dirty();
            }

            // 沿本地轴移动
            void translate_local(const glm::vec3& delta) {
                // 将本地坐标系的位移转换到世界坐标系
                m_position += m_rotation * delta;
                m_transform_dirty = true;
                mark_dirty();
            }

            // 获取世界位置
            glm::vec3 get_world_position() const {
                return glm::vec3(get_world_transform()[3]);
            }

            // ==================== 旋转管理 ====================

            // 获取本地旋转(四元数)
            const glm::quat& get_rotation() const {
                return m_rotation;
            }

            // 设置本地旋转(四元数)
            void set_rotation(const glm::quat& rotation) {
                m_rotation = glm::normalize(rotation);
                m_transform_dirty = true;
                mark_dirty();
            }

            // 设置本地旋转(欧拉角,弧度)
            // 游戏惯例：正偏航(Y)=向右转，正俯仰(X)=向上看，正翻滚(Z)=向右倾
            void set_rotation_euler(const glm::vec3& euler_angles) {
                // 取反偏航分量以匹配游戏惯例（正偏航=顺时针俯视Y轴=向右转）
                m_rotation = glm::normalize(glm::quat(glm::vec3(euler_angles.x, -euler_angles.y, euler_angles.z)));
                m_transform_dirty = true;
                mark_dirty();
            }

            // 设置本地旋转(欧拉角,角度)
            void set_rotation_euler_degrees(const glm::vec3& degrees) {
                set_rotation_euler(glm::radians(degrees));
            }

            // 设置本地旋转(轴角)
            void set_rotation_axis_angle(const glm::vec3& axis, float angle) {
                m_rotation = glm::angleAxis(angle, glm::normalize(axis));
                m_transform_dirty = true;
                mark_dirty();
            }

            // 旋转(相对旋转)
            void rotate(const glm::quat& delta_rotation) {
                m_rotation = glm::normalize(delta_rotation * m_rotation);
                m_transform_dirty = true;
                mark_dirty();
            }

            // 绕轴旋转(弧度)
            void rotate_axis_angle(const glm::vec3& axis, float angle) {
                rotate(glm::angleAxis(angle, glm::normalize(axis)));
            }

            // 绕轴旋转(角度)
            void rotate_axis_angle_degrees(const glm::vec3& axis, float degrees) {
                rotate_axis_angle(axis, glm::radians(degrees));
            }

            // 绕本地轴旋转
            void rotate_local(const glm::vec3& axis, float angle) {
                glm::quat local_rotation = glm::angleAxis(angle, glm::normalize(axis));
                m_rotation = glm::normalize(m_rotation * local_rotation);
                m_transform_dirty = true;
                mark_dirty();
            }

            // 获取欧拉角(弧度)
            // 返回值遵循游戏惯例：正偏航=向右转
            glm::vec3 get_euler_angles() const {
                auto euler = glm::eulerAngles(m_rotation);
                euler.y = -euler.y; // 反转偏航以匹配游戏惯例
                return euler;
            }

            // 获取欧拉角(角度)
            glm::vec3 get_euler_angles_degrees() const {
                return glm::degrees(get_euler_angles());
            }

            // 获取世界旋转
            glm::quat get_world_rotation() const {
                // 从世界矩阵提取旋转
                glm::mat4 world = get_world_transform();
                glm::vec3 scale;
                glm::quat rotation;
                glm::vec3 translation;
                glm::vec3 skew;
                glm::vec4 perspective;
                glm::decompose(world, scale, rotation, translation, skew, perspective);
                return rotation;
            }

            // ==================== 缩放管理 ====================

            // 获取本地缩放
            const glm::vec3& get_scale() const {
                return m_scale;
            }

            // 设置本地缩放
            void set_scale(const glm::vec3& scale) {
                m_scale = scale;
                m_transform_dirty = true;
                mark_dirty();
            }

            // 设置统一缩放
            void set_scale_uniform(float scale) {
                set_scale(glm::vec3(scale));
            }

            // 缩放(相对缩放)
            void scale_by(const glm::vec3& delta) {
                m_scale *= delta;
                m_transform_dirty = true;
                mark_dirty();
            }

            // 获取世界缩放
            glm::vec3 get_world_scale() const {
                // 从世界矩阵提取缩放
                glm::mat4 world = get_world_transform();
                glm::vec3 scale;
                glm::quat rotation;
                glm::vec3 translation;
                glm::vec3 skew;
                glm::vec4 perspective;
                glm::decompose(world, scale, rotation, translation, skew, perspective);
                return scale;
            }

            // ==================== 方向向量 ====================

            // 获取前方向(本地坐标系-Z轴)
            glm::vec3 get_forward() const {
                return glm::normalize(m_rotation * glm::vec3(0.0f, 0.0f, -1.0f));
            }

            // 获取上方向(本地坐标系Y轴)
            glm::vec3 get_up() const {
                return glm::normalize(m_rotation * glm::vec3(0.0f, 1.0f, 0.0f));
            }

            // 获取右方向(本地坐标系X轴)
            glm::vec3 get_right() const {
                return glm::normalize(m_rotation * glm::vec3(1.0f, 0.0f, 0.0f));
            }

            // 获取世界前方向
            glm::vec3 get_world_forward() const {
                glm::quat world_rotation = get_world_rotation();
                return glm::normalize(world_rotation * glm::vec3(0.0f, 0.0f, -1.0f));
            }

            // 获取世界上方向
            glm::vec3 get_world_up() const {
                glm::quat world_rotation = get_world_rotation();
                return glm::normalize(world_rotation * glm::vec3(0.0f, 1.0f, 0.0f));
            }

            // 获取世界右方向
            glm::vec3 get_world_right() const {
                glm::quat world_rotation = get_world_rotation();
                return glm::normalize(world_rotation * glm::vec3(1.0f, 0.0f, 0.0f));
            }

            // ==================== 变换矩阵计算 ====================

            // 更新变换矩阵
            void update_transform() {
                if (m_transform_dirty) {
                    // TRS矩阵: 先缩放,再旋转,最后平移
                    glm::mat4 translation_matrix = glm::translate(glm::mat4(1.0f), m_position);
                    glm::mat4 rotation_matrix = glm::toMat4(m_rotation);
                    glm::mat4 scale_matrix = glm::scale(glm::mat4(1.0f), m_scale);
                    
                    set_local_transform(translation_matrix * rotation_matrix * scale_matrix);
                    m_transform_dirty = false;
                }
            }

            // 从变换矩阵分解TRS
            void decompose_from_matrix(const glm::mat4& matrix) {
                glm::vec3 skew;
                glm::vec4 perspective;
                glm::decompose(matrix, m_scale, m_rotation, m_position, skew, perspective);
                m_rotation = glm::normalize(m_rotation);
                m_transform_dirty = true;
                mark_dirty();
            }

            // ==================== 重写基类方法 ====================

            // 更新世界变换矩阵
            void update_world_transform(const glm::mat4& parent_world = glm::mat4(1.0f)) override {
                update_transform();
                scene_node::update_world_transform(parent_world);
            }

            // 克隆节点
            scene_node::ptr clone() const override {
                auto node = std::make_shared<transform_node>(get_name());
                node->m_position = m_position;
                node->m_rotation = m_rotation;
                node->m_scale = m_scale;
                node->m_transform_dirty = true;
                node->set_visible(is_visible());
                node->set_user_data(get_user_data());
                return node;
            }

            // ==================== 工具函数 ====================

            // 看向目标点
            void look_at(const glm::vec3& target, const glm::vec3& world_up = glm::vec3(0.0f, 1.0f, 0.0f)) {
                glm::vec3 direction = glm::normalize(target - m_position);
                m_rotation = glm::quatLookAt(direction, world_up);
                m_transform_dirty = true;
                mark_dirty();
            }

            // 重置变换
            void reset_transform() {
                m_position = glm::vec3(0.0f);
                m_rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
                m_scale = glm::vec3(1.0f);
                m_transform_dirty = true;
                mark_dirty();
            }

            // 插值变换(用于动画)
            void interpolate(const transform_node& from, const transform_node& to, float t) {
                m_position = glm::mix(from.m_position, to.m_position, t);
                m_rotation = glm::slerp(from.m_rotation, to.m_rotation, t);
                m_scale = glm::mix(from.m_scale, to.m_scale, t);
                m_transform_dirty = true;
                mark_dirty();
            }

        private:
            glm::vec3 m_position;       // 本地位置
            glm::quat m_rotation;       // 本地旋转(四元数)
            glm::vec3 m_scale;          // 本地缩放
            bool m_transform_dirty;     // 变换矩阵是否需要更新
        };

    }
}
