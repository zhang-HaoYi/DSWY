#include "../../../include/UI/Window/backend/rhi/glyph_atlas.h"
#include "../../../include/rhi/device.h"
#include "../../../include/rhi/active_device.h"
#include "../../../include/message/print.hpp"

#include <algorithm>
#include <cstring>

namespace ui {

namespace {
    std::mutex& atlas_registry_mutex() {
        static std::mutex m;
        return m;
    }

    std::vector<glyph_atlas*>& atlas_registry() {
        static std::vector<glyph_atlas*> v;
        return v;
    }
}

glyph_atlas::glyph_atlas(const config& cfg)
    : m_config(cfg), m_width(cfg.initial_width), m_height(cfg.initial_height) {
    // 初始化 CPU 端像素缓冲区（RGBA，4字节/像素）
    m_pixels.resize(m_width * m_height * 4, 0);
    m_shelves.push_back({0, 0, 0, 0});
    {
        std::lock_guard<std::mutex> lock(atlas_registry_mutex());
        atlas_registry().push_back(this);
    }
}

glyph_atlas::~glyph_atlas() {
    std::lock_guard<std::mutex> lock(atlas_registry_mutex());
    auto& reg = atlas_registry();
    reg.erase(std::remove(reg.begin(), reg.end(), this), reg.end());
}

void glyph_atlas::flush_all_dirty() {
    std::vector<glyph_atlas*> snapshot;
    {
        std::lock_guard<std::mutex> lock(atlas_registry_mutex());
        snapshot = atlas_registry();
    }
    for (glyph_atlas* atlas : snapshot) {
        if (atlas) atlas->flush_to_gpu();
    }
}

bool glyph_atlas::pack_glyph(char32_t codepoint, int width, int height,
                             int x_offset, int y_offset, int advance_x,
                             const uint8_t* pixel_data,
                             atlas_glyph_entry& out_entry) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // 检查是否已存在
    auto it = m_glyph_map.find(codepoint);
    if (it != m_glyph_map.end()) {
        out_entry = it->second;
        return true;
    }

    // 添加 padding
    int padded_width = width + m_config.padding;
    int padded_height = height + m_config.padding;

    // 尝试分配空间
    int x, y;
    if (!try_allocate_in_shelf(padded_width, padded_height, x, y)) {
        // 尝试创建新 shelf
        if (!create_new_shelf(padded_width, padded_height, x, y)) {
            // 尝试增长图集
            if (m_config.allow_growth) {
                if (!grow_atlas(padded_width, padded_height)) {
                    return false;
                }
                // 重新尝试创建 shelf
                if (!create_new_shelf(padded_width, padded_height, x, y)) {
                    return false;
                }
            } else {
                return false;
            }
        }
    }

    // 计算 UV 坐标
    glyph_uv uv;
    uv.u0 = static_cast<float>(x) / m_width;
    uv.v0 = static_cast<float>(y) / m_height;
    uv.u1 = static_cast<float>(x + width) / m_width;
    uv.v1 = static_cast<float>(y + height) / m_height;

    // 填充条目
    out_entry.uv = uv;
    out_entry.x = x;
    out_entry.y = y;
    out_entry.width = width;
    out_entry.height = height;
    out_entry.x_offset = x_offset;
    out_entry.y_offset = y_offset;
    out_entry.advance_x = advance_x;

    // 拷贝像素数据到 CPU 缓冲区
    if (pixel_data) {
        for (int row = 0; row < height; ++row) {
            const uint8_t* src = pixel_data + row * width * 4;
            uint8_t* dst = m_pixels.data() + ((y + row) * m_width + x) * 4;
            std::memcpy(dst, src, width * 4);
        }
        m_dirty = true;
    }

    // 存储到 map
    m_glyph_map[codepoint] = out_entry;

    return true;
}

const atlas_glyph_entry* glyph_atlas::get_glyph(char32_t codepoint) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_glyph_map.find(codepoint);
    return (it != m_glyph_map.end()) ? &it->second : nullptr;
}

float glyph_atlas::get_usage_ratio() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_width == 0 || m_height == 0) return 0.0f;

    size_t used_pixels = 0;
    for (const auto& entry : m_glyph_map) {
        used_pixels += static_cast<size_t>(entry.second.width) * entry.second.height;
    }

    return static_cast<float>(used_pixels) / static_cast<float>(m_width * m_height);
}

void glyph_atlas::clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_glyph_map.clear();
    m_shelves.clear();
    m_shelves.push_back({0, 0, 0, 0});
    m_texture.reset();
    m_pixels.clear();
    m_pixels.resize(m_width * m_height * 4, 0);
    m_dirty = false;
}

