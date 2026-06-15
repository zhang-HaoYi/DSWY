#pragma once

#include "../../core/ui_renderer.h"
#include "../../core/ui_types.h"
#include "../../../../rhi/resources.h"
#include <string>
#include <memory>

#ifdef _WIN32
    #include <GL/glew.h>
#elif defined(__APPLE__)
    #include <OpenGL/gl3.h>
#else
    #include <GL/gl.h>
#endif

#include <stb_image.h>

#include "../../../../message/print.hpp"

namespace ui {

    // RHI 后端纹理实现 - 合并后的统一 ui_texture 实现
    // 支持：从文件加载、从原始像素数据创建、包装已有纹理对象、RHI 设备纹理
    class rhi_ui_texture : public ui_texture {
    public:
        // 从文件路径加载纹理
        rhi_ui_texture(const std::string& path)
            : m_texture_id(0), m_width(0), m_height(0), m_format(texture_format::rgba8),
              m_path(path), m_owns_texture(true), m_valid(false) {
            load_from_file(path);
        }

        // 从原始像素数据创建纹理
        rhi_ui_texture(int width, int height, const uint8_t* pixels, texture_format format = texture_format::rgba8)
            : m_texture_id(0), m_width(width), m_height(height), m_format(format),
              m_owns_texture(true), m_valid(false) {
            create_from_pixels(pixels, width, height, format);
        }

        // 空纹理构造（用于占位）
        rhi_ui_texture(int width, int height, texture_format format = texture_format::rgba8)
            : m_texture_id(0), m_width(width), m_height(height), m_format(format),
              m_owns_texture(true), m_valid(false) {
            create_from_pixels(nullptr, width, height, format);
        }

        // 包装已有 OpenGL 纹理对象（用于字体字形纹理等外部管理的纹理）
        rhi_ui_texture(GLuint texture_id, int width, int height, bool owns = false)
            : m_texture_id(texture_id), m_width(width), m_height(height),
              m_format(texture_format::rgba8), m_owns_texture(owns), m_valid(true) {}

        // 从 RHI texture 构造（Step 8: 统一 RHI/GL 双路径）
        rhi_ui_texture(std::unique_ptr<rhi::texture> rhi_tex, int width, int height, texture_format fmt = texture_format::rgba8)
            : m_texture_id(0), m_width(width), m_height(height), m_format(fmt),
              m_rhi_tex(std::move(rhi_tex)), m_owns_texture(true), m_valid(true) {}

        ~rhi_ui_texture() override {
            destroy();
        }

        rhi_ui_texture(const rhi_ui_texture&) = delete;
        rhi_ui_texture& operator=(const rhi_ui_texture&) = delete;

        rhi_ui_texture(rhi_ui_texture&& other) noexcept
            : m_texture_id(other.m_texture_id), m_width(other.m_width),
              m_height(other.m_height), m_format(other.m_format),
              m_path(std::move(other.m_path)), m_owns_texture(other.m_owns_texture),
              m_valid(other.m_valid) {
            other.m_texture_id = 0;
            other.m_valid = false;
        }

        rhi_ui_texture& operator=(rhi_ui_texture&& other) noexcept {
            if (this != &other) {
                destroy();
                m_texture_id = other.m_texture_id;
                m_width = other.m_width;
                m_height = other.m_height;
                m_format = other.m_format;
                m_path = std::move(other.m_path);
                m_owns_texture = other.m_owns_texture;
                m_valid = other.m_valid;
                other.m_texture_id = 0;
                other.m_valid = false;
            }
            return *this;
        }

        // ===== ui_texture 接口实现 =====

        int get_width() const override { return m_width; }
        int get_height() const override { return m_height; }
        texture_format get_format() const override { return m_format; }

        bool update_data(const void* data, int width, int height, texture_format format) override {
            if (m_texture_id == 0 || !data) return false;

            GLenum gl_format = to_gl_format(format);
            GLenum gl_type = GL_UNSIGNED_BYTE;

            glBindTexture(GL_TEXTURE_2D, m_texture_id);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
                        gl_format, gl_type, data);
            glBindTexture(GL_TEXTURE_2D, 0);

