#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#ifdef _WIN32

#include "dx12_context.h"
#include "dx12_device.h"
#include "dx12_resources.h"
#include "dx12_shader.h"
#include "dx12_pipeline.h"
#include "dx12_command.h"
#include "dx12_utils.h"
#include "../backend_registry.h"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace directx12 {

    static constexpr int dx12_backend_version_major = 1;
    static constexpr int dx12_backend_version_minor = 0;
    static constexpr int dx12_backend_version_patch = 0;

    struct dx12_features {
        bool compute_shader = true;
        bool tessellation = true;
        bool geometry_shader = true;
        bool raytracing = false;
        bool mesh_shader = false;
        bool variable_rate_shading = false;
        bool sampler_feedback = false;
        bool conservative_rasterization = true;
        bool tiled_resources = true;
        bool root_signature_version_1_1 = true;
    };

    inline dx12_features get_dx12_features() {
        dx12_features features;
        return features;
    }

    // 显式注册入口（inline 版，供头文件场景直接调用）
    // 注意：不再定义静态自动注册实例——静态对象可能被链接器剥离，且与
    // "先调用后可用"语义冲突。统一入口见 rhi::force_register_all()，
    // 未显式调用时由 backend_registry::instance() 首用防御补齐。
    inline void register_dx12_backend() {
        backend_registry::instance().register_backend(
            backend_type::directx12,
            []() -> std::unique_ptr<context> {
                return std::make_unique<dx12_context>();
            }
        );
    }

}

    inline std::unique_ptr<context> create_dx12_context() {
        return std::make_unique<directx12::dx12_context>();
    }

}

#else

#include "../backend_registry.h"
#include "../context.h"
#include <memory>

namespace rhi {
namespace directx12 {

    static constexpr int dx12_backend_version_major = 0;
    static constexpr int dx12_backend_version_minor = 0;
    static constexpr int dx12_backend_version_patch = 0;

    struct dx12_features {
        bool compute_shader = false;
        bool tessellation = false;
        bool geometry_shader = false;
        bool raytracing = false;
        bool mesh_shader = false;
        bool variable_rate_shading = false;
        bool sampler_feedback = false;
        bool conservative_rasterization = false;
        bool tiled_resources = false;
        bool root_signature_version_1_1 = false;
    };

    inline dx12_features get_dx12_features() {
        return dx12_features{};
    }

    inline void register_dx12_backend() {
    }

}

    inline std::unique_ptr<context> create_dx12_context() {
        return nullptr;
    }

}

#endif
