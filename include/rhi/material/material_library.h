#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

#include "material_base.h"
#include "pbr_material.h"
#include "material_instance.h"
#include "../asset/material_data.h"
#include "../../message/print.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <algorithm>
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

    // 材质库条目信息
    struct material_entry {
        std::shared_ptr<pbr_material> material;         // 材质对象
        std::string category;               // 分类标签
        std::string description;            // 描述
        size_t reference_count = 0;         // 外部引用计数
        bool is_builtin = false;            // 是否内置材质
    };

    // 材质库
    class material_library {
    public:
        static material_library& instance() {
            static material_library lib;
            return lib;
        }

        // 注册PBR材质
        bool register_material(std::shared_ptr<pbr_material> material,
                                const std::string& category = "",
                                const std::string& description = "") {
            if (!material) {
                print(MES::_err, "<MaterialLibrary> 注册材质失败：材质为空");
                return false;
            }

            std::unique_lock lock(mutex_);

            const std::string& name = material->get_name();
            if (entries_.find(name) != entries_.end()) {
                print(MES::_war, "<MaterialLibrary> 材质已存在，将替换: " + name);
            }

            material_entry entry;
            entry.material = material;
            entry.category = category;
            entry.description = description;
            entry.reference_count = 0;
            entry.is_builtin = false;
            entries_[name] = entry;

            print(MES::_inf, "<MaterialLibrary> 注册材质: " + name +
                  " [" + material->get_type_name() + "]");
            return true;
        }

        // 注册内置材质
        bool register_builtin(std::shared_ptr<pbr_material> material,
                               const std::string& category = "builtin",
                               const std::string& description = "") {
            if (!material) {
                print(MES::_err, "<MaterialLibrary> 注册内置材质失败：材质为空");
                return false;
            }

            std::unique_lock lock(mutex_);

            const std::string& name = material->get_name();
            material_entry entry;
            entry.material = material;
            entry.category = category;
            entry.description = description;
            entry.reference_count = 0;
            entry.is_builtin = true;
            entries_[name] = entry;

            print(MES::_inf, "<MaterialLibrary> 注册内置材质: " + name +
                  " [" + material->get_type_name() + "]");
            return true;
        }

        // 获取材质（返回PBR类型）
        std::shared_ptr<pbr_material> get_material(const std::string& name) {
            std::shared_lock lock(mutex_);
            auto it = entries_.find(name);
            return it != entries_.end() ? it->second.material : nullptr;
        }

        // 获取材质条目
        const material_entry* get_entry(const std::string& name) const {
            std::shared_lock lock(mutex_);
            auto it = entries_.find(name);
            return it != entries_.end() ? &it->second : nullptr;
        }

        // 检查材质是否存在
        bool has_material(const std::string& name) const {
            std::shared_lock lock(mutex_);
            return entries_.find(name) != entries_.end();
        }

        // 按名称查找
        std::vector<std::string> find_materials(const std::string& pattern) const {
            std::shared_lock lock(mutex_);
            std::vector<std::string> result;
            for (const auto& [name, _] : entries_) {
                if (name.find(pattern) != std::string::npos) {
                    result.push_back(name);
                }
            }
            return result;
        }

        // 按分类查找
        std::vector<std::string> get_materials_by_category(const std::string& category) const {
            std::shared_lock lock(mutex_);
            std::vector<std::string> result;
            for (const auto& [name, entry] : entries_) {
                if (entry.category == category) {
                    result.push_back(name);
                }
            }
            return result;
        }

        // 获取所有材质名称
        std::vector<std::string> get_all_names() const {
            std::shared_lock lock(mutex_);
            std::vector<std::string> names;
            for (const auto& [name, _] : entries_) {
                names.push_back(name);
            }
            return names;
        }

        // 获取所有分类
        std::vector<std::string> get_all_categories() const {
            std::shared_lock lock(mutex_);
            std::unordered_map<std::string, bool> cat_set;
            for (const auto& [_, entry] : entries_) {
                if (!entry.category.empty()) {
                    cat_set[entry.category] = true;
                }
            }
            std::vector<std::string> categories;
            for (const auto& [cat, _] : cat_set) {
                categories.push_back(cat);
            }
            return categories;
        }

        // 增加引用计数
        void add_ref(const std::string& name) {
            std::unique_lock lock(mutex_);
            auto it = entries_.find(name);
            if (it != entries_.end()) {
                it->second.reference_count++;
            }
        }

        // 减少引用计数
        void release_ref(const std::string& name) {
            std::unique_lock lock(mutex_);
            auto it = entries_.find(name);
            if (it != entries_.end() && it->second.reference_count > 0) {
                it->second.reference_count--;
            }
        }

        // 创建材质实例
        std::shared_ptr<material_instance> create_instance(const std::string& source_name,
                                                const std::string& instance_name = "") {
            auto source = get_material(source_name);
            if (!source) {
                print(MES::_err, "<MaterialLibrary> 创建实例失败，源材质不存在: " +
                      source_name);
                return nullptr;
            }

            add_ref(source_name);

            std::string inst_name = instance_name.empty() ?
                source_name + "_instance_" + std::to_string(instance_counter_++) :
                instance_name;

            return std::make_shared<material_instance>(source, inst_name);
        }

        // 移除材质
        bool remove_material(const std::string& name) {
            std::unique_lock lock(mutex_);
            auto it = entries_.find(name);
            if (it == entries_.end()) return false;
            if (it->second.is_builtin) {
                print(MES::_war, "<MaterialLibrary> 不能移除内置材质: " + name);
                return false;
            }
            if (it->second.reference_count > 0) {
                print(MES::_war, "<MaterialLibrary> 材质仍有引用，不能移除: " + name +
                      " (引用数: " + std::to_string(it->second.reference_count) + ")");
                return false;
            }

            it->second.material.get()->shutdown();
            entries_.erase(it);
            print(MES::_inf, "<MaterialLibrary> 移除材质: " + name);
            return true;
        }

        void initialize_all() {
            std::unique_lock lock(mutex_);
            for (auto& [_, entry] : entries_) {
                auto* mat = entry.material.get();
                if (!mat->is_initialized()) {
                    mat->initialize();
                }
            }
        }

        // 关闭所有材质
        void shutdown_all() {
            std::unique_lock lock(mutex_);
            for (auto& [_, entry] : entries_) {
                auto* mat = entry.material.get();
                if (mat->is_initialized()) {
                    mat->shutdown();
                }
            }
            entries_.clear();
            instance_counter_ = 0;
        }

        // 获取统计信息
        struct library_stats {
            size_t total_count;
            size_t builtin_count;
            size_t category_count;
        };

        library_stats get_stats() const {
            std::shared_lock lock(mutex_);
            library_stats stats{};
            stats.total_count = entries_.size();

            std::unordered_map<std::string, bool> cats;
            for (const auto& [_, entry] : entries_) {
                if (entry.is_builtin) stats.builtin_count++;
                if (!entry.category.empty()) cats[entry.category] = true;
            }
            stats.category_count = cats.size();

            return stats;
        }

        // 清空所有材质
        void clear_all() {
            std::unique_lock lock(mutex_);
            shutdown_all_internal();
        }

        // 加载预设材质集合
        void load_preset_materials() {
            auto default_mat = pbr_material::create_default();
            default_mat->set_name("默认灰色");
            register_builtin(default_mat, "builtin", "默认灰色材质");

            auto silver = pbr_material::create_metal(glm::vec3(0.95f, 0.95f, 0.95f));
            silver->set_name("银色金属");
            register_builtin(silver, "builtin", "银色金属材质");

            auto gold = pbr_material::create_metal(glm::vec3(0.87f, 0.69f, 0.23f));
            gold->set_name("金色金属");
            register_builtin(gold, "builtin", "金色金属材质");

            auto copper = pbr_material::create_metal(glm::vec3(0.72f, 0.45f, 0.20f));
            copper->set_name("铜色金属");
            register_builtin(copper, "builtin", "铜色金属材质");

            auto iron = pbr_material::create_metal(glm::vec3(0.56f, 0.56f, 0.56f));
            iron->set_name("铁色金属");
            register_builtin(iron, "builtin", "铁色金属材质");

            auto red_plastic = pbr_material::create_dielectric(glm::vec3(1.0f, 0.0f, 0.0f));
            red_plastic->set_name("红色塑料");
            register_builtin(red_plastic, "builtin", "红色塑料材质");

            auto green_plastic = pbr_material::create_dielectric(glm::vec3(0.0f, 1.0f, 0.0f));
            green_plastic->set_name("绿色塑料");
            register_builtin(green_plastic, "builtin", "绿色塑料材质");

            auto blue_plastic = pbr_material::create_dielectric(glm::vec3(0.0f, 0.0f, 1.0f));
            blue_plastic->set_name("蓝色塑料");
            register_builtin(blue_plastic, "builtin", "蓝色塑料材质");

            auto white_plastic = pbr_material::create_dielectric(glm::vec3(0.9f, 0.9f, 0.9f));
            white_plastic->set_name("白色塑料");
            register_builtin(white_plastic, "builtin", "白色塑料材质");

            auto black_plastic = pbr_material::create_dielectric(glm::vec3(0.1f, 0.1f, 0.1f));
            black_plastic->set_name("黑色塑料");
            register_builtin(black_plastic, "builtin", "黑色塑料材质");

            auto warm_emissive = pbr_material::create_emissive(glm::vec3(1.0f, 0.9f, 0.8f), 2.0f);
            warm_emissive->set_name("暖色自发光");
            register_builtin(warm_emissive, "builtin", "暖色自发光材质");

            auto cool_emissive = pbr_material::create_emissive(glm::vec3(0.8f, 0.9f, 1.0f), 2.0f);
            cool_emissive->set_name("冷色自发光");
            register_builtin(cool_emissive, "builtin", "冷色自发光材质");

            auto red_emissive = pbr_material::create_emissive(glm::vec3(1.0f, 0.2f, 0.2f), 3.0f);
            red_emissive->set_name("红色自发光");
            register_builtin(red_emissive, "builtin", "红色自发光材质");

            auto transparent = pbr_material::create_transparent(glm::vec3(1.0f, 1.0f, 1.0f), 0.5f);
            transparent->set_name("半透明白色");
            register_builtin(transparent, "builtin", "半透明白色材质");

            print(MES::_inf, "<MaterialLibrary> 预设材质加载完成");
        }

    private:
        material_library() = default;
        ~material_library() { shutdown_all_internal(); }

        material_library(const material_library&) = delete;
        material_library& operator=(const material_library&) = delete;

        void shutdown_all_internal() {
            for (auto& [_, entry] : entries_) {
                auto* mat = entry.material.get();
                if (mat->is_initialized()) {
                    mat->shutdown();
                }
            }
            entries_.clear();
        }

        mutable std::shared_mutex mutex_;
        std::unordered_map<std::string, material_entry> entries_;
        std::atomic<size_t> instance_counter_{0};
    };

} // namespace material
} // namespace rhi
