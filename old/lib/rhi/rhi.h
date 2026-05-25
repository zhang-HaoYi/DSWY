#pragma once

#include "types.h"
#include "context.h"
#include "device.h"
#include "resources.h"
#include "window/rhi_utils.h"
#include "backend_registry.h"

#include "shader_loader.h"
#include "shader_validator.h"
#include "postprocess/postprocess.h"
#include "material/material.h"
#include "compute_shader.h"
#include "error_recovery.h"
#include "command_queue.h"
#include "multi_gpu.h"

#ifdef _WIN32
#include "directx12/dx12_multi_gpu.h"
#endif

#include "opengl/gl_multi_gpu.h"

namespace rhi {
    static constexpr int version_major = 1;
    static constexpr int version_minor = 0;
    static constexpr int version_patch = 0;

    inline std::unique_ptr<context> create_context(backend_type type) {
        return context_factory::create(type);
    }
}
