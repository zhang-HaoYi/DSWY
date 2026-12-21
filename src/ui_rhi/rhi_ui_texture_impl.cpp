#include "../../include/UI/Window/backend/rhi/rhi_ui_texture_impl.h"
#include "../../include/rhi/resources.h"
#include "../../include/message/print.hpp"
#include "../../include/rhi/opengl/gl_submit_executor.h"

#include <cassert>

#ifdef _WIN32
    #include <GL/glew.h>
#elif defined(__APPLE__)
    #include <OpenGL/gl3.h>
#else
    #include <GL/gl.h>
#endif

#include <stb_image.h>
#include <cstring>

namespace ui {

// T4/F1 同线程自证（C8）：UI 纹理入口由窗口线程（GL context owner）驱动，本文件下列
// 裸 GL 调用与 owner 同线程，调用结构保持不变。只在开启执行器且有 owner 时断言；
// 关闭态（RHI_GL_SUBMIT_EXECUTOR=0）或无 owner 时不断言，保持旧路径逐位一致（C3）。
static void assert_ui_gl_owner_thread() {
    auto& ex = rhi::opengl::gl_submit_executor::instance();
    if (ex.enabled() && ex.has_owner() && !ex.is_owner_thread()) {
        print(MES::_err, "<UI_RHI> F1 契约破坏：UI 纹理入口不在 GL owner 线程");
        assert(false && "UI GL 入口必须运行在 GL owner 线程");
    }
}

// ==================== rhi_ui_texture 实现 ====================

rhi_ui_texture::rhi_ui_texture(const std::string& path)
    : m_texture_id(0), m_width(0), m_height(0), m_format(texture_format::rgba8),
      m_path(path), m_owns_texture(true), m_valid(false) {
    load_from_file(path);
}

rhi_ui_texture::rhi_ui_texture(int width, int height, const uint8_t* pixels, texture_format format)
    : m_texture_id(0), m_width(width), m_height(height), m_format(format),
      m_owns_texture(true), m_valid(false) {
    create_from_pixels(pixels, width, height, format);
}

rhi_ui_texture::rhi_ui_texture(int width, int height, texture_format format)
    : m_texture_id(0), m_width(width), m_height(height), m_format(format),
      m_owns_texture(true), m_valid(false) {
    create_from_pixels(nullptr, width, height, format);
}

rhi_ui_texture::rhi_ui_texture(uint32_t texture_id, int width, int height, bool owns)
    : m_texture_id(texture_id), m_width(width), m_height(height),
      m_format(texture_format::rgba8), m_owns_texture(owns), m_valid(true) {}

rhi_ui_texture::rhi_ui_texture(std::unique_ptr<rhi::texture> rhi_tex, int width, int height, texture_format fmt)
    : m_texture_id(0), m_width(width), m_height(height), m_format(fmt),
      m_rhi_tex(std::move(rhi_tex)), m_owns_texture(true), m_valid(true) {}

rhi_ui_texture::~rhi_ui_texture() {
    destroy();
}

rhi_ui_texture::rhi_ui_texture(rhi_ui_texture&& other) noexcept
    : m_texture_id(other.m_texture_id), m_width(other.m_width),
      m_height(other.m_height), m_format(other.m_format),
      m_path(std::move(other.m_path)), m_owns_texture(other.m_owns_texture),
      m_valid(other.m_valid) {
    other.m_texture_id = 0;
    other.m_valid = false;
}

rhi_ui_texture& rhi_ui_texture::operator=(rhi_ui_texture&& other) noexcept {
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

int rhi_ui_texture::get_width() const { return m_width; }
int rhi_ui_texture::get_height() const { return m_height; }
texture_format rhi_ui_texture::get_format() const { return m_format; }

bool rhi_ui_texture::update_data(const void* data, int width, int height, texture_format format) {
    assert_ui_gl_owner_thread();  // F1：update_data 裸 GL 调用与 owner 同线程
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

void* rhi_ui_texture::get_native_handle() const {
    if (m_rhi_tex) return m_rhi_tex->get_native_handle();
    return reinterpret_cast<void*>(static_cast<uintptr_t>(m_texture_id));
}

uint32_t rhi_ui_texture::get_gl_texture_id() const {
    return m_texture_id;
}

// ===== 扩展方法 =====

bool rhi_ui_texture::is_valid() const { return m_valid; }

void rhi_ui_texture::set_owns_texture(bool owns) { m_owns_texture = owns; }

const std::string& rhi_ui_texture::get_path() const { return m_path; }

void rhi_ui_texture::bind(int slot) {
    assert_ui_gl_owner_thread();  // F1：bind 裸 GL 调用与 owner 同线程
    if (m_valid && m_texture_id != 0) {
        glActiveTexture(GL_TEXTURE0 + slot);
        glBindTexture(GL_TEXTURE_2D, m_texture_id);
    }
}

void rhi_ui_texture::unbind(int slot) {
    assert_ui_gl_owner_thread();  // F1：unbind 裸 GL 调用与 owner 同线程
    glActiveTexture(GL_TEXTURE0 + slot);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void rhi_ui_texture::set_filter(bool linear) {
    assert_ui_gl_owner_thread();  // F1：set_filter 裸 GL 调用与 owner 同线程
    if (!m_valid || m_texture_id == 0) return;
    GLenum filter = linear ? GL_LINEAR : GL_NEAREST;
    glBindTexture(GL_TEXTURE_2D, m_texture_id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glBindTexture(GL_TEXTURE_2D, 0);
}

size_t rhi_ui_texture::get_memory_size() const {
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

// ===== 私有方法 =====

void rhi_ui_texture::destroy() {
    assert_ui_gl_owner_thread();  // F1：destroy 裸 GL 调用与 owner 同线程
    m_rhi_tex.reset();
    if (m_texture_id != 0 && m_owns_texture) {
        glDeleteTextures(1, &m_texture_id);
    }
    m_texture_id = 0;
    m_valid = false;
}

bool rhi_ui_texture::load_from_file(const std::string& path) {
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

bool rhi_ui_texture::create_from_pixels(const uint8_t* pixels, int width, int height, texture_format format) {
    assert_ui_gl_owner_thread();  // F1：create_from_pixels 裸 GL 调用与 owner 同线程（含各构造入口）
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

    GLenum err_before = glGetError();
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

GLenum rhi_ui_texture::to_gl_format(texture_format format) {
    switch (format) {
        case texture_format::rgba8:    return GL_RGBA;
        case texture_format::rgb8:     return GL_RGB;
        case texture_format::rgba16f:  return GL_RGBA;
        case texture_format::rgba32f:  return GL_RGBA;
        case texture_format::r8:       return GL_RED;
        default:                       return GL_RGBA;
    }
}

// ==================== rhi_backed_ui_texture 实现 ====================

rhi_backed_ui_texture::rhi_backed_ui_texture(std::unique_ptr<rhi::texture> rhi_tex, int width, int height, texture_format fmt)
    : m_rhi_tex(std::move(rhi_tex)), m_width(width), m_height(height), m_format(fmt), m_valid(true) {}

int rhi_backed_ui_texture::get_width() const { return m_width; }
int rhi_backed_ui_texture::get_height() const { return m_height; }
texture_format rhi_backed_ui_texture::get_format() const { return m_format; }

bool rhi_backed_ui_texture::update_data(const void* data, int width, int height, texture_format fmt) {
    if (!m_rhi_tex || !data) return false;
    m_rhi_tex->upload_data(data);
    m_width = width;
    m_height = height;
    m_format = fmt;
    return true;
}

void* rhi_backed_ui_texture::get_native_handle() const {
    return m_rhi_tex ? m_rhi_tex->get_native_handle() : nullptr;
}

uint32_t rhi_backed_ui_texture::get_gl_texture_id() const {
    void* handle = get_native_handle();
    return handle ? static_cast<uint32_t>(reinterpret_cast<uintptr_t>(handle)) : 0;
}

bool rhi_backed_ui_texture::is_valid() const { return m_valid && m_rhi_tex != nullptr; }
rhi::texture* rhi_backed_ui_texture::get_rhi_texture() const { return m_rhi_tex.get(); }

size_t rhi_backed_ui_texture::get_memory_size() const {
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

} // namespace ui
