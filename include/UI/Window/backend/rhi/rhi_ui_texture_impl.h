#pragma once

#include "../../core/ui_renderer.h"
#include "../../core/ui_types.h"
#include "../../../../rhi/resources.h"
#include <string>
#include <memory>
#include <cstdint>

namespace ui {

    // RHI 后端纹理实现 - 合并后的统一 ui_texture 实现
    // 支持：从文件加载、从原始像素数据创建、包装已有纹理对象、RHI 设备纹理
    // GL 实现在 .cpp 文件中，公有头不暴露任何 GL 类型
    class rhi_ui_texture : public ui_texture {
    public:
        // 从文件路径加载纹理
        rhi_ui_texture(const std::string& path);

        // 从原始像素数据创建纹理
        rhi_ui_texture(int width, int height, const uint8_t* pixels, texture_format format = texture_format::rgba8);

        // 空纹理构造（用于占位）
        rhi_ui_texture(int width, int height, texture_format format = texture_format::rgba8);

        // 包装已有 OpenGL 纹理对象（用于字体字形纹理等外部管理的纹理）
        rhi_ui_texture(uint32_t texture_id, int width, int height, bool owns = false);

        // 从 RHI texture 构造（Step 8: 统一 RHI/GL 双路径）
        rhi_ui_texture(std::unique_ptr<rhi::texture> rhi_tex, int width, int height, texture_format fmt = texture_format::rgba8);

        ~rhi_ui_texture() override;

        rhi_ui_texture(const rhi_ui_texture&) = delete;
        rhi_ui_texture& operator=(const rhi_ui_texture&) = delete;

        rhi_ui_texture(rhi_ui_texture&& other) noexcept;
        rhi_ui_texture& operator=(rhi_ui_texture&& other) noexcept;

        // ===== ui_texture 接口实现 =====

        int get_width() const override;
        int get_height() const override;
        texture_format get_format() const override;

        bool update_data(const void* data, int width, int height, texture_format format) override;
        void* get_native_handle() const override;

        // 获取 OpenGL 纹理 ID（仅 OpenGL 后端有效）
        uint32_t get_gl_texture_id() const;

        // ===== 扩展方法 =====

        bool is_valid() const;
        void set_owns_texture(bool owns);
        const std::string& get_path() const;

        // 获取底层 RHI 纹理（Step 8 RHI 路径创建时非空；纯 GL 纹理为 nullptr）
        rhi::texture* get_rhi_texture() const { return m_rhi_tex.get(); }

        void bind(int slot = 0);
        void unbind(int slot = 0);
        void set_filter(bool linear);
        size_t get_memory_size() const;

    private:
        void destroy();
        bool load_from_file(const std::string& path);
        bool create_from_pixels(const uint8_t* pixels, int width, int height, texture_format format);

        // GL 格式转换（实现位于 .cpp）
        static uint32_t to_gl_format(texture_format format);

        uint32_t m_texture_id;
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
        rhi_backed_ui_texture(std::unique_ptr<rhi::texture> rhi_tex, int width, int height, texture_format fmt);

        ~rhi_backed_ui_texture() override = default;

        rhi_backed_ui_texture(const rhi_backed_ui_texture&) = delete;
        rhi_backed_ui_texture& operator=(const rhi_backed_ui_texture&) = delete;

        int get_width() const override;
        int get_height() const override;
        texture_format get_format() const override;

        bool update_data(const void* data, int width, int height, texture_format fmt) override;
        void* get_native_handle() const override;

        // 获取 OpenGL 纹理 ID（仅 OpenGL 后端有效）
        uint32_t get_gl_texture_id() const;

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