bool glyph_atlas::flush_to_gpu() {
    std::lock_guard<std::mutex> lock(m_mutex);

    if (!m_dirty) return false;

    auto* dev = rhi::get_active_device();
    if (!dev) {
        print(MES::_err, "<GlyphAtlas> flush_to_gpu: 无活动 RHI 设备");
        return false;
    }

    // 图集增长后尺寸变化：旧纹理延迟到此处替换（打包期不释放，避免在途引用悬空）
    if (m_texture) {
        const rhi::extents3d ext = m_texture->get_extents();
        if (ext.width != static_cast<uint32_t>(m_width) ||
            ext.height != static_cast<uint32_t>(m_height)) {
            m_texture.reset();
        }
    }

    // 如果纹理不存在或尺寸不匹配，创建新纹理
    if (!m_texture) {
        m_texture = dev->create_texture(
            rhi::texture_type::texture_2d,
            rhi::texture_format::r8g8b8a8_unorm,
            rhi::extents3d{static_cast<uint32_t>(m_width), static_cast<uint32_t>(m_height), 1},
            1, 1,
            rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst
        );
        if (!m_texture) {
            print(MES::_err, "<GlyphAtlas> flush_to_gpu: 创建纹理失败 (设备后端=" +
                  std::to_string(static_cast<int>(dev->get_backend_type())) + ")");
            return false;
        }
    }

    // 上传整个纹理
    m_texture->upload_data(m_pixels.data());
    m_dirty = false;
    {
        size_t nz_alpha = 0;
        for (size_t i = 3; i < m_pixels.size(); i += 4) if (m_pixels[i] > 0) ++nz_alpha;
        print(MES::_inf, "<GlyphAtlas> flush_to_gpu: " +
              std::to_string(m_width) + "x" + std::to_string(m_height) +
              " 字形数=" + std::to_string(m_glyph_map.size()) +
              " 非零alpha像素=" + std::to_string(nz_alpha));
    }
    return true;
}

bool glyph_atlas::try_allocate_in_shelf(int width, int height, int& out_x, int& out_y) {
    for (auto& shelf : m_shelves) {
        if (shelf.current_x + width <= m_width && height <= shelf.max_height) {
            out_x = shelf.current_x;
            out_y = shelf.y;
            shelf.current_x += width;
            if (height > shelf.max_height) {
                shelf.max_height = height;
            }
            return true;
        }
    }
    return false;
}

bool glyph_atlas::create_new_shelf(int width, int height, int& out_x, int& out_y) {
    if (m_shelves.empty()) {
        m_shelves.push_back({0, height, width, height});
        out_x = 0;
        out_y = 0;
        return true;
    }

    const auto& last_shelf = m_shelves.back();
    int new_y = last_shelf.y + last_shelf.max_height;

    if (new_y + height > m_height) {
        return false;
    }

    shelf new_shelf;
    new_shelf.y = new_y;
    new_shelf.height = height;
    new_shelf.current_x = width;
    new_shelf.max_height = height;
    m_shelves.push_back(new_shelf);

    out_x = 0;
    out_y = new_y;
    return true;
}

bool glyph_atlas::grow_atlas(int required_width, int required_height) {
    int new_width = std::max(m_width * 2, required_width);
    int new_height = std::max(m_height * 2, required_height);

    new_width = std::min(new_width, m_config.max_width);
    new_height = std::min(new_height, m_config.max_height);

    if (new_width < required_width || new_height < required_height) {
        return false;
    }

    // 分配新的像素缓冲区
    std::vector<uint8_t> new_pixels(new_width * new_height * 4, 0);

    // 拷贝旧数据
    for (int y = 0; y < m_height; ++y) {
        const uint8_t* src = m_pixels.data() + y * m_width * 4;
        uint8_t* dst = new_pixels.data() + y * new_width * 4;
        std::memcpy(dst, src, m_width * 4);
    }

    // 更新尺寸和缓冲区
    m_width = new_width;
    m_height = new_height;
    m_pixels = std::move(new_pixels);

    // 重建 shelf
    m_shelves.clear();
    m_shelves.push_back({0, 0, 0, 0});

    // 重新计算所有字形的 UV 坐标
    for (auto& [codepoint, entry] : m_glyph_map) {
        entry.uv.u0 = static_cast<float>(entry.x) / m_width;
        entry.uv.v0 = static_cast<float>(entry.y) / m_height;
        entry.uv.u1 = static_cast<float>(entry.x + entry.width) / m_width;
        entry.uv.v1 = static_cast<float>(entry.y + entry.height) / m_height;
    }

    // 旧纹理在下次 flush_to_gpu 时按尺寸不匹配替换（打包期不释放，避免在途引用悬空）
    m_dirty = true;

    return true;
}

} // namespace ui
