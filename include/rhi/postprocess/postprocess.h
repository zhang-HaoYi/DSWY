#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// RHI 后处理系统聚合头文件
// 包含所有后处理效果、效果链管理和渲染目标工具

#include "post_effect.h"
#include "effect_chain.h"
#include "render_target.h"
#include "fullscreen_quad.h"
#include "tone_mapping.h"
#include "bloom.h"
#include "color_correction.h"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace postprocess {

    // 后处理系统初始化辅助函数
    // 创建默认的常用后处理效果链：色调映射 → 泛光 → 色彩校正
    inline std::unique_ptr<effect_chain> create_default_chain(uint32_t width, uint32_t height) {
        auto chain = std::make_unique<effect_chain>();
        if (!chain->initialize(width, height)) {
            print(MES::_err, "<PostProcess> 默认效果链初始化失败");
            return nullptr;
        }

        // 按推荐顺序添加效果：色调映射 → 泛光 → 色彩校正
        auto tone_mapping = std::make_shared<tone_mapping_effect>();
        tone_mapping->set_mode(tone_map_mode::aces_fitted);
        chain->add_effect(tone_mapping);

        auto bloom = std::make_shared<bloom_effect>();
        chain->add_effect(bloom);

        auto color_correction = std::make_shared<color_correction_effect>();
        chain->add_effect(color_correction);

        print(MES::_inf, "<PostProcess> 默认效果链创建成功");
        return chain;
    }

    // 获取后处理系统版本
    static constexpr int pp_version_major = 1;
    static constexpr int pp_version_minor = 0;
    static constexpr int pp_version_patch = 0;

} // namespace postprocess
} // namespace rhi
