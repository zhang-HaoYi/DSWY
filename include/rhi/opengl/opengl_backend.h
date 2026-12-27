#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "gl_context.h"
#include "gl_device.h"
#include "gl_resources.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_command.h"
#include "gl_utils.h"
#include "../backend_registry.h"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    static constexpr int opengl_backend_version_major = 1;
    static constexpr int opengl_backend_version_minor = 0;
    static constexpr int opengl_backend_version_patch = 0;

    struct opengl_features {
        bool compute_shader = true;
        bool tessellation = true;
        bool geometry_shader = true;
        bool texture_filter_anisotropic = true;
        bool texture_compression = true;
        bool depth_bounds_test = false;
        bool logic_op = true;
        bool multi_draw_indirect = true;
        bool shader_storage_buffer = true;
        bool uniform_buffer = true;
    };

    inline opengl_features get_opengl_features() {
        opengl_features features;
        return features;
    }

    // 显式注册入口（inline 版，供头文件场景直接调用）
    // 注意：不再定义静态自动注册实例——静态对象可能被链接器剥离，且与
    // "先调用后可用"语义冲突。统一入口见 rhi::force_register_all()，
    // 未显式调用时由 backend_registry::instance() 首用防御补齐。
    inline void register_opengl_backend() {
        backend_registry::instance().register_backend(
            backend_type::opengl,
            []() -> std::unique_ptr<context> {
                return std::make_unique<gl_context>();
            }
        );
    }

}

    inline std::unique_ptr<context> create_gl_context() {
        return std::make_unique<opengl::gl_context>();
    }

}
