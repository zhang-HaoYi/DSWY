#include "../../../include/UI/Window/backend/rhi/rhi_ui_texture_impl.h"
#include "../../../include/rhi/device.h"
#include "../../../include/rhi/active_device.h"
#include "../../../include/message/print.hpp"

#include <stb_image.h>
#include <cstring>

namespace ui {

    namespace {
        rhi::texture_format to_rhi_texture_format(texture_format format) {
            switch (format) {
                case texture_format::r8:       return rhi::texture_format::r8_unorm;
                case texture_format::rgb8:     return rhi::texture_format::r8g8b8_unorm;
                case texture_format::rgba16f:  return rhi::texture_format::r16g16b16a16_float;
                case texture_format::rgba32f:  return rhi::texture_format::r32g32b32a32_float;
                case texture_format::rgba8:
                default:                       return rhi::texture_format::r8g8b8a8_unorm;
            }
        }

        size_t bytes_per_pixel(texture_format format) {
            switch (format) {
                case texture_format::r8:       return 1;
                case texture_format::rgb8:     return 3;
                case texture_format::rgba16f:  return 8;
                case texture_format::rgba32f:  return 16;
                case texture_format::rgba8:
                default:                       return 4;
            }
        }
    } // namespace

    rhi_ui_texture::rhi_ui_texture(const std::string& path)
        : m_width(0), m_height(0), m_format(texture_format::rgba8),
          m_path(path), m_owns_texture(true), m_valid(false) {
        load_from_file(path);
    }

    rhi_ui_texture::rhi_ui_texture(int width, int height, const uint8_t* pixels, texture_format format)
        : m_width(width), m_height(height), m_format(format),
          m_owns_texture(true), m_valid(false) {
        create_from_pixels(pixels, width, height, format);
    }

    rhi_ui_texture::rhi_ui_texture(int width, int height, texture_format format)
        : m_width(width), m_height(height), m_format(format),
          m_owns_texture(true), m_valid(false) {
        create_from_pixels(nullptr, width, height, format);
    }

    rhi_ui_texture::rhi_ui_texture(std::unique_ptr<rhi::texture> rhi_tex, int width, int height, texture_format fmt)
        : m_width(width), m_height(height), m_format(fmt),
          m_owns_texture(true), m_valid(true), m_rhi_tex(std::move(rhi_tex)) {}

    rhi_ui_texture::~rhi_ui_texture() {
        destroy();
    }

    rhi_ui_texture::rhi_ui_texture(rhi_ui_texture&& other) noexcept
        : m_width(other.m_width), m_height(other.m_height), m_format(other.m_format),
          m_path(std::move(other.m_path)), m_owns_texture(other.m_owns_texture),
          m_valid(other.m_valid), m_rhi_tex(std::move(other.m_rhi_tex)) {
        other.m_width = 0;
        other.m_height = 0;
        other.m_valid = false;
    }

    rhi_ui_texture& rhi_ui_texture::operator=(rhi_ui_texture&& other) noexcept {
        if (this != &other) {
            destroy();
            m_width = other.m_width;
            m_height = other.m_height;
            m_format = other.m_format;
            m_path = std::move(other.m_path);
            m_owns_texture = other.m_owns_texture;
            m_valid = other.m_valid;
            m_rhi_tex = std::move(other.m_rhi_tex);
            other.m_width = 0;
            other.m_height = 0;
            other.m_valid = false;
        }
        return *this;
    }

    int rhi_ui_texture::get_width() const { return m_width; }
    int rhi_ui_texture::get_height() const { return m_height; }
    texture_format rhi_ui_texture::get_format() const { return m_format; }

    bool rhi_ui_texture::update_data(const void* data, int width, int height, texture_format format) {
        if (!m_rhi_tex || !data || width <= 0 || height <= 0) return false;
        const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * bytes_per_pixel(format);
        (void)bytes;
        m_rhi_tex->upload_data(data);
        m_width = width;
        m_height = height;
        m_format = format;
        m_valid = true;
        return true;
    }

    void* rhi_ui_texture::get_native_handle() const {
        return m_rhi_tex ? m_rhi_tex->get_native_handle() : nullptr;
    }

    bool rhi_ui_texture::is_valid() const { return m_valid && m_rhi_tex != nullptr; }
    void rhi_ui_texture::set_owns_texture(bool owns) { m_owns_texture = owns; }
    const std::string& rhi_ui_texture::get_path() const { return m_path; }

    // T4 后纹理/采样器绑定统一由 command_buffer 完成，以下接口保留兼容空实现
    void rhi_ui_texture::bind(int /*slot*/) {}
    void rhi_ui_texture::unbind(int /*slot*/) {}
    void rhi_ui_texture::set_filter(bool /*linear*/) {}

    size_t rhi_ui_texture::get_memory_size() const {
        return static_cast<size_t>(m_width) * m_height * bytes_per_pixel(m_format);
    }

    void rhi_ui_texture::destroy() {
        if (m_owns_texture) {
            m_rhi_tex.reset();
        } else {
            m_rhi_tex.release();
        }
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
        const bool ok = create_from_pixels(data, m_width, m_height, texture_format::rgba8);
        stbi_image_free(data);
        if (ok) {
            print(MES::_inf, "<RHI_Texture> 加载纹理成功: " + path +
                  " (" + std::to_string(m_width) + "x" + std::to_string(m_height) + ")");
        }
        return ok;
    }

    bool rhi_ui_texture::create_from_pixels(const uint8_t* pixels, int width, int height, texture_format format) {
        if (width <= 0 || height <= 0) {
            print(MES::_err, "<RHI_Texture> 无效的纹理尺寸");
            return false;
        }
        auto* dev = rhi::get_active_device();
        if (!dev) {
            print(MES::_war, "<RHI_Texture> 无活动 RHI 设备，纹理创建跳过");
            return false;
        }
        m_width = width;
        m_height = height;
        m_format = format;
        m_rhi_tex = dev->create_texture(
            rhi::texture_type::texture_2d,
            to_rhi_texture_format(format),
            rhi::extents3d{static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1},
            1, 1,
            rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst);
        if (!m_rhi_tex) {
            print(MES::_err, "<RHI_Texture> 创建 RHI 纹理对象失败");
            return false;
        }
        if (pixels) {
            m_rhi_tex->upload_data(pixels);
        }
        m_valid = true;
        return true;
    }

    rhi_backed_ui_texture::rhi_backed_ui_texture(std::unique_ptr<rhi::texture> rhi_tex,
                                                 int width, int height, texture_format fmt)
        : m_rhi_tex(std::move(rhi_tex)), m_width(width), m_height(height), m_format(fmt),
          m_valid(m_rhi_tex != nullptr) {}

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

    bool rhi_backed_ui_texture::is_valid() const { return m_valid && m_rhi_tex != nullptr; }
    rhi::texture* rhi_backed_ui_texture::get_rhi_texture() const { return m_rhi_tex.get(); }

    size_t rhi_backed_ui_texture::get_memory_size() const {
        return static_cast<size_t>(m_width) * m_height * bytes_per_pixel(m_format);
    }

}
