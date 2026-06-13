#pragma once

#include "gl_context.h"
#include "gl_device.h"
#include "gl_resources.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_command.h"
#include "gl_utils.h"
#include "../backend_registry.h"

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

    inline void register_opengl_backend() {
        backend_registry::instance().register_backend(
            backend_type::opengl,
            []() -> std::unique_ptr<context> {
                return std::make_unique<gl_context>();
            }
        );
    }

    namespace {
        static backend_auto_register g_opengl_auto_register(
            backend_type::opengl,
            []() -> std::unique_ptr<context> { return std::make_unique<gl_context>(); }
        );
    }

}

    inline std::unique_ptr<context> create_gl_context() {
        return std::make_unique<opengl::gl_context>();
    }

}
