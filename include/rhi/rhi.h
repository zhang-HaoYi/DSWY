#pragma once

/**
 * @file rhi.h
 * @brief RHI（Rendering Hardware Interface）统一入口点
 * 
 * 提供跨后端的图形渲染抽象接口，支持 OpenGL 和 DirectX 12 后端。
 * 
 * ## 架构层次
 * 
 * - context（上下文）    → 管理设备生命周期、窗口关联
 * - device（设备）       → 创建 GPU 资源（纹理、缓冲、管线）
 * - command_buffer      → 录制 GPU 命令
 * - resources           → 资源类型标签（buffer, texture, shader, pipeline...）
 * - shader_loader       → 着色器加载与缓存管理
 * - backend_registry    → 后端显式注册工厂（force_register_all + instance() 首用防御）
 * 
 * ## 已知限制
 * 
 * - 不支持 .ttc 字体集合（stb_truetype 限制）
 * - 不支持 WOFF/WOFF2 字体格式
 * - UI 渲染器在 Phase 4 完成前仅支持 OpenGL 后端
 * - rhi_context_manager 仅支持 GLFW 窗口框架
 * - get_scale_factor() 始终返回 1.0（不支持 HiDPI）
 * - draw_texture() 的 src 参数当前已实现
 * - draw_circle() 的 border 参数当前未实现
 */

#include "types.h"
#include "context.h"
#include "device.h"
#include "resources.h"
#include "active_device.h"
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
