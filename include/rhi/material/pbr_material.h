#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "material_base.h"
#include "../asset/material_data.h"
#include <glm/glm.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace material {

    // PBR工作流类型
    enum class pbr_workflow {
        metallic_roughness,     // 金属度/粗糙度工作流（默认）
        specular_glossiness     // 高光度/光泽度工作流
    };

    // PBR材质
    // 基于物理的渲染材质，支持金属度/粗糙度工作流
    // 包含完整的PBR参数、纹理槽位映射和序列化支持
    class pbr_material : public material_base {
    public:

        pbr_material(const std::string& name = "unnamed_pbr")
            : material_base(name)
            , workflow_(pbr_workflow::metallic_roughness) {
            setup_default_params();
        }

        std::string get_type_name() const override {
            return "pbr_material";
        }

        // 获取/设置工作流
        void set_workflow(pbr_workflow workflow) { workflow_ = workflow; }
        pbr_workflow get_workflow() const { return workflow_; }

        // 便捷属性设置方法

        // 基础颜色
        void set_base_color(const glm::vec4& color) {
            set_param("base_color_factor", color);
        }
        glm::vec4 get_base_color() const {
            return get_param<glm::vec4>("base_color_factor", glm::vec4(1.0f));
        }

        // 金属度
        void set_metallic(float value) {
            set_param("metallic_factor", glm::clamp(value, 0.0f, 1.0f));
        }
        float get_metallic() const {
            return get_param<float>("metallic_factor", 0.0f);
        }

        // 粗糙度
        void set_roughness(float value) {
            set_param("roughness_factor", glm::clamp(value, 0.0f, 1.0f));
        }
        float get_roughness() const {
            return get_param<float>("roughness_factor", 0.5f);
        }

        // 法线强度
        void set_normal_scale(float value) {
            set_param("normal_scale", value);
        }
        float get_normal_scale() const {
            return get_param<float>("normal_scale", 1.0f);
        }

        // 遮挡强度
        void set_occlusion_strength(float value) {
            set_param("occlusion_strength", glm::clamp(value, 0.0f, 1.0f));
        }
        float get_occlusion_strength() const {
            return get_param<float>("occlusion_strength", 1.0f);
        }

        // 自发光颜色
        void set_emissive(const glm::vec3& color) {
            set_param("emissive_factor", color);
        }
        glm::vec3 get_emissive() const {
            return get_param<glm::vec3>("emissive_factor", glm::vec3(0.0f));
        }

        // 自发光强度
        void set_emissive_strength(float value) {
            set_param("emissive_strength", value);
        }
        float get_emissive_strength() const {
            return get_param<float>("emissive_strength", 1.0f);
        }

        // Alpha裁剪
        void set_alpha_cutoff(float value) {
            set_param("alpha_cutoff", value);
        }
        float get_alpha_cutoff() const {
            return get_param<float>("alpha_cutoff", 0.5f);
        }

        // 透明度
        void set_opacity(float value) {
            set_param("opacity", glm::clamp(value, 0.0f, 1.0f));
        }
        float get_opacity() const {
            return get_param<float>("opacity", 1.0f);
        }

        // 清漆（Clear Coat）- 模拟车漆等效果
        void set_clearcoat(float value) {
            set_param("clearcoat", glm::clamp(value, 0.0f, 1.0f));
        }
        float get_clearcoat() const {
            return get_param<float>("clearcoat", 0.0f);
        }

        void set_clearcoat_roughness(float value) {
            set_param("clearcoat_roughness", glm::clamp(value, 0.0f, 1.0f));
        }
        float get_clearcoat_roughness() const {
            return get_param<float>("clearcoat_roughness", 0.0f);
        }

        // 光泽（Sheen）- 模拟布料的微绒毛效果
        void set_sheen(float value) {
            set_param("sheen", glm::clamp(value, 0.0f, 1.0f));
        }
        float get_sheen() const {
            return get_param<float>("sheen", 0.0f);
        }

        // 各向异性
        void set_anisotropy(float value) {
            set_param("anisotropy", glm::clamp(value, 0.0f, 1.0f));
        }
        float get_anisotropy() const {
            return get_param<float>("anisotropy", 0.0f);
        }

        // 从material_data创建PBR材质
        bool from_material_data(const asset::material_data& data) override {
            // 调用基类设置基本属性
            material_base::from_material_data(data);

            // 设置alpha模式相关
            if (data.alpha_mode_value == asset::alpha_mode::blend) {
                set_opacity(data.base_color_factor.a);
            } else if (data.alpha_mode_value == asset::alpha_mode::mask) {
                set_alpha_cutoff(data.alpha_cutoff);
            }

            return true;
        }

        // 转换为material_data
        asset::material_data to_material_data() const override {
            asset::material_data data(name_);
            data.double_sided = two_sided_;
            data.base_color_factor = get_base_color();
            data.metallic_factor = get_metallic();
            data.roughness_factor = get_roughness();
            data.emissive_factor = get_emissive();
            data.alpha_cutoff = get_alpha_cutoff();
            data.normal_scale = get_normal_scale();
            data.occlusion_strength = get_occlusion_strength();
            data.emissive_strength = get_emissive_strength();

            data.alpha_mode_value =
                (get_opacity() < 1.0f) ? asset::alpha_mode::blend : asset::alpha_mode::opaque;

            return data;
        }

        // 克隆（返回unique_ptr<material_base>，与基类虚函数签名一致）
        std::unique_ptr<material_base> clone(const std::string& new_name = "") const override {
            auto cloned = std::make_unique<pbr_material>(
                new_name.empty() ? name_ + "_clone" : new_name
            );

            cloned->enabled_ = enabled_;
            cloned->two_sided_ = two_sided_;
            cloned->workflow_ = workflow_;
            cloned->params_ = params_;
            cloned->texture_paths_ = texture_paths_;
            // 纹理引用共享（浅拷贝）
            cloned->textures_ = textures_;

            return cloned;
        }

        // 快捷静态工厂方法

        // 创建默认灰色材质
        static std::shared_ptr<pbr_material> create_default() {
            auto mat = std::make_shared<pbr_material>("default");
            mat->set_base_color(glm::vec4(0.8f, 0.8f, 0.8f, 1.0f));
            mat->set_metallic(0.0f);
            mat->set_roughness(0.5f);
            return mat;
        }

        // 创建金属材质
        static std::shared_ptr<pbr_material> create_metal(const glm::vec3& color, float roughness = 0.3f) {
            auto mat = std::make_shared<pbr_material>("metal");
            mat->set_base_color(glm::vec4(color, 1.0f));
            mat->set_metallic(1.0f);
            mat->set_roughness(roughness);
            return mat;
        }

        // 创建非金属材质
        static std::shared_ptr<pbr_material> create_dielectric(const glm::vec3& color, float roughness = 0.5f) {
            auto mat = std::make_shared<pbr_material>("dielectric");
            mat->set_base_color(glm::vec4(color, 1.0f));
            mat->set_metallic(0.0f);
            mat->set_roughness(roughness);
            return mat;
        }

        // 创建发光材质
        static std::shared_ptr<pbr_material> create_emissive(const glm::vec3& color, float intensity = 1.0f) {
            auto mat = std::make_shared<pbr_material>("emissive");
            mat->set_base_color(glm::vec4(color, 1.0f));
            mat->set_emissive(color);
            mat->set_emissive_strength(intensity);
            return mat;
        }

        // 创建透明材质
        static std::shared_ptr<pbr_material> create_transparent(const glm::vec3& color, float opacity = 0.5f) {
            auto mat = std::make_shared<pbr_material>("transparent");
            mat->set_base_color(glm::vec4(color, opacity));
            mat->set_opacity(opacity);
            return mat;
        }

        // 创建次表面散射材质
        static std::shared_ptr<pbr_material> create_subsurface(const glm::vec3& color) {
            auto mat = std::make_shared<pbr_material>("subsurface");
            mat->set_base_color(glm::vec4(color, 1.0f));
            mat->set_param("subsurface", 0.5f);
            mat->set_param("subsurface_color", color);
            return mat;
        }

        // 从asset::material_data创建
        static std::shared_ptr<pbr_material> from_data(const asset::material_data& data) {
            auto mat = std::make_shared<pbr_material>(data.name);
            mat->from_material_data(data);
            return mat;
        }

        // 比较
        bool equals(const material_base& other) const override {
            if (get_type_name() != other.get_type_name()) return false;
            const auto& pbr_other = static_cast<const pbr_material&>(other);
            return material_base::equals(other) &&
                   workflow_ == pbr_other.workflow_ &&
                   get_base_color() == pbr_other.get_base_color() &&
                   get_metallic() == pbr_other.get_metallic() &&
                   get_roughness() == pbr_other.get_roughness();
        }

    private:
        // 设置默认参数
        void setup_default_params() {
            set_param("base_color_factor", glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
            set_param("metallic_factor", 0.0f);
            set_param("roughness_factor", 0.5f);
            set_param("normal_scale", 1.0f);
            set_param("occlusion_strength", 1.0f);
            set_param("emissive_factor", glm::vec3(0.0f));
            set_param("emissive_strength", 1.0f);
            set_param("alpha_cutoff", 0.5f);
            set_param("opacity", 1.0f);
            set_param("clearcoat", 0.0f);
            set_param("clearcoat_roughness", 0.0f);
            set_param("sheen", 0.0f);
            set_param("anisotropy", 0.0f);
            set_param("subsurface", 0.0f);
            set_param("subsurface_color", glm::vec3(1.0f));
        }

        pbr_workflow workflow_;     // PBR工作流
    };

} // namespace material
} // namespace rhi
