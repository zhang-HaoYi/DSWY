#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// GLEW初始化封装类
// 此文件必须在所有其他OpenGL相关头文件之前包含

// 确保GLEW在其他OpenGL头文件之前包含
#include <GL/glew.h>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    // GLEW初始化管理类
    // 使用单例模式确保GLEW只初始化一次
    class glew_manager {
    public:
        // 获取单例实例
        static glew_manager& get_instance() {
            static glew_manager instance;
            return instance;
        }

        // 初始化GLEW
        // 返回true表示成功，false表示失败
        bool initialize() {
            if (m_initialized) {
                return true;
            }

            // 启用GLEW实验模式
            glewExperimental = GL_TRUE;

            // 初始化GLEW
            GLenum result = glewInit();
            if (result != GLEW_OK) {
                m_last_error = reinterpret_cast<const char*>(glewGetErrorString(result));
                return false;
            }

            // 清除GLEW初始化可能产生的错误
            glGetError();

            m_initialized = true;
            return true;
        }

        // 检查是否已初始化
        bool is_initialized() const {
            return m_initialized;
        }

        // 获取最后的错误信息
        const std::string& get_last_error() const {
            return m_last_error;
        }

        // 检查OpenGL扩展是否支持
        bool is_extension_supported(const char* extension) const {
            return glewIsSupported(extension) == GL_TRUE;
        }

        // 检查OpenGL版本是否支持
        bool is_version_supported(int major, int minor) const {
            return GLEW_VERSION_4_6 || (major < 4 || (major == 4 && minor <= 6));
        }

        // 获取OpenGL版本字符串
        static const char* get_opengl_version() {
            return reinterpret_cast<const char*>(glGetString(GL_VERSION));
        }

        // 获取OpenGL厂商字符串
        static const char* get_opengl_vendor() {
            return reinterpret_cast<const char*>(glGetString(GL_VENDOR));
        }

        // 获取OpenGL渲染器字符串
        static const char* get_opengl_renderer() {
            return reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        }

        // 获取GLSL版本字符串
        static const char* get_glsl_version() {
            return reinterpret_cast<const char*>(glGetString(GL_SHADING_LANGUAGE_VERSION));
        }

    private:
        glew_manager() : m_initialized(false) {}
        glew_manager(const glew_manager&) = delete;
        glew_manager& operator=(const glew_manager&) = delete;

        bool m_initialized;
        std::string m_last_error;
    };

} // namespace opengl
} // namespace rhi
