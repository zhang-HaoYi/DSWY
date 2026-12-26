#pragma once

#include "../../core/ui_renderer.h"
#include "../../core/ui_types.h"
#include "../../../../rhi/resources.h"
#include <memory>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <cstdint>

namespace ui {

    // 图集纹理包装器
    // 封装 glyph_atlas 的纹理，提供 ui_texture 接口
    class atlas_texture : public ui_texture {
    public:
        atlas_texture() = default;
        ~atlas_texture() override = default;

        void set_texture(rhi::texture* tex, int width, int height) {
            m_texture = tex;
            m_width = width;
            m_height = height;
        }

        int get_width() const override { return m_width; }
        int get_height() const override { return m_height; }
        texture_format get_format() const override { return texture_format::rgba8; }

        bool update_data(const void* data, int width, int height, texture_format format) override {
            // 图集纹理不支持直接更新数据
            return false;
        }

        void* get_native_handle() const override {
            return m_texture ? m_texture->get_native_handle() : nullptr;
        }

        rhi::texture* get_rhi_texture() const { return m_texture; }

    private:
        rhi::texture* m_texture = nullptr;
        int m_width = 0;
        int m_height = 0;
    };

    // 字形在图集中的UV坐标
    struct glyph_uv {
        float u0, v0;  // 左上角
        float u1, v1;  // 右下角
    };

    // 字形图集条目
    struct atlas_glyph_entry {
        glyph_uv uv;           // UV坐标
        int x, y;              // 在图集中的像素位置
        int width, height;     // 字形尺寸
        int x_offset, y_offset; // 渲染偏移
        int advance_x;         // 水平推进量
    };

    // 字形图集管理器
    // 使用 shelf packing 算法将多个字形打包到单张纹理中
    // CPU端维护像素缓冲区，脏时整体上传到GPU
    class glyph_atlas {
    public:
        // 图集配置
        struct config {
            int initial_width = 1024;    // 初始图集宽度
            int initial_height = 1024;   // 初始图集高度
            int max_width = 4096;        // 最大图集宽度
            int max_height = 4096;       // 最大图集高度
            int padding = 2;             // 字形间距
            bool allow_growth = true;    // 是否允许图集增长
        };

        explicit glyph_atlas(const config& cfg = config{});
        ~glyph_atlas();

        // 禁止拷贝
        glyph_atlas(const glyph_atlas&) = delete;
        glyph_atlas& operator=(const glyph_atlas&) = delete;

        // 尝试将字形打包到图集
        // pixel_data: RGBA 格式的字形像素数据
        // 成功返回 true，UV 坐标写入 out_entry
        bool pack_glyph(char32_t codepoint, int width, int height,
                        int x_offset, int y_offset, int advance_x,
                        const uint8_t* pixel_data,
                        atlas_glyph_entry& out_entry);

        // 获取已打包字形的UV坐标
        // 不存在返回 nullptr
        const atlas_glyph_entry* get_glyph(char32_t codepoint) const;

        // 获取图集纹理（需要时创建或更新）
        // 返回 RHI 纹理对象
        rhi::texture* get_texture() const { return m_texture.get(); }

        // 获取图集尺寸
        int get_width() const { return m_width; }
        int get_height() const { return m_height; }

        // 获取已使用空间百分比
        float get_usage_ratio() const;

        // 获取已打包字形数量
        size_t get_glyph_count() const { return m_glyph_map.size(); }

        // 清空图集
        void clear();

        // 上传脏数据到 GPU
        // 返回 true 表示有数据被上传
        bool flush_to_gpu();

        // 统一上传所有存活图集的脏数据（每帧调用一次，批量化避免逐字形同步上传）
        static void flush_all_dirty();

        // 获取 CPU 端像素缓冲区（只读）
        const uint8_t* get_pixels() const { return m_pixels.data(); }

    private:
        // Shelf 结构（水平行）
        struct shelf {
            int y;              // shelf 的 Y 坐标
            int height;         // shelf 高度
            int current_x;      // 当前分配位置
            int max_height;     // 该 shelf 中最高的字形
        };

        // 尝试在现有 shelf 中分配空间
        bool try_allocate_in_shelf(int width, int height, int& out_x, int& out_y);

        // 创建新 shelf
        bool create_new_shelf(int width, int height, int& out_x, int& out_y);

        // 增长图集
        bool grow_atlas(int required_width, int required_height);

        // 重建纹理（图集增长后）
        bool rebuild_texture();

        config m_config;
        int m_width;
        int m_height;

        std::vector<shelf> m_shelves;
        std::unordered_map<char32_t, atlas_glyph_entry> m_glyph_map;

        mutable std::mutex m_mutex;
        std::unique_ptr<rhi::texture> m_texture;

        // CPU 端像素缓冲区（RGBA）
        std::vector<uint8_t> m_pixels;
        bool m_dirty = false;
    };

}
