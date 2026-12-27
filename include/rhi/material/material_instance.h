#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "material_base.h"
#include "pbr_material.h"
#include "../../message/print.hpp"
#include <string>
#include <unordered_map>
#include <any>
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
namespace material {

    // 材质实例覆盖源类型
    enum class override_source {
        value,          // 直接数值覆盖
        texture,        // 纹理引用覆盖
        param_def       // 参数定义覆盖
    };

    // 单个参数覆盖记录
    struct param_override {
        std::string param_name;         // 参数名
        std::any value;                 // 覆盖值
        override_source source;         // 覆盖类型
        bool active = true;             // 是否激活

        param_override() : source(override_source::value), active(true) {}
    };

    // 材质实例
    // 基于源材质创建，允许逐参数覆盖，实现材质变体
    // 不会修改源材质，所有覆盖只在实例内生效
    class material_instance : public material_base {
    public:

        // 从PBR材质创建实例
        explicit material_instance(std::shared_ptr<pbr_material> source_material,
                                    const std::string& instance_name = "")
            : material_base(instance_name.empty() ?
                  source_material->get_name() + "_instance" : instance_name)
            , source_material_(source_material) {
            if (!source_material_) {
                print(MES::_err, "<MaterialInstance> 源材质为空");
            }
        }

        std::string get_type_name() const override {
            return "material_instance";
        }

        // 获取源材质（返回PBR类型）
        std::shared_ptr<pbr_material> get_source_material() const {
            return source_material_;
        }

        // 设置源材质（更换源材质会清除所有覆盖）
        void set_source_material(std::shared_ptr<pbr_material> source) {
            source_material_ = source;
            overrides_.clear();
            texture_overrides_.clear();
        }

        // 覆盖参数值
        template<typename T>
        void set_param_override(const std::string& param_name, const T& value) {
            param_override ov;
            ov.param_name = param_name;
            ov.value = value;
            ov.source = override_source::value;
            overrides_[param_name] = ov;
        }

        // 覆盖纹理
        void set_texture_override(const std::string& param_name,
                                   std::shared_ptr<texture> tex) {
            texture_overrides_[param_name] = tex;
        }

        // 按槽位覆盖纹理
        void set_texture_slot_override(texture_slot slot,
                                        std::shared_ptr<texture> tex) {
            slot_overrides_[slot] = tex;
        }

        // 移除参数覆盖
        void remove_override(const std::string& param_name) {
            overrides_.erase(param_name);
        }

        // 移除纹理覆盖
        void remove_texture_override(const std::string& param_name) {
            texture_overrides_.erase(param_name);
        }

        // 清除所有覆盖
        void clear_overrides() {
            overrides_.clear();
            texture_overrides_.clear();
            slot_overrides_.clear();
        }

        // 检查参数是否被覆盖
        bool is_overridden(const std::string& param_name) const {
            return overrides_.find(param_name) != overrides_.end();
        }

        // 获取覆盖数量
        size_t get_override_count() const {
            return overrides_.size() + texture_overrides_.size() + slot_overrides_.size();
        }

        // 获取所有覆盖的参数名
        std::vector<std::string> get_override_names() const {
            std::vector<std::string> names;
            for (const auto& [name, _] : overrides_) {
                names.push_back(name);
            }
            return names;
        }

        // 获取被覆盖的参数定义
        const param_override* get_override_def(const std::string& param_name) const {
            auto it = overrides_.find(param_name);
            return it != overrides_.end() ? &it->second : nullptr;
        }

        // 获取最终参数值（实例覆盖 > 源材质值）
        template<typename T>
        T get_param(const std::string& name, const T& default_val = T{}) const {
            // 优先返回覆盖值
            auto it = overrides_.find(name);
            if (it != overrides_.end() && it->second.active) {
                try {
                    return std::any_cast<T>(it->second.value);
                } catch (const std::bad_any_cast&) {
                    // 类型不匹配，回退到源材质
                }
            }

            // 回退到源材质
            if (source_material_) {
                return source_material_->get_param<T>(name, default_val);
            }

            return default_val;
        }

        // 设置参数值（写到源材质）
        // 注意：如果要覆盖，请使用 set_param_override
        template<typename T>
        void set_param(const std::string& name, const T& value) {
            if (source_material_) {
                source_material_->set_param(name, value);
            }
        }

        // 获取最终纹理（实例覆盖 > 源材质值）
        std::shared_ptr<texture> get_texture(texture_slot slot) const {
            // 优先返回槽位覆盖
            auto slot_it = slot_overrides_.find(slot);
            if (slot_it != slot_overrides_.end()) {
                return slot_it->second;
            }

            // 回退到源材质
            if (source_material_) {
                return source_material_->get_texture(slot);
            }

            return nullptr;
        }

        // 按名称获取最终纹理（检查名称覆盖）
        std::shared_ptr<texture> get_texture_by_name(const std::string& param_name) const {
            // 优先返回名称覆盖
            auto name_it = texture_overrides_.find(param_name);
            if (name_it != texture_overrides_.end()) {
                return name_it->second;
            }
            return nullptr;
        }

        // 激活/停用某个覆盖
        void set_override_active(const std::string& param_name, bool active) {
            auto it = overrides_.find(param_name);
            if (it != overrides_.end()) {
                it->second.active = active;
            }
        }

        // 批量激活/停用所有覆盖
        void set_all_overrides_active(bool active) {
            for (auto& [_, ov] : overrides_) {
                ov.active = active;
            }
        }

        // 初始化（委托给源材质）
        bool initialize() override {
            if (initialized_) return true;
            if (!source_material_) {
                print(MES::_err, "<MaterialInstance::initialize> 源材质为空");
                return false;
            }
            if (!source_material_->is_initialized()) {
                source_material_->initialize();
            }
            initialized_ = true;
            return true;
        }

        // 关闭（不会关闭源材质）
        void shutdown() override {
            overrides_.clear();
            texture_overrides_.clear();
            slot_overrides_.clear();
            initialized_ = false;
        }

        // 克隆（返回unique_ptr<material_base>，与基类虚函数签名一致）
        std::unique_ptr<material_base> clone(const std::string& new_name = "") const override {
            auto cloned = std::make_unique<material_instance>(
                source_material_,
                new_name.empty() ? name_ + "_clone" : new_name
            );
            cloned->overrides_ = overrides_;
            cloned->texture_overrides_ = texture_overrides_;
            cloned->slot_overrides_ = slot_overrides_;
            return cloned;
        }

        // 比较
        bool equals(const material_base& other) const override {
            if (get_type_name() != other.get_type_name()) return false;
            const auto& inst_other = static_cast<const material_instance&>(other);
            return source_material_ == inst_other.source_material_ &&
                   get_override_count() == inst_other.get_override_count();
        }

    private:
        std::shared_ptr<pbr_material> source_material_;            // 源材质引用
        std::unordered_map<std::string, param_override> overrides_;        // 参数覆盖
        std::unordered_map<std::string, std::shared_ptr<texture>> texture_overrides_;  // 按名称纹理覆盖
        std::unordered_map<texture_slot, std::shared_ptr<texture>> slot_overrides_;   // 按槽位纹理覆盖
    };

} // namespace material
} // namespace rhi
