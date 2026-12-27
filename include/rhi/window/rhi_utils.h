#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// RHI窗口工具 - 窗口附件与窗口管理辅助函数
// 注意：此文件是RHI核心层的一部分，不直接依赖具体后端实现（GLFW/SDL2）
// 窗口上下文管理通过 win::window 的虚函数接口进行解耦

#include "window.h"
#include "../../message/print.hpp"
#include "../types.h"
#include <string>
#include <memory>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    // 窗口附件 - 用于将RHI上下文绑定到已有窗口
    // 通过 win::window 基类指针统一操作，不暴露具体后端类型
    struct window_attachment {
        win::window* window = nullptr;

        // 检查附件是否有效
        bool is_valid() const {
            return window != nullptr;
        }

        // 使上下文成为当前
        bool make_current() const {
            return window ? window->make_context_current() : false;
        }

        // 解除当前上下文
        bool done_current() const {
            return window ? window->release_context() : false;
        }

        // 交换缓冲区
        void swap_buffers() const {
            if (window) {
                window->swap_buffers();
            }
        }

        // 获取窗口框架类型
        win::window_framework_type get_framework() const {
            return window ? window->get_framework_type() : win::window_framework_type::none;
        }

        // 从 win::window 指针构造附件（通用方式）
        static window_attachment from_window(win::window* win) {
            window_attachment att;
            att.window = win;
            return att;
        }
    };

    namespace window {

        inline std::string framework_type_to_string(win::window_framework_type framework) {
            switch (framework) {
                case win::window_framework_type::glfw: return "GLFW";
                case win::window_framework_type::sdl2: return "SDL2";
                case win::window_framework_type::win32: return "Win32";
                case win::window_framework_type::cocoa: return "Cocoa";
                case win::window_framework_type::webui: return "WebUI";
                case win::window_framework_type::none:
                default: return "Unknown";
            }
        }

        inline std::string backend_rendering_to_string(win::backend_rendering backend) {
            switch (backend) {
                case win::backend_rendering::opengl: return "OpenGL";
                case win::backend_rendering::vulkan: return "Vulkan";
                case win::backend_rendering::directx12: return "DirectX 12";
                case win::backend_rendering::sdl2: return "SDL2";
                case win::backend_rendering::webui: return "WebUI";
                case win::backend_rendering::none:
                default: return "Unknown";
            }
        }

        // 获取窗口大小
        inline rhi::extents2d get_window_extents(win::window* window_handle) {
            if (!window_handle) {
                print(MES::_war, "<RHI_Utils> 窗口句柄为空，无法获取大小");
                return {0, 0};
            }

            return {static_cast<uint32_t>(window_handle->get_width()), static_cast<uint32_t>(window_handle->get_height())};
        }

        // 获取窗口缩放因子
        inline void get_window_scale_factor(win::window* window_handle, float& scale_x, float& scale_y) {
            scale_x = 1.0f;
            scale_y = 1.0f;

            if (!window_handle) {
                print(MES::_war, "<RHI_Utils> 窗口句柄为空，无法获取缩放因子");
                return;
            }

            scale_x = window_handle->get_scale_x();
            scale_y = window_handle->get_scale_y();
        }

    }

}
