#pragma once

#include "../../core/ui_renderer.h"
#include "../../core/ui_types.h"
#include "../../../../rhi/resources.h"
#include <string>
#include <memory>
#include <cstdint>

namespace ui {

    // RHI 后端纹理实现（T4：仅经 rhi::device / rhi::texture 抽象路径，不暴露 GL）
    // 支持：从文件加载、从原始像素数据创建、包装已有 RHI 纹理对象。
    class rhi_ui_texture : public ui_texture {
    public:
        rhi_ui_texture(const std::string& path);
        rhi_ui_texture(int width, int height, const uint8_t* pixels, texture_format format = texture_format::rgba8);
        rhi_ui_texture(int width, int height, texture_format format = texture_format::rgba8);
        rhi_ui_texture(std::unique_ptr<rhi::texture> rhi_tex, int width, int height,
                       texture_format fmt = texture_format::rgba8);

        ~rhi_ui_texture() override;

        rhi_ui_texture(const rhi_ui_texture&) = delete;
        rhi_ui_texture& operator=(const rhi_ui_texture&) = delete;
        rhi_ui_texture(rhi_ui_texture&& other) noexcept;
        rhi_ui_texture& operator=(rhi_ui_texture&& other) noexcept;

        int get_width() const override;
        int get_height() const override;
        texture_format get_format() const override;

        bool update_data(const void* data, int width, int height, texture_format format) override;
        void* get_native_handle() const override;

        // 兼容旧调用面的空实现（T4 后纹理绑定由 command_buffer 统一完成）
        uint32_t get_gl_texture_id() const { return 0; }
        void bind(int slot = 0);
        void unbind(int slot = 0);
        void set_filter(bool linear);

        bool is_valid() const;
        void set_owns_texture(bool owns);
        const std::string& get_path() const;

        rhi::texture* get_rhi_texture() const { return m_rhi_tex.get(); }
        size_t get_memory_size() const;

    private:
        void destroy();
        bool load_from_file(const std::string& path);
        bool create_from_pixels(const uint8_t* pixels, int width, int height, texture_format format);

        int m_width;
        int m_height;
        texture_format m_format;
        std::string m_path;
        bool m_owns_texture = true;
        bool m_valid = false;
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

    // 基于 RHI device 的 UI 纹理包装
    class rhi_backed_ui_texture : public ui_texture {
    public:
        rhi_backed_ui_texture(std::unique_ptr<rhi::texture> rhi_tex, int width, int height, texture_format fmt);
        ~rhi_backed_ui_texture() override = default;
        rhi_backed_ui_texture(const rhi_backed_ui_texture&) = delete;
        rhi_backed_ui_texture& operator=(const rhi_backed_ui_texture&) = delete;

        int get_width() const override;
        int get_height() const override;
        texture_format get_format() const override;
        bool update_data(const void* data, int width, int height, texture_format fmt) override;
        void* get_native_handle() const override;
        uint32_t get_gl_texture_id() const { return 0; }
        bool is_valid() const;
        rhi::texture* get_rhi_texture() const;
        size_t get_memory_size() const;

    private:
        std::unique_ptr<rhi::texture> m_rhi_tex;
        int m_width;
        int m_height;
        texture_format m_format;
        bool m_valid = false;
    };

}
