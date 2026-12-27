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

// 材质系统聚合头文件
// 包含所有材质相关的定义和实现

#include "material_base.h"
#include "pbr_material.h"
#include "material_instance.h"
#include "material_library.h"
#include "material_variant.h"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace material {

    // 从 asset::material_data 列表创建材质集合
    inline std::vector<pbr_material::ptr> create_materials_from_data(
        const std::vector<asset::material_data>& data_list) {

        std::vector<pbr_material::ptr> materials;
        for (const auto& data : data_list) {
            materials.push_back(pbr_material::from_data(data));
        }
        return materials;
    }

    // 从 asset::material_data 列表创建材质并注册到库
    inline void register_materials_from_data(
        material_library& library,
        const std::vector<asset::material_data>& data_list,
        const std::string& category = "") {

        for (const auto& data : data_list) {
            auto mat = pbr_material::from_data(data);
            library.register_material(std::move(mat), category);
        }
    }

    // 创建默认材质链的辅助函数
    inline std::vector<pbr_material::ptr> create_default_material_set() {
        std::vector<pbr_material::ptr> set;
        set.push_back(pbr_material::create_default());
        set.push_back(pbr_material::create_metal(glm::vec3(0.95f), 0.3f));
        set.push_back(pbr_material::create_dielectric(glm::vec3(0.8f, 0.2f, 0.2f), 0.5f));
        set.push_back(pbr_material::create_emissive(glm::vec3(1.0f, 0.8f, 0.4f), 2.0f));
        return set;
    }

} // namespace material
} // namespace rhi
