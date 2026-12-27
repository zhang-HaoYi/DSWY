#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// rhi层同一window管理

#include<string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace win {

    // 窗口框架类型枚举
    enum class window_framework_type {
        none,   //未知
        glfw,   // GLFW 窗口框架
        sdl2,   // SDL2 窗口框架
        win32,  // Win32 原生窗口（预留）
        cocoa,  // macOS Cocoa 窗口（预留）
        webui   // WebUI 窗口框架
    };

    // 后端渲染
    enum class backend_rendering {
        none,   //未知
        sdl2,//sdl2渲染接口
        opengl,//opengl渲染接口
        vulkan,//vulkan渲染接口(预留)
        directx12,//directx12渲染接口
        webui  // WebUI 渲染接口
    };

	class window {
    public:
		window() {}
		virtual ~window() = default;

        // ===== RHI上下文管理接口 =====
        // 使OpenGL/渲染上下文成为当前上下文
        virtual bool make_context_current() = 0;
        // 解除当前上下文绑定
        virtual bool release_context() = 0;
        // 交换前后缓冲区（双缓冲）
        virtual void swap_buffers() = 0;
        // 获取原生窗口平台句柄（如 HWND, GLFWwindow*, SDL_Window*）
        virtual void* get_native_window_handle() = 0;
        // 获取原生渲染上下文句柄（如 HGLRC, SDL_GLContext）
        virtual void* get_native_context_handle() = 0;
        // 设置垂直同步
        virtual void set_vsync(bool enabled) = 0;

        // ===== 窗口属性访问器 =====
        window_framework_type get_framework_type() const { return framework_type_; }
        int get_x() const { return x; }
        int get_y() const { return y; }
        int get_width() const { return w; }
        int get_height() const { return h; }
        float get_scale_x() const { return m_scale_factor_x; }
        float get_scale_y() const { return m_scale_factor_y; }
        const std::string& get_title() const { return title; }

    protected:
        window_framework_type framework_type_= window_framework_type::none;  // 窗口框架类型
        backend_rendering rendering_backend_= backend_rendering::none;  // 后端渲染接口
        int x = 0, y = 0, w = 0, h = 0;// 窗口位置与宽高
        float m_scale_factor_x = 1.0f;  // X轴缩放因子
        float m_scale_factor_y = 1.0f;  // Y轴缩放因子
        std::string title;  // 窗口标题
        bool init = false;// 是否完成初始化
	};
}