            m_width = width;
            m_height = height;
            m_format = format;
            m_valid = true;
            return true;
        }

        void* get_native_handle() const override {
            // RHI 路径优先
            if (m_rhi_tex) return m_rhi_tex->get_native_handle();
            // Legacy GL 路径
            return reinterpret_cast<void*>(static_cast<intptr_t>(m_texture_id));
        }

        unsigned int get_gl_texture_id() const {
            return static_cast<unsigned int>(m_texture_id);
        }

        // ===== 扩展方法 =====

        bool is_valid() const { return m_valid; }
        
        void set_owns_texture(bool owns) { m_owns_texture = owns; }

        const std::string& get_path() const { return m_path; }

        void bind(int slot = 0) {
            if (m_valid && m_texture_id != 0) {
                glActiveTexture(GL_TEXTURE0 + slot);
                glBindTexture(GL_TEXTURE_2D, m_texture_id);
            }
        }

        void unbind(int slot = 0) {
            glActiveTexture(GL_TEXTURE0 + slot);
            glBindTexture(GL_TEXTURE_2D, 0);
        }

        void set_filter(bool linear) {
            if (!m_valid || m_texture_id == 0) return;
            GLenum filter = linear ? GL_LINEAR : GL_NEAREST;
            glBindTexture(GL_TEXTURE_2D, m_texture_id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
            glBindTexture(GL_TEXTURE_2D, 0);
        }

        size_t get_memory_size() const {
            // 根据实际格式计算每像素字节数
            size_t bpp = 4; // 默认 rgba8
            switch (m_format) {
                case texture_format::r8:       bpp = 1; break;
                case texture_format::rgb8:     bpp = 3; break;
                case texture_format::rgba8:    bpp = 4; break;
                case texture_format::rgba16f:  bpp = 8; break;
                case texture_format::rgba32f:  bpp = 16; break;
                default:                       bpp = 4; break;
            }
            return static_cast<size_t>(m_width) * m_height * bpp;
        }

    private:
        void destroy() {
            // RHI 纹理由 unique_ptr 自动管理
            m_rhi_tex.reset();
            // Legacy GL 纹理
            if (m_texture_id != 0 && m_owns_texture) {
                glDeleteTextures(1, &m_texture_id);
            }
            m_texture_id = 0;
            m_valid = false;
        }

        bool load_from_file(const std::string& path) {
            int channels = 0;
            stbi_set_flip_vertically_on_load(false);
            unsigned char* data = stbi_load(path.c_str(), &m_width, &m_height, &channels, 4);

            if (!data) {
                print(MES::_err, "<RHI_Texture> 加载纹理失败: " + path + " - " + stbi_failure_reason());
                return false;
            }

            create_from_pixels(data, m_width, m_height, texture_format::rgba8);
            stbi_image_free(data);

            print(MES::_inf, "<RHI_Texture> 加载纹理成功: " + path +
                  " (" + std::to_string(m_width) + "x" + std::to_string(m_height) + ")");
            return true;
        }

        bool create_from_pixels(const uint8_t* pixels, int width, int height, texture_format format) {
            if (width <= 0 || height <= 0) {
                print(MES::_err, "<RHI_Texture> 无效的纹理尺寸");
                return false;
            }

            m_width = width;
            m_height = height;
            m_format = format;

            GLenum gl_format = to_gl_format(format);

            glGenTextures(1, &m_texture_id);
            if (m_texture_id == 0) {
                print(MES::_err, "<RHI_Texture> 创建OpenGL纹理对象失败");
                return false;
            }

            glBindTexture(GL_TEXTURE_2D, m_texture_id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

            GLenum err_before = glGetError(); // 清除之前的错误状态
            (void)err_before;

            if (pixels) {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
                            gl_format, GL_UNSIGNED_BYTE, pixels);
            } else {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
                            gl_format, GL_UNSIGNED_BYTE, nullptr);
            }

            GLenum err = glGetError();
            if (err != GL_NO_ERROR) {
                print(MES::_err, "<RHI_Texture> glTexImage2D 失败 (" +
                      std::to_string(width) + "x" + std::to_string(height) +
                      "): OpenGL 错误码 " + std::to_string(err));
                glDeleteTextures(1, &m_texture_id);
                m_texture_id = 0;
                glBindTexture(GL_TEXTURE_2D, 0);
                return false;
            }

            glBindTexture(GL_TEXTURE_2D, 0);
            m_valid = true;
            return true;
        }

