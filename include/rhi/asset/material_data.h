#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include <string>
#include <glm/glm.hpp>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
    namespace asset {

        // 材质透明模式
        enum class alpha_mode {
            opaque,         // 不透明
            mask,           // 遮罩(Alpha测试)
            blend           // 混合(半透明)
        };

        // 纹理信息
        struct texture_info {
            std::string path;           // 纹理路径
            int32_t tex_coord_set;      // 纹理坐标集索引
            float scale;                // 缩放(法线贴图用)

            texture_info()
                : tex_coord_set(0)
                , scale(1.0f) {
            }

            explicit texture_info(const std::string& texture_path)
                : path(texture_path)
                , tex_coord_set(0)
                , scale(1.0f) {
            }

            bool is_valid() const {
                return !path.empty();
            }
        };

        // PBR材质数据
        struct material_data {
            std::string name;                       // 材质名称

            // PBR基础参数
            glm::vec4 base_color_factor;            // 基础颜色因子
            float metallic_factor;                  // 金属度因子
            float roughness_factor;                 // 粗糙度因子
            glm::vec3 emissive_factor;              // 自发光因子

            // 纹理
            texture_info base_color_texture;        // 基础颜色纹理
            texture_info metallic_roughness_texture; // 金属度粗糙度纹理
            texture_info normal_texture;            // 法线纹理
            texture_info occlusion_texture;         // 遮挡纹理
            texture_info emissive_texture;          // 自发光纹理

            // 透明度
            alpha_mode alpha_mode_value;            // 透明模式
            float alpha_cutoff;                     // Alpha裁剪阈值

            // 双面渲染
            bool double_sided;                      // 是否双面渲染

            // 扩展属性
            float normal_scale;                     // 法线强度
            float occlusion_strength;               // 遮挡强度
            float emissive_strength;                // 自发光强度

            // 默认构造
            material_data()
                : base_color_factor(1.0f)
                , metallic_factor(0.0f)
                , roughness_factor(0.5f)
                , emissive_factor(0.0f)
                , alpha_mode_value(alpha_mode::opaque)
                , alpha_cutoff(0.5f)
                , double_sided(false)
                , normal_scale(1.0f)
                , occlusion_strength(1.0f)
                , emissive_strength(1.0f) {
            }

            // 带名称构造
            explicit material_data(const std::string& material_name)
                : name(material_name)
                , base_color_factor(1.0f)
                , metallic_factor(0.0f)
                , roughness_factor(0.5f)
                , emissive_factor(0.0f)
                , alpha_mode_value(alpha_mode::opaque)
                , alpha_cutoff(0.5f)
                , double_sided(false)
                , normal_scale(1.0f)
                , occlusion_strength(1.0f)
                , emissive_strength(1.0f) {
            }

            // 创建默认材质
            static material_data create_default() {
                material_data mat("default_material");
                mat.base_color_factor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f);
                mat.metallic_factor = 0.0f;
                mat.roughness_factor = 0.5f;
                return mat;
            }

            // 创建金属材质
            static material_data create_metallic(const glm::vec3& color) {
                material_data mat("metallic");
                mat.base_color_factor = glm::vec4(color, 1.0f);
                mat.metallic_factor = 1.0f;
                mat.roughness_factor = 0.3f;
                return mat;
            }

            // 创建电介质材质
            static material_data create_dielectric(const glm::vec3& color) {
                material_data mat("dielectric");
                mat.base_color_factor = glm::vec4(color, 1.0f);
                mat.metallic_factor = 0.0f;
                mat.roughness_factor = 0.5f;
                return mat;
            }

            // 创建发光材质
            static material_data create_emissive(const glm::vec3& color, float intensity) {
                material_data mat("emissive");
                mat.base_color_factor = glm::vec4(color, 1.0f);
                mat.emissive_factor = color;
                mat.emissive_strength = intensity;
                return mat;
            }

            // 检查是否透明
            bool is_transparent() const {
                return alpha_mode_value == alpha_mode::blend ||
                       (alpha_mode_value == alpha_mode::mask && base_color_factor.a < alpha_cutoff);
            }

            // 检查是否使用纹理
            bool has_base_color_texture() const {
                return base_color_texture.is_valid();
            }

            bool has_metallic_roughness_texture() const {
                return metallic_roughness_texture.is_valid();
            }

            bool has_normal_texture() const {
                return normal_texture.is_valid();
            }

            bool has_occlusion_texture() const {
                return occlusion_texture.is_valid();
            }

            bool has_emissive_texture() const {
                return emissive_texture.is_valid();
            }

            // 获取纹理数量
            int get_texture_count() const {
                int count = 0;
                if (has_base_color_texture()) count++;
                if (has_metallic_roughness_texture()) count++;
                if (has_normal_texture()) count++;
                if (has_occlusion_texture()) count++;
                if (has_emissive_texture()) count++;
                return count;
            }
        };

    }
}
