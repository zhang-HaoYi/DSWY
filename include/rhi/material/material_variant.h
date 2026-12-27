#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../shader_variant.h"
#include "material_base.h"
#include "pbr_material.h"
#include "../device.h"
#include "../resources.h"
#include "../../message/print.hpp"
#include <string>
#include <memory>
#include <unordered_map>
#include <functional>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace material {

    enum class material_variant_feature : uint32_t {
        none = 0,
        normal_map = 1 << 0,
        roughness_map = 1 << 1,
        metallic_map = 1 << 2,
        occlusion_map = 1 << 3,
        emissive_map = 1 << 4,
        base_color_map = 1 << 5,
        alpha_test = 1 << 6,
        double_sided = 1 << 7,
        
        all_maps = normal_map | roughness_map | metallic_map | occlusion_map | emissive_map | base_color_map,
        all = all_maps | alpha_test | double_sided
    };

    inline material_variant_feature operator|(material_variant_feature a, material_variant_feature b) {
        return static_cast<material_variant_feature>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
    }

    inline material_variant_feature operator&(material_variant_feature a, material_variant_feature b) {
        return static_cast<material_variant_feature>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
    }

    inline material_variant_feature& operator|=(material_variant_feature& a, material_variant_feature b) {
        a = a | b;
        return a;
    }

    inline bool has_feature(material_variant_feature features, material_variant_feature feature) {
        return (features & feature) == feature;
    }

    struct material_variant_config {
        material_variant_feature features = material_variant_feature::none;
        std::string alpha_mode = "OPAQUE";
        
        shader_variant_key to_shader_key() const {
            shader_variant_key key;
            
            if (has_feature(features, material_variant_feature::normal_map)) {
                key.set_keyword("USE_NORMAL_MAP", "1");
            }
            if (has_feature(features, material_variant_feature::roughness_map)) {
                key.set_keyword("USE_ROUGHNESS_MAP", "1");
            }
            if (has_feature(features, material_variant_feature::metallic_map)) {
                key.set_keyword("USE_METALLIC_MAP", "1");
            }
            if (has_feature(features, material_variant_feature::occlusion_map)) {
                key.set_keyword("USE_OCCLUSION_MAP", "1");
            }
            if (has_feature(features, material_variant_feature::emissive_map)) {
                key.set_keyword("USE_EMISSIVE_MAP", "1");
            }
            if (has_feature(features, material_variant_feature::base_color_map)) {
                key.set_keyword("USE_BASE_COLOR_MAP", "1");
            }
            if (has_feature(features, material_variant_feature::alpha_test)) {
                key.set_keyword("USE_ALPHA_TEST", "1");
            }
            if (has_feature(features, material_variant_feature::double_sided)) {
                key.set_keyword("USE_DOUBLE_SIDED", "1");
            }
            
            key.set_keyword("ALPHA_MODE", alpha_mode);
            
            return key;
        }
        
        static material_variant_config from_material(const pbr_material& mat) {
            material_variant_config config;
            
            if (mat.has_texture(texture_slot::normal)) {
                config.features |= material_variant_feature::normal_map;
            }
            if (mat.has_texture(texture_slot::metallic_roughness)) {
                config.features |= material_variant_feature::roughness_map;
                config.features |= material_variant_feature::metallic_map;
            }
            if (mat.has_texture(texture_slot::occlusion)) {
                config.features |= material_variant_feature::occlusion_map;
            }
            if (mat.has_texture(texture_slot::emissive)) {
                config.features |= material_variant_feature::emissive_map;
            }
            if (mat.has_texture(texture_slot::base_color)) {
                config.features |= material_variant_feature::base_color_map;
            }
            if (mat.is_two_sided()) {
                config.features |= material_variant_feature::double_sided;
            }
            
            float alpha_cutoff = mat.get_alpha_cutoff();
            if (alpha_cutoff > 0.0f && alpha_cutoff < 1.0f) {
                config.features |= material_variant_feature::alpha_test;
                config.alpha_mode = "MASK";
            } else if (mat.get_base_color().a < 1.0f) {
                config.alpha_mode = "BLEND";
            }
            
            return config;
        }
    };

    class material_variant_manager {
    public:
        static material_variant_manager& get_instance() {
            static material_variant_manager instance;
            return instance;
        }
        
        void initialize(std::shared_ptr<device> dev, const std::string& shader_source = "") {
            device_ = dev;
            if (!shader_source.empty()) {
                default_shader_source_ = shader_source;
            }
            
            default_definition_ = create_default_definition();
            print(MES::_inf, "<Material_Variant_Manager> 初始化完成");
        }
        
        void shutdown() {
            variant_collections_.clear();
            device_.reset();
            print(MES::_inf, "<Material_Variant_Manager> 关闭");
        }
        
        std::shared_ptr<shader_variant_collection> get_or_create_collection(
            const std::string& material_name,
            const std::string& shader_source = "",
            const shader_variant_definition& definition = shader_variant_definition()) {
            
            std::string source = shader_source.empty() ? default_shader_source_ : shader_source;
            if (source.empty()) {
                print(MES::_err, "<Material_Variant_Manager> 着色器源码为空");
                return nullptr;
            }
            
            auto it = variant_collections_.find(material_name);
            if (it != variant_collections_.end()) {
                return it->second;
            }
            
            const shader_variant_definition& def = 
                (definition.keywords.empty()) ? default_definition_ : definition;
            
            auto compile_func = [this](const std::string& src, const std::vector<std::string>& defs) 
                -> std::unique_ptr<shader> {
                if (!device_) return nullptr;
                return compile_shader_with_defines(src, defs);
            };
            
            auto collection = std::make_shared<shader_variant_collection>(
                source, def, compile_func);
            
            variant_collections_[material_name] = collection;
            print(MES::_log, "<Material_Variant_Manager> 创建材质变体集合: " + material_name);
            
            return collection;
        }
        
        shader* get_shader_for_material(
            const std::string& material_name,
            const material_variant_config& config) {
            
            auto it = variant_collections_.find(material_name);
            if (it == variant_collections_.end()) {
                print(MES::_war, "<Material_Variant_Manager> 未找到材质变体集合: " + material_name);
                return nullptr;
            }
            
            shader_variant_key key = config.to_shader_key();
            return it->second->get_or_compile(key);
        }
        
        std::shared_ptr<shader_variant_collection> get_collection(const std::string& material_name) const {
            auto it = variant_collections_.find(material_name);
            return it != variant_collections_.end() ? it->second : nullptr;
        }
        
        shader* get_shader_for_material(
            const std::string& material_name,
            const pbr_material& mat) {
            
            material_variant_config config = material_variant_config::from_material(mat);
            return get_shader_for_material(material_name, config);
        }
        
        void remove_material_collection(const std::string& material_name) {
            variant_collections_.erase(material_name);
            print(MES::_log, "<Material_Variant_Manager> 移除材质变体集合: " + material_name);
        }
        
        void clear_all_collections() {
            variant_collections_.clear();
            print(MES::_log, "<Material_Variant_Manager> 清空所有材质变体集合");
        }
        
        size_t get_collection_count() const {
            return variant_collections_.size();
        }
        
        size_t get_total_cached_shader_count() const {
            size_t total = 0;
            for (const auto& [name, collection] : variant_collections_) {
                total += collection->get_cached_count();
            }
            return total;
        }
        
        void set_default_shader_source(const std::string& source) {
            default_shader_source_ = source;
        }
        
        const shader_variant_definition& get_default_definition() const {
            return default_definition_;
        }

    private:
        material_variant_manager() = default;
        ~material_variant_manager() = default;
        material_variant_manager(const material_variant_manager&) = delete;
        material_variant_manager& operator=(const material_variant_manager&) = delete;
        
        std::unique_ptr<shader> compile_shader_with_defines(
            const std::string& source,
            const std::vector<std::string>& defines) {
            
            if (!device_) {
                print(MES::_err, "<Material_Variant_Manager> 设备未初始化");
                return nullptr;
            }
            
            std::string modified_source = inject_defines(source, defines);
            
            try {
                return device_->create_shader(modified_source, "main");
            } catch (const std::exception& e) {
                print(MES::_err, "<Material_Variant_Manager> 着色器编译失败: " + std::string(e.what()));
                return nullptr;
            }
        }
        
        std::string inject_defines(const std::string& source,
                                   const std::vector<std::string>& defines) {
            if (defines.empty()) {
                return source;
            }
            
            std::string define_block;
            for (const auto& def : defines) {
                define_block += def + "\n";
            }
            
            size_t version_pos = source.find("#version");
            if (version_pos == std::string::npos) {
                return define_block + source;
            }
            
            size_t version_end = source.find('\n', version_pos);
            if (version_end == std::string::npos) {
                return source + "\n" + define_block;
            }
            
            std::string version_line = source.substr(version_pos, version_end - version_pos + 1);
            std::string rest_of_source = source.substr(version_end + 1);
            
            return version_line + "\n" + define_block + rest_of_source;
        }
        
        shader_variant_definition create_default_definition() {
            shader_variant_definition def;
            def.name = "Material_Default";
            
            def.add_bool_keyword("USE_BASE_COLOR_MAP", false, "基础颜色贴图")
                .add_bool_keyword("USE_NORMAL_MAP", false, "法线贴图")
                .add_bool_keyword("USE_ROUGHNESS_MAP", false, "粗糙度贴图")
                .add_bool_keyword("USE_METALLIC_MAP", false, "金属度贴图")
                .add_bool_keyword("USE_OCCLUSION_MAP", false, "遮挡贴图")
                .add_bool_keyword("USE_EMISSIVE_MAP", false, "自发光贴图")
                .add_bool_keyword("USE_ALPHA_TEST", false, "Alpha测试")
                .add_enum_keyword("ALPHA_MODE", {"OPAQUE", "MASK", "BLEND"}, "OPAQUE", "Alpha模式")
                .add_bool_keyword("USE_DOUBLE_SIDED", false, "双面渲染");
            
            return def;
        }
        
        std::shared_ptr<device> device_;
        std::string default_shader_source_;
        shader_variant_definition default_definition_;
        std::unordered_map<std::string, std::shared_ptr<shader_variant_collection>> variant_collections_;
    };

    class material_with_variants : public pbr_material {
    public:
        using ptr = std::shared_ptr<material_with_variants>;
        
        material_with_variants(const std::string& name = "unnamed")
            : pbr_material(name), current_variant_key_() {}
        
        ~material_with_variants() override = default;
        
        bool initialize_with_variants(std::shared_ptr<device> dev, 
                                      const std::string& shader_source = "") {
            if (!pbr_material::initialize()) {
                return false;
            }
            
            auto& manager = material_variant_manager::get_instance();
            if (!manager.get_or_create_collection(get_name(), shader_source)) {
                print(MES::_err, "<Material_With_Variants> 创建变体集合失败: " + get_name());
                return false;
            }
            
            update_current_variant();
            return true;
        }
        
        void update_current_variant() {
            material_variant_config config = material_variant_config::from_material(*this);
            current_variant_key_ = config.to_shader_key();
        }
        
        shader* get_current_shader() {
            auto& manager = material_variant_manager::get_instance();
            auto collection = manager.get_collection(get_name());
            if (!collection) {
                return nullptr;
            }
            return collection->get_or_compile(current_variant_key_);
        }
        
        void set_variant_feature(material_variant_feature feature, bool enabled) {
            if (enabled) {
                current_features_ |= feature;
            } else {
                current_features_ = static_cast<material_variant_feature>(
                    static_cast<uint32_t>(current_features_) & ~static_cast<uint32_t>(feature));
            }
            update_variant_key_from_features();
        }
        
        bool has_variant_feature(material_variant_feature feature) const {
            return has_feature(current_features_, feature);
        }
        
        const shader_variant_key& get_current_variant_key() const {
            return current_variant_key_;
        }
        
        void set_alpha_mode(const std::string& mode) {
            current_alpha_mode_ = mode;
            current_variant_key_.set_keyword("ALPHA_MODE", mode);
        }
        
        const std::string& get_alpha_mode() const {
            return current_alpha_mode_;
        }
        
        std::unique_ptr<material_base> clone(const std::string& new_name = "") const override {
            auto cloned = std::make_unique<material_with_variants>(new_name.empty() ? get_name() + "_clone" : new_name);
            
            cloned->set_base_color(get_base_color());
            cloned->set_metallic(get_metallic());
            cloned->set_roughness(get_roughness());
            cloned->set_emissive(get_emissive());
            cloned->set_alpha_cutoff(get_alpha_cutoff());
            cloned->set_normal_scale(get_normal_scale());
            cloned->set_occlusion_strength(get_occlusion_strength());
            cloned->set_emissive_strength(get_emissive_strength());
            cloned->set_two_sided(is_two_sided());
            cloned->current_features_ = current_features_;
            cloned->current_alpha_mode_ = current_alpha_mode_;
            cloned->current_variant_key_ = current_variant_key_;
            
            for (const auto& [slot, tex] : textures_) {
                cloned->textures_[slot] = tex;
            }
            for (const auto& [slot, path] : texture_paths_) {
                cloned->texture_paths_[slot] = path;
            }
            
            return cloned;
        }

    private:
        void update_variant_key_from_features() {
            current_variant_key_.clear();
            
            if (has_feature(current_features_, material_variant_feature::normal_map)) {
                current_variant_key_.set_keyword("USE_NORMAL_MAP", "1");
            }
            if (has_feature(current_features_, material_variant_feature::roughness_map)) {
                current_variant_key_.set_keyword("USE_ROUGHNESS_MAP", "1");
            }
            if (has_feature(current_features_, material_variant_feature::metallic_map)) {
                current_variant_key_.set_keyword("USE_METALLIC_MAP", "1");
            }
            if (has_feature(current_features_, material_variant_feature::occlusion_map)) {
                current_variant_key_.set_keyword("USE_OCCLUSION_MAP", "1");
            }
            if (has_feature(current_features_, material_variant_feature::emissive_map)) {
                current_variant_key_.set_keyword("USE_EMISSIVE_MAP", "1");
            }
            if (has_feature(current_features_, material_variant_feature::base_color_map)) {
                current_variant_key_.set_keyword("USE_BASE_COLOR_MAP", "1");
            }
            if (has_feature(current_features_, material_variant_feature::alpha_test)) {
                current_variant_key_.set_keyword("USE_ALPHA_TEST", "1");
            }
            if (has_feature(current_features_, material_variant_feature::double_sided)) {
                current_variant_key_.set_keyword("USE_DOUBLE_SIDED", "1");
            }
            
            current_variant_key_.set_keyword("ALPHA_MODE", current_alpha_mode_);
        }
        
        material_variant_feature current_features_ = material_variant_feature::none;
        std::string current_alpha_mode_ = "OPAQUE";
        shader_variant_key current_variant_key_;
    };

}
}
