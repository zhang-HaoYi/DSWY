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
            /**
             * @brief 构造函数：执行 RHI 后端注册
             * 
             * 在程序静态初始化阶段自动调用，将 RHI 上下文创建函数注册到全局注册表。
             * 注册流程：
             *   1. 获取 ui_backend_registry 单例
             *   2. 绑定后端类型 ui_backend_type::opengl 与对应的创建 lambda
             *   3. 上层 UI 系统通过后端类型即可查找并创建 rhi_ui_context
             * 
             * 调用时机：静态全局实例 s_rhi_backend_registrar 的构造期间（main 函数之前）。
             */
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
     * @brief 创建 RHI UI 上下文实例
     * 
     * 工厂方法，封装 rhi_ui_context 的构造过程。
     * 调用方获得独占所有权（std::unique_ptr），无需手动管理生命周期。
     * 
     * @return std::unique_ptr<rhi_ui_context>  新创建的 RHI UI 上下文实例
     */
    inline std::unique_ptr<rhi_ui_context> create_rhi_context() {
        return std::make_unique<rhi_ui_context>();
    }

}