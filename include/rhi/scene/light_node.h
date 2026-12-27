#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "transform_node.h"
#include <glm/gtc/matrix_transform.hpp>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
    namespace scene {

        // 灯光类型
        enum class light_type {
            directional,    // 平行光(太阳光)
            point,          // 点光源(灯泡)
            spot            // 聚光灯(手电筒)
        };

        // 灯光阴影配置
        struct shadow_config {
            bool enabled = false;               // 是否启用阴影
            int resolution = 1024;              // 阴影贴图分辨率
            float bias = 0.005f;                // 阴影偏移(避免阴影瑕疵)
            float normal_bias = 0.0f;           // 法线偏移
            int cascade_count = 1;              // 级联阴影数量(仅平行光)
            float split_factor = 0.5f;          // 级联分割因子
        };

        // 灯光节点基类
        class light_node : public transform_node {
        public:
            using ptr = std::shared_ptr<light_node>;

            // 构造函数
            explicit light_node(const std::string& name = "light_node", light_type type = light_type::directional)
                : transform_node(name)
                , m_light_type(type)
                , m_color(1.0f)
                , m_intensity(1.0f)
                , m_range(10.0f)
                , m_inner_cone_angle(15.0f)
                , m_outer_cone_angle(30.0f)
                , m_cast_shadow(false)
                , m_shadow_config{} {
            }

            // 虚析构函数
            ~light_node() override = default;

            // ==================== 灯光属性 ====================

            // 获取灯光类型
            light_type get_light_type() const {
                return m_light_type;
            }

            // 设置灯光类型
            void set_light_type(light_type type) {
                m_light_type = type;
            }

            // 获取灯光颜色
            const glm::vec3& get_color() const {
                return m_color;
            }

            // 设置灯光颜色
            void set_color(const glm::vec3& color) {
                m_color = color;
            }

            // 设置灯光颜色(RGB 0-255)
            void set_color_rgb(uint8_t r, uint8_t g, uint8_t b) {
                m_color = glm::vec3(r, g, b) / 255.0f;
            }

            // 获取灯光强度
            float get_intensity() const {
                return m_intensity;
            }

            // 设置灯光强度
            void set_intensity(float intensity) {
                m_intensity = intensity;
            }

            // 获取有效强度(颜色 * 强度)
            glm::vec3 get_effective_intensity() const {
                return m_color * m_intensity;
            }

            // ==================== 点光源属性 ====================

            // 获取光照范围
            float get_range() const {
                return m_range;
            }

            // 设置光照范围
            void set_range(float range) {
                m_range = range;
            }

            // 计算衰减因子
            float calculate_attenuation(float distance) const {
                if (m_light_type != light_type::point && m_light_type != light_type::spot) {
                    return 1.0f;
                }

                // 使用距离衰减公式
                float attenuation = 1.0f / (1.0f + 0.09f * distance + 0.032f * distance * distance);
                
                // 超出范围则完全衰减
                if (distance >= m_range) {
                    attenuation = 0.0f;
                }

                return attenuation;
            }

            // ==================== 聚光灯属性 ====================

            // 获取内锥角(角度)
            float get_inner_cone_angle() const {
                return m_inner_cone_angle;
            }

            // 设置内锥角(角度)
            void set_inner_cone_angle(float angle) {
                m_inner_cone_angle = angle;
            }

            // 获取外锥角(角度)
            float get_outer_cone_angle() const {
                return m_outer_cone_angle;
            }

            // 设置外锥角(角度)
            void set_outer_cone_angle(float angle) {
                m_outer_cone_angle = angle;
            }

            // 计算聚光灯衰减
            float calculate_spot_attenuation(const glm::vec3& light_to_point) const {
                if (m_light_type != light_type::spot) {
                    return 1.0f;
                }

                // 计算光线方向与聚光灯方向的夹角
                glm::vec3 light_dir = get_forward();
                glm::vec3 to_point = glm::normalize(light_to_point);
                float cos_angle = glm::dot(light_dir, -to_point);
                
                // 转换角度到余弦值
                float cos_inner = glm::cos(glm::radians(m_inner_cone_angle));
                float cos_outer = glm::cos(glm::radians(m_outer_cone_angle));
                
                // 平滑过渡
                if (cos_angle < cos_outer) {
                    return 0.0f;
                } else if (cos_angle > cos_inner) {
                    return 1.0f;
                } else {
                    return (cos_angle - cos_outer) / (cos_inner - cos_outer);
                }
            }

            // ==================== 阴影属性 ====================

            // 是否投射阴影
            bool is_cast_shadow() const {
                return m_cast_shadow;
            }

            // 设置是否投射阴影
            void set_cast_shadow(bool cast) {
                m_cast_shadow = cast;
            }

            // 获取阴影配置
            const shadow_config& get_shadow_config() const {
                return m_shadow_config;
            }

            // 设置阴影配置
            void set_shadow_config(const shadow_config& config) {
                m_shadow_config = config;
                m_cast_shadow = config.enabled;
            }

            // ==================== 光照计算 ====================

            // 计算光照贡献(简化版,用于前向渲染)
            struct light_contribution {
                glm::vec3 direction;        // 光线方向(指向光源)
                glm::vec3 color;            // 光照颜色
                float attenuation;          // 衰减因子
                float spot_factor;          // 聚光灯因子
            };

            light_contribution calculate_contribution(const glm::vec3& world_position) const {
                light_contribution result;
                
                switch (m_light_type) {
                    case light_type::directional: {
                        // 平行光:方向固定,无衰减
                        result.direction = glm::normalize(-get_world_forward());
                        result.color = get_effective_intensity();
                        result.attenuation = 1.0f;
                        result.spot_factor = 1.0f;
                        break;
                    }
                    
                    case light_type::point: {
                        // 点光源:从位置到目标的方向,有距离衰减
                        glm::vec3 light_to_point = world_position - get_world_position();
                        float distance = glm::length(light_to_point);
                        result.direction = glm::normalize(-light_to_point);
                        result.color = get_effective_intensity();
                        result.attenuation = calculate_attenuation(distance);
                        result.spot_factor = 1.0f;
                        break;
                    }
                    
                    case light_type::spot: {
                        // 聚光灯:方向 + 距离衰减 + 锥形衰减
                        glm::vec3 light_to_point = world_position - get_world_position();
                        float distance = glm::length(light_to_point);
                        result.direction = glm::normalize(-light_to_point);
                        result.color = get_effective_intensity();
                        result.attenuation = calculate_attenuation(distance);
                        result.spot_factor = calculate_spot_attenuation(light_to_point);
                        break;
                    }
                }
                
                return result;
            }

            // ==================== 重写基类方法 ====================

            // 克隆节点
            scene_node::ptr clone() const override {
                auto node = std::make_shared<light_node>(get_name(), m_light_type);
                node->m_color = m_color;
                node->m_intensity = m_intensity;
                node->m_range = m_range;
                node->m_inner_cone_angle = m_inner_cone_angle;
                node->m_outer_cone_angle = m_outer_cone_angle;
                node->m_cast_shadow = m_cast_shadow;
                node->m_shadow_config = m_shadow_config;
                node->set_position(get_position());
                node->set_rotation(get_rotation());
                node->set_scale(get_scale());
                node->set_visible(is_visible());
                node->set_user_data(get_user_data());
                return node;
            }

        private:
            light_type m_light_type;        // 灯光类型
            glm::vec3 m_color;              // 灯光颜色
            float m_intensity;              // 灯光强度
            float m_range;                  // 点光源/聚光灯范围
            float m_inner_cone_angle;       // 聚光灯内锥角(角度)
            float m_outer_cone_angle;       // 聚光灯外锥角(角度)
            bool m_cast_shadow;             // 是否投射阴影
            shadow_config m_shadow_config;  // 阴影配置
        };

        // 平行光节点(便捷创建)
        class directional_light_node : public light_node {
        public:
            using ptr = std::shared_ptr<directional_light_node>;

            explicit directional_light_node(const std::string& name = "directional_light")
                : light_node(name, light_type::directional) {
            }

            static ptr create(const std::string& name = "directional_light") {
                return std::make_shared<directional_light_node>(name);
            }
        };

        // 点光源节点(便捷创建)
        class point_light_node : public light_node {
        public:
            using ptr = std::shared_ptr<point_light_node>;

            explicit point_light_node(const std::string& name = "point_light")
                : light_node(name, light_type::point) {
            }

            static ptr create(const std::string& name = "point_light") {
                return std::make_shared<point_light_node>(name);
            }
        };

        // 聚光灯节点(便捷创建)
        class spot_light_node : public light_node {
        public:
            using ptr = std::shared_ptr<spot_light_node>;

            explicit spot_light_node(const std::string& name = "spot_light")
                : light_node(name, light_type::spot) {
            }

            static ptr create(const std::string& name = "spot_light") {
                return std::make_shared<spot_light_node>(name);
            }
        };

    }
}