        static GLenum to_gl_format(texture_format format) {
            switch (format) {
                case texture_format::rgba8:    return GL_RGBA;
                case texture_format::rgb8:     return GL_RGB;
                case texture_format::rgba16f:  return GL_RGBA;
                case texture_format::rgba32f:  return GL_RGBA;
                case texture_format::r8:       return GL_RED;
                default:                       return GL_RGBA;
            }
        }

        GLuint m_texture_id;
        int m_width;
        int m_height;
        texture_format m_format;
        std::string m_path;
        bool m_owns_texture = true;
        bool m_valid = false;
        // Step 8: RHI 纹理（优先路径，由 unique_ptr 管理生命周期）
        std::unique_ptr<rhi::texture> m_rhi_tex;
    };

    inline std::unique_ptr<rhi_ui_texture> create_rhi_texture(const std::string& path) {
        auto tex = std::make_unique<rhi_ui_texture>(path);
        return tex->is_valid() ? std::move(tex) : nullptr;
    }

    inline std::unique_ptr<rhi_ui_texture> create_rhi_texture_blank(int width, int height) {
        auto tex = std::make_unique<rhi_ui_texture>(width, height);
        return tex->is_valid() ? std::move(tex) : nullptr;
    }

    // ===== RHI 后端纹理包装（Phase 4b: 通过 rhi::device 创建纹理） =====

    /**
     * @class rhi_backed_ui_texture
     * @brief 基于 RHI device 的 UI 纹理实现
     *
     * 包装 rhi::texture 对象，通过 RHI 抽象接口管理纹理生命周期。
     * 当 m_rhi_device 可用时，渲染器使用此类替代 rhi_ui_texture。
     */
    class rhi_backed_ui_texture : public ui_texture {
    public:
        rhi_backed_ui_texture(std::unique_ptr<rhi::texture> rhi_tex, int width, int height, texture_format fmt)
            : m_rhi_tex(std::move(rhi_tex)), m_width(width), m_height(height), m_format(fmt), m_valid(true) {}

        ~rhi_backed_ui_texture() override = default;

        rhi_backed_ui_texture(const rhi_backed_ui_texture&) = delete;
        rhi_backed_ui_texture& operator=(const rhi_backed_ui_texture&) = delete;

        int get_width() const override { return m_width; }
        int get_height() const override { return m_height; }
        texture_format get_format() const override { return m_format; }

        bool update_data(const void* data, int width, int height, texture_format fmt) override {
            if (!m_rhi_tex || !data) return false;
            // 上传数据到 RHI 纹理
            m_rhi_tex->upload_data(data);
            m_width = width;
            m_height = height;
            m_format = fmt;
            return true;
        }

        void* get_native_handle() const override {
            return m_rhi_tex ? m_rhi_tex->get_native_handle() : nullptr;
        }

        unsigned int get_gl_texture_id() const {
            // 从原生句柄中提取 OpenGL 纹理 ID（仅 OpenGL 后端有效）
            void* handle = get_native_handle();
            return handle ? static_cast<unsigned int>(reinterpret_cast<uintptr_t>(handle)) : 0;
        }

        bool is_valid() const { return m_valid && m_rhi_tex != nullptr; }
        rhi::texture* get_rhi_texture() const { return m_rhi_tex.get(); }

        size_t get_memory_size() const {
            size_t bpp = 4;
            switch (m_format) {
                case texture_format::r8:       bpp = 1; break;
                case texture_format::rgb8:     bpp = 3; break;
                case texture_format::rgba8:    bpp = 4; break;
                case texture_format::rgba16f:  bpp = 8; break;
                case texture_format::rgba32f:  bpp = 16; break;
                default:                       bpp = 4; break;
            }
            return static_cast<size_t>(m_width) * m_height * bpp;
        }

    private:
        std::unique_ptr<rhi::texture> m_rhi_tex;
        int m_width;
        int m_height;
        texture_format m_format;
        bool m_valid = false;
    };

}