#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../types.h"
#include "../asset/material_data.h"
#include "../resources.h"
#include "../../message/print.hpp"
#include <string>
#include <memory>
#include <vector>
#include <unordered_map>
#include <any>
#include <functional>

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

    // 材质参数语义类型
    enum class material_param_semantic {
        base_color,             // 基础颜色（vec4）
        metallic,               // 金属度（float）
        roughness,              // 粗糙度（float）
        normal_scale,           // 法线强度（float）
        occlusion_strength,     // 遮挡强度（float）
        emissive,               // 自发光颜色（vec3）
        emissive_strength,      // 自发光强度（float）
        alpha_cutoff,           // Alpha裁剪阈值（float）
        opacity,                // 不透明度（float）
        specular,               // 高光度（float）
        anisotropy,             // 各向异性（float）
        clearcoat,              // 清漆强度（float）
        clearcoat_roughness,    // 清漆粗糙度（float）
        sheen,                  // 光泽度（float）
        sheen_tint,             // 光泽色调（float）
        subsurface,             // 次表面散射（float）
        subsurface_color,       // 次表面颜色（vec3）
        custom                  // 用户自定义
    };

    // 材质参数值类型
    enum class material_value_type {
        float_val,
        vec2_val,
        vec3_val,
        vec4_val,
        int_val,
        bool_val,
        texture_ref,            // 纹理引用
        string_val
    };

    // 纹理槽位语义
    enum class texture_slot {
        base_color,             // 基础颜色纹理
        metallic_roughness,     // 金属度/粗糙度纹理
        normal,                 // 法线纹理
        occlusion,              // 遮挡纹理
        emissive,               // 自发光纹理
        specular,               // 高光纹理
        anisotropy,             // 各向异性纹理
        clearcoat,              // 清漆纹理
        sheen,                  // 光泽纹理
        subsurface,             // 次表面纹理
        custom_0, custom_1, custom_2, custom_3  // 自定义槽位
    };

    // 材质参数定义（描述一个参数的元数据）
    struct material_param_def {
        std::string name;                       // 参数名称
        material_param_semantic semantic;       // 语义类型
        material_value_type value_type;         // 值类型
        std::any default_value;                 // 默认值
        float min_val = 0.0f;                   // 最小值（数值类型）
        float max_val = 1.0f;                   // 最大值（数值类型）
        std::string description;                // 参数描述
        bool is_overridable = true;             // 是否可在实例中覆盖

        // 创建浮点参数定义
        static material_param_def make_float(const std::string& name,
                                              material_param_semantic semantic,
                                              float default_val,
                                              float min_v = 0.0f, float max_v = 1.0f,
                                              const std::string& desc = "") {
            material_param_def def;
            def.name = name;
            def.semantic = semantic;
            def.value_type = material_value_type::float_val;
            def.default_value = default_val;
            def.min_val = min_v;
            def.max_val = max_v;
            def.description = desc;
            return def;
        }

        // 创建颜色参数定义
        static material_param_def make_color(const std::string& name,
                                              material_param_semantic semantic,
                                              const glm::vec4& default_val,
                                              const std::string& desc = "") {
            material_param_def def;
            def.name = name;
            def.semantic = semantic;
            def.value_type = material_value_type::vec4_val;
            def.default_value = default_val;
            def.description = desc;
            return def;
        }

        // 创建纹理引用参数定义
        static material_param_def make_texture(const std::string& name,
                                                material_param_semantic semantic,
                                                texture_slot slot,
                                                const std::string& desc = "") {
            material_param_def def;
            def.name = name;
            def.semantic = semantic;
            def.value_type = material_value_type::texture_ref;
            def.default_value = static_cast<int>(slot);
            def.description = desc;
            return def;
        }
    };

    // 材质基类
    // 定义材质的核心接口和生命周期管理
    // 材质可以包含参数、纹理引用，并支持序列化
    class material_base {
    public:
        using ptr = std::shared_ptr<material_base>;

        material_base(const std::string& name = "unnamed_material")
            : name_(name), enabled_(true), two_sided_(false) {}

        virtual ~material_base() = default;

        // 获取材质名称
        const std::string& get_name() const { return name_; }

        // 设置材质名称
        void set_name(const std::string& name) { name_ = name; }

        // 启用/禁用材质
        void set_enabled(bool enabled) { enabled_ = enabled; }
        bool is_enabled() const { return enabled_; }

        // 获取/设置双面渲染
        void set_two_sided(bool two_sided) { two_sided_ = two_sided; }
        bool is_two_sided() const { return two_sided_; }

        // 获取材质类型名称（子类实现）
        virtual std::string get_type_name() const = 0;

        // 设置参数值
        template<typename T>
        void set_param(const std::string& name, const T& value) {
            auto it = params_.find(name);
            if (it != params_.end()) {
                it->second = value;
            } else {
                params_[name] = value;
            }
        }

        // 获取参数值
        template<typename T>
        T get_param(const std::string& name, const T& default_val = T{}) const {
            auto it = params_.find(name);
            if (it != params_.end()) {
                try {
                    return std::any_cast<T>(it->second);
                } catch (const std::bad_any_cast&) {
                    return default_val;
                }
            }
            return default_val;
        }

        // 检查参数是否存在
        bool has_param(const std::string& name) const {
            return params_.find(name) != params_.end();
        }

        // 获取所有参数名
        std::vector<std::string> get_param_names() const {
            std::vector<std::string> names;
            for (const auto& [name, _] : params_) {
                names.push_back(name);
            }
            return names;
        }

        // 设置纹理引用
        void set_texture(texture_slot slot, std::shared_ptr<texture> tex) {
            textures_[slot] = tex;
        }

        // 获取纹理引用
        std::shared_ptr<texture> get_texture(texture_slot slot) const {
            auto it = textures_.find(slot);
            return it != textures_.end() ? it->second : nullptr;
        }

        // 检查是否有指定纹理
        bool has_texture(texture_slot slot) const {
            return textures_.find(slot) != textures_.end();
        }

        // 获取所有纹理槽位
        std::vector<texture_slot> get_texture_slots() const {
            std::vector<texture_slot> slots;
            for (const auto& [slot, _] : textures_) {
                slots.push_back(slot);
            }
            return slots;
        }

        // 设置纹理路径（延迟加载用）
        void set_texture_path(texture_slot slot, const std::string& path) {
            texture_paths_[slot] = path;
            // 同步更新textures_映射，使get_texture_slots()能返回已设置的槽位
            if (textures_.find(slot) == textures_.end()) {
                textures_[slot] = nullptr;
            }
        }

        // 获取纹理路径
        std::string get_texture_path(texture_slot slot) const {
            auto it = texture_paths_.find(slot);
            return it != texture_paths_.end() ? it->second : "";
        }

        // 初始化材质（创建着色器变体等）
        virtual bool initialize() {
            if (initialized_) return true;
            initialized_ = true;
            return true;
        }

        // 关闭材质（释放资源）
        virtual void shutdown() {
            textures_.clear();
            params_.clear();
            initialized_ = false;
        }

        // 是否已初始化
        bool is_initialized() const { return initialized_; }

        // 从material_data创建（子类实现）
        virtual bool from_material_data(const asset::material_data& data) {
            name_ = data.name;
            two_sided_ = data.double_sided;

            set_param("base_color_factor", data.base_color_factor);
            set_param("metallic_factor", data.metallic_factor);
            set_param("roughness_factor", data.roughness_factor);
            set_param("emissive_factor", data.emissive_factor);
            set_param("alpha_cutoff", data.alpha_cutoff);
            set_param("normal_scale", data.normal_scale);
            set_param("occlusion_strength", data.occlusion_strength);
            set_param("emissive_strength", data.emissive_strength);

            if (data.base_color_texture.is_valid()) {
                set_texture_path(texture_slot::base_color, data.base_color_texture.path);
            }
            if (data.metallic_roughness_texture.is_valid()) {
                set_texture_path(texture_slot::metallic_roughness, data.metallic_roughness_texture.path);
            }
            if (data.normal_texture.is_valid()) {
                set_texture_path(texture_slot::normal, data.normal_texture.path);
            }
            if (data.occlusion_texture.is_valid()) {
                set_texture_path(texture_slot::occlusion, data.occlusion_texture.path);
            }
            if (data.emissive_texture.is_valid()) {
                set_texture_path(texture_slot::emissive, data.emissive_texture.path);
            }

            return true;
        }

        // 转换为material_data（子类实现）
        virtual asset::material_data to_material_data() const {
            asset::material_data data(name_);
            data.double_sided = two_sided_;
            data.base_color_factor = get_param<glm::vec4>("base_color_factor", glm::vec4(1.0f));
            data.metallic_factor = get_param<float>("metallic_factor", 0.0f);
            data.roughness_factor = get_param<float>("roughness_factor", 0.5f);
            data.emissive_factor = get_param<glm::vec3>("emissive_factor", glm::vec3(0.0f));
            data.alpha_cutoff = get_param<float>("alpha_cutoff", 0.5f);
            data.normal_scale = get_param<float>("normal_scale", 1.0f);
            data.occlusion_strength = get_param<float>("occlusion_strength", 1.0f);
            data.emissive_strength = get_param<float>("emissive_strength", 1.0f);
            return data;
        }

        // 克隆材质（使用unique_ptr避免MSVC shared_ptr模板特化问题）
        virtual std::unique_ptr<material_base> clone(const std::string& new_name = "") const = 0;

        // 比较两个材质是否相等
        virtual bool equals(const material_base& other) const {
            return name_ == other.name_ &&
                   two_sided_ == other.two_sided_;
        }

    protected:
        std::string name_;                                      // 材质名称
        bool enabled_;                                          // 是否启用
        bool two_sided_;                                        // 是否双面渲染
        bool initialized_ = false;                              // 是否已初始化
        std::unordered_map<std::string, std::any> params_;      // 参数键值对
        std::unordered_map<texture_slot, std::shared_ptr<texture>> textures_;    // 纹理引用
        std::unordered_map<texture_slot, std::string> texture_paths_;            // 纹理路径（延迟加载）
    };

} // namespace material
} // namespace rhi
