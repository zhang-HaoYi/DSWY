#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "types.h"
#include "resources.h"
#include "shader_reflection.h"
#include "../message/print.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <bitset>
#include <functional>
#include <optional>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    constexpr size_t MAX_SHADER_KEYWORDS = 64;

    enum class keyword_type {
        bool_keyword,
        enum_keyword,
        range_keyword
    };

    struct shader_keyword {
        std::string name;
        keyword_type type = keyword_type::bool_keyword;
        std::vector<std::string> options;
        std::string default_value;
        std::string description;
        
        static shader_keyword make_bool(const std::string& name, bool default_val = false, const std::string& desc = "") {
            shader_keyword kw;
            kw.name = name;
            kw.type = keyword_type::bool_keyword;
            kw.default_value = default_val ? "1" : "0";
            kw.description = desc;
            return kw;
        }
        
        static shader_keyword make_enum(const std::string& name, 
                                        const std::vector<std::string>& options,
                                        const std::string& default_val = "",
                                        const std::string& desc = "") {
            shader_keyword kw;
            kw.name = name;
            kw.type = keyword_type::enum_keyword;
            kw.options = options;
            kw.default_value = default_val.empty() && !options.empty() ? options[0] : default_val;
            kw.description = desc;
            return kw;
        }
        
        static shader_keyword make_range(const std::string& name,
                                         int min_val, int max_val,
                                         int default_val = 0,
                                         const std::string& desc = "") {
            shader_keyword kw;
            kw.name = name;
            kw.type = keyword_type::range_keyword;
            kw.default_value = std::to_string(default_val);
            kw.description = desc;
            for (int i = min_val; i <= max_val; ++i) {
                kw.options.push_back(std::to_string(i));
            }
            return kw;
        }
    };

    class shader_variant_key {
    public:
        shader_variant_key() = default;
        
        void set_keyword(const std::string& name, const std::string& value) {
            keywords_[name] = value;
        }
        
        std::string get_keyword(const std::string& name, const std::string& default_val = "") const {
            auto it = keywords_.find(name);
            return it != keywords_.end() ? it->second : default_val;
        }
        
        bool has_keyword(const std::string& name) const {
            return keywords_.find(name) != keywords_.end();
        }
        
        void remove_keyword(const std::string& name) {
            keywords_.erase(name);
        }
        
        void clear() {
            keywords_.clear();
        }
        
        size_t hash() const {
            size_t h = 0;
            for (const auto& [name, value] : keywords_) {
                h ^= std::hash<std::string>{}(name) ^ (std::hash<std::string>{}(value) << 1);
            }
            return h;
        }
        
        bool operator==(const shader_variant_key& other) const {
            return keywords_ == other.keywords_;
        }
        
        bool operator!=(const shader_variant_key& other) const {
            return !(*this == other);
        }
        
        const std::unordered_map<std::string, std::string>& get_keywords() const {
            return keywords_;
        }
        
        std::string to_define_string() const {
            std::string result;
            for (const auto& [name, value] : keywords_) {
                if (!result.empty()) result += "\n";
                result += "#define " + name + " " + value + "\n";
            }
            return result;
        }
        
        std::vector<std::string> to_define_lines() const {
            std::vector<std::string> lines;
            for (const auto& [name, value] : keywords_) {
                lines.push_back("#define " + name + " " + value);
            }
            return lines;
        }

    private:
        std::unordered_map<std::string, std::string> keywords_;
    };

    struct shader_variant_definition {
        std::string name;
        std::vector<shader_keyword> keywords;
        
        shader_variant_definition& add_bool_keyword(const std::string& keyword_name, bool default_val = false, const std::string& desc = "") {
            keywords.push_back(shader_keyword::make_bool(keyword_name, default_val, desc));
            return *this;
        }
        
        shader_variant_definition& add_enum_keyword(const std::string& keyword_name,
                                                     const std::vector<std::string>& options,
                                                     const std::string& default_val = "",
                                                     const std::string& desc = "") {
            keywords.push_back(shader_keyword::make_enum(keyword_name, options, default_val, desc));
            return *this;
        }
        
        shader_variant_definition& add_range_keyword(const std::string& keyword_name,
                                                      int min_val, int max_val,
                                                      int default_val = 0,
                                                      const std::string& desc = "") {
            keywords.push_back(shader_keyword::make_range(keyword_name, min_val, max_val, default_val, desc));
            return *this;
        }
        
        shader_variant_key get_default_key() const {
            shader_variant_key key;
            for (const auto& kw : keywords) {
                key.set_keyword(kw.name, kw.default_value);
            }
            return key;
        }
        
        bool validate_key(const shader_variant_key& key) const {
            for (const auto& kw : keywords) {
                if (!key.has_keyword(kw.name)) {
                    print(MES::_war, "<Shader_Variant> 缺少关键字: " + kw.name);
                    return false;
                }
                
                const std::string& value = key.get_keyword(kw.name);
                
                switch (kw.type) {
                    case keyword_type::bool_keyword:
                        if (value != "0" && value != "1") {
                            print(MES::_war, "<Shader_Variant> 布尔关键字值无效: " + kw.name + "=" + value);
                            return false;
                        }
                        break;
                        
                    case keyword_type::enum_keyword:
                    case keyword_type::range_keyword:
                        if (std::find(kw.options.begin(), kw.options.end(), value) == kw.options.end()) {
                            print(MES::_war, "<Shader_Variant> 枚举/范围关键字值无效: " + kw.name + "=" + value);
                            return false;
                        }
                        break;
                }
            }
            return true;
        }
        
        shader_variant_key sanitize_key(const shader_variant_key& key) const {
            shader_variant_key result = key;
            for (const auto& kw : keywords) {
                if (!result.has_keyword(kw.name)) {
                    result.set_keyword(kw.name, kw.default_value);
                } else {
                    const std::string& value = result.get_keyword(kw.name);
                    if (kw.type == keyword_type::bool_keyword) {
                        if (value != "0" && value != "1") {
                            result.set_keyword(kw.name, kw.default_value);
                        }
                    } else {
                        if (std::find(kw.options.begin(), kw.options.end(), value) == kw.options.end()) {
                            result.set_keyword(kw.name, kw.default_value);
                        }
                    }
                }
            }
            return result;
        }
        
        size_t get_total_variant_count() const {
            size_t count = 1;
            for (const auto& kw : keywords) {
                switch (kw.type) {
                    case keyword_type::bool_keyword:
                        count *= 2;
                        break;
                    case keyword_type::enum_keyword:
                    case keyword_type::range_keyword:
                        count *= kw.options.size();
                        break;
                }
            }
            return count;
        }
    };

    struct shader_variant_compile_result {
        bool success = false;
        std::string error_message;
        std::unique_ptr<shader> compiled_shader;
        shader_variant_key key;
        shader_reflection_data reflection;
    };

    using shader_compile_callback = std::function<std::unique_ptr<shader>(const std::string&, const std::vector<std::string>&)>;

    class shader_variant_collection {
    public:
        shader_variant_collection(const std::string& base_source,
                                  const shader_variant_definition& definition,
                                  shader_compile_callback compile_func)
            : base_source_(base_source)
            , definition_(definition)
            , compile_func_(std::move(compile_func)) {
            print(MES::_inf, "<Shader_Variant_Collection> 创建变体集合: " + definition.name);
        }
        
        ~shader_variant_collection() {
            print(MES::_inf, "<Shader_Variant_Collection> 销毁变体集合");
        }
        
        shader* get_or_compile(const shader_variant_key& key) {
            auto sanitized = definition_.sanitize_key(key);
            size_t hash = sanitized.hash();
            
            auto it = variants_.find(hash);
            if (it != variants_.end()) {
                return it->second.get();
            }
            
            return compile_variant(sanitized);
        }
        
        shader* get_variant(const shader_variant_key& key) const {
            auto sanitized = definition_.sanitize_key(key);
            size_t hash = sanitized.hash();
            
            auto it = variants_.find(hash);
            return it != variants_.end() ? it->second.get() : nullptr;
        }
        
        bool has_variant(const shader_variant_key& key) const {
            auto sanitized = definition_.sanitize_key(key);
            size_t hash = sanitized.hash();
            return variants_.find(hash) != variants_.end();
        }
        
        shader* get_default() {
            return get_or_compile(definition_.get_default_key());
        }
        
        void preload_all_variants() {
            preload_variants(MAX_PRELOAD_VARIANTS);
        }
        
        void preload_variants(size_t max_count = MAX_PRELOAD_VARIANTS) {
            size_t total = definition_.get_total_variant_count();
            if (total > max_count) {
                print(MES::_war, "<Shader_Variant_Collection> 变体数量(" + std::to_string(total) + 
                      ")超过预加载限制(" + std::to_string(max_count) + ")");
                return;
            }
            
            std::vector<shader_keyword> enum_keywords;
            for (const auto& kw : definition_.keywords) {
                if (kw.type != keyword_type::bool_keyword) {
                    enum_keywords.push_back(kw);
                }
            }
            
            preload_recursive(shader_variant_key(), enum_keywords, 0);
        }
        
        void clear_cache() {
            variants_.clear();
            print(MES::_log, "<Shader_Variant_Collection> 清空变体缓存");
        }
        
        size_t get_cached_count() const {
            return variants_.size();
        }
        
        size_t get_total_count() const {
            return definition_.get_total_variant_count();
        }
        
        const shader_variant_definition& get_definition() const {
            return definition_;
        }
        
        const std::string& get_base_source() const {
            return base_source_;
        }
        
        std::vector<shader_variant_key> get_all_cached_keys() const {
            std::vector<shader_variant_key> keys;
            for (const auto& [hash, shader] : variants_) {
                for (const auto& [h, k] : key_lookup_) {
                    if (h == hash) {
                        keys.push_back(k);
                        break;
                    }
                }
            }
            return keys;
        }

    private:
        static constexpr size_t MAX_PRELOAD_VARIANTS = 256;
        
        shader* compile_variant(const shader_variant_key& key) {
            if (!compile_func_) {
                print(MES::_err, "<Shader_Variant_Collection> 未设置编译回调");
                return nullptr;
            }
            
            std::vector<std::string> defines = key.to_define_lines();
            
            print(MES::_log, "<Shader_Variant_Collection> 编译变体: " + key.to_define_string());
            
            auto compiled = compile_func_(base_source_, defines);
            if (!compiled) {
                print(MES::_err, "<Shader_Variant_Collection> 编译失败");
                return nullptr;
            }
            
            size_t hash = key.hash();
            variants_[hash] = std::move(compiled);
            key_lookup_[hash] = key;
            
            return variants_[hash].get();
        }
        
        void preload_recursive(shader_variant_key current, 
                               const std::vector<shader_keyword>& enum_keywords,
                               size_t index) {
            if (index >= enum_keywords.size()) {
                for (const auto& kw : definition_.keywords) {
                    if (kw.type == keyword_type::bool_keyword) {
                        current.set_keyword(kw.name, "0");
                    }
                }
                get_or_compile(current);
                
                for (const auto& kw : definition_.keywords) {
                    if (kw.type == keyword_type::bool_keyword) {
                        current.set_keyword(kw.name, "1");
                    }
                }
                get_or_compile(current);
                return;
            }
            
            const auto& kw = enum_keywords[index];
            for (const auto& option : kw.options) {
                current.set_keyword(kw.name, option);
                preload_recursive(current, enum_keywords, index + 1);
            }
        }
        
        std::string base_source_;
        shader_variant_definition definition_;
        shader_compile_callback compile_func_;
        std::unordered_map<size_t, std::unique_ptr<shader>> variants_;
        std::unordered_map<size_t, shader_variant_key> key_lookup_;
    };

    class shader_variant_manager {
    public:
        static shader_variant_manager& get_instance() {
            static shader_variant_manager instance;
            return instance;
        }
        
        std::shared_ptr<shader_variant_collection> create_collection(
            const std::string& name,
            const std::string& base_source,
            const shader_variant_definition& definition,
            shader_compile_callback compile_func) {
            
            auto collection = std::make_shared<shader_variant_collection>(
                base_source, definition, std::move(compile_func));
            
            collections_[name] = collection;
            print(MES::_inf, "<Shader_Variant_Manager> 注册变体集合: " + name);
            
            return collection;
        }
        
        std::shared_ptr<shader_variant_collection> get_collection(const std::string& name) const {
            auto it = collections_.find(name);
            return it != collections_.end() ? it->second : nullptr;
        }
        
        bool has_collection(const std::string& name) const {
            return collections_.find(name) != collections_.end();
        }
        
        void remove_collection(const std::string& name) {
            collections_.erase(name);
            print(MES::_log, "<Shader_Variant_Manager> 移除变体集合: " + name);
        }
        
        void clear_all() {
            collections_.clear();
            print(MES::_log, "<Shader_Variant_Manager> 清空所有变体集合");
        }
        
        size_t get_collection_count() const {
            return collections_.size();
        }
        
        std::vector<std::string> get_collection_names() const {
            std::vector<std::string> names;
            for (const auto& [name, _] : collections_) {
                names.push_back(name);
            }
            return names;
        }

    private:
        shader_variant_manager() = default;
        ~shader_variant_manager() = default;
        shader_variant_manager(const shader_variant_manager&) = delete;
        shader_variant_manager& operator=(const shader_variant_manager&) = delete;
        
        std::unordered_map<std::string, std::shared_ptr<shader_variant_collection>> collections_;
    };

    namespace shader_variants {

        inline shader_variant_definition create_pbr_definition() {
            shader_variant_definition def;
            def.name = "PBR_Variants";
            
            def.add_bool_keyword("USE_NORMAL_MAP", false, "启用法线贴图")
                .add_bool_keyword("USE_ROUGHNESS_MAP", false, "启用粗糙度贴图")
                .add_bool_keyword("USE_METALLIC_MAP", false, "启用金属度贴图")
                .add_bool_keyword("USE_OCCLUSION_MAP", false, "启用遮挡贴图")
                .add_bool_keyword("USE_EMISSIVE_MAP", false, "启用自发光贴图")
                .add_bool_keyword("USE_ALPHA_TEST", false, "启用Alpha测试")
                .add_enum_keyword("ALPHA_MODE", {"OPAQUE", "MASK", "BLEND"}, "OPAQUE", "Alpha混合模式")
                .add_bool_keyword("USE_DOUBLE_SIDED", false, "双面渲染");
            
            return def;
        }
        
        inline shader_variant_definition create_terrain_definition() {
            shader_variant_definition def;
            def.name = "Terrain_Variants";
            
            def.add_range_keyword("LAYER_COUNT", 1, 8, 4, "地形层数")
                .add_bool_keyword("USE_HEIGHT_BLEND", true, "启用高度混合")
                .add_bool_keyword("USE_NORMAL_MAP", true, "启用法线贴图")
                .add_bool_keyword("USE_SPLAT_MAP", true, "启用Splat贴图");
            
            return def;
        }
        
        inline shader_variant_definition create_particle_definition() {
            shader_variant_definition def;
            def.name = "Particle_Variants";
            
            def.add_enum_keyword("BLEND_MODE", {"ADDITIVE", "ALPHA", "MULTIPLY"}, "ALPHA", "混合模式")
                .add_bool_keyword("USE_SOFT_PARTICLES", true, "启用软粒子")
                .add_bool_keyword("USE_COLOR_OVER_LIFE", true, "启用生命周期颜色变化")
                .add_bool_keyword("USE_SIZE_OVER_LIFE", true, "启用生命周期大小变化")
                .add_bool_keyword("USE_VELOCITY", true, "启用速度");
            
            return def;
        }
        
        inline shader_variant_definition create_fog_definition() {
            shader_variant_definition def;
            def.name = "Fog_Variants";
            
            def.add_enum_keyword("FOG_TYPE", {"LINEAR", "EXPONENTIAL", "EXPONENTIAL_SQUARED"}, "LINEAR", "雾类型")
                .add_bool_keyword("USE_HEIGHT_FOG", false, "启用高度雾")
                .add_bool_keyword("USE_VOLUMETRIC", false, "启用体积雾");
            
            return def;
        }
        
        inline shader_variant_definition create_shadow_definition() {
            shader_variant_definition def;
            def.name = "Shadow_Variants";
            
            def.add_enum_keyword("SHADOW_QUALITY", {"LOW", "MEDIUM", "HIGH", "ULTRA"}, "MEDIUM", "阴影质量")
                .add_range_keyword("CASCADE_COUNT", 1, 4, 4, "级联阴影数量")
                .add_bool_keyword("USE_PCF", true, "启用PCF过滤")
                .add_bool_keyword("USE_VSM", false, "启用VSM阴影");
            
            return def;
        }

    }

}

namespace std {
    template<>
    struct hash<rhi::shader_variant_key> {
        size_t operator()(const rhi::shader_variant_key& key) const {
            return key.hash();
        }
    };
}
