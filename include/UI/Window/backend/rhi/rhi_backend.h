#pragma once

/**
 * @file rhi_backend.h
 * @brief RHI UI 后端注册入口
 * 
 * 通过静态全局注册器将 rhi_ui_context 自动注册到 ui_backend_registry 中，
 * 使上层 UI 系统可以通过统一接口创建 RHI 后端上下文。
 * 
 * @see ui_backend_registry
 * @see rhi_ui_context
 */

#include "../backend_registry.h"
#include "rhi_ui_context.h"
#include "rhi_ui_renderer.h"
#include <memory>

namespace ui {

    namespace detail {
        /**
         * @brief RHI 后端自动注册器
         * 
         * 通过静态全局实例在程序初始化时自动注册：
         * - 后端类型：ui_backend_type::opengl
         * - 创建函数：创建 rhi_ui_context 实例
         */
        struct rhi_backend_registrar {
            rhi_backend_registrar() {
                ui_backend_registry::instance().register_context_creator(
                    ui_backend_type::opengl,
                    []() -> std::unique_ptr<ui_context> {
                        return std::make_unique<rhi_ui_context>();
                    }
                );
            }
        };

        // 静态全局实例，确保程序启动时完成注册
        static rhi_backend_registrar s_rhi_backend_registrar;
    }

    /**
     * @brief 创建 RHI UI 上下文
     * @return 新创建的 rhi_ui_context 实例
     */
    inline std::unique_ptr<rhi_ui_context> create_rhi_context() {
        return std::make_unique<rhi_ui_context>();
    }

}