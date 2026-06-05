#include "../../include/UI/Window/backend/rhi/rhi_ui_font_impl.h"

#include <cstring> // memcpy

namespace ui {

// ==================== rhi_ui_font_impl 实现 ====================

bool rhi_ui_font_impl::load(const std::string& font_path, int size) {
    cleanup();

    m_font_size = size;
    m_font_path = font_path;

    if (font_path.empty()) {
        return load_default_font();
    }

    std::ifstream file(font_path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return load_default_font();
    }

    size_t file_size = file.tellg();
    file.seekg(0, std::ios::beg);

    if (file_size == 0) {
        return load_default_font();
    }

    m_font_buffer = new unsigned char[file_size];
    if (!file.read(reinterpret_cast<char*>(m_font_buffer), file_size)) {
        delete[] m_font_buffer;
        m_font_buffer = nullptr;
        return load_default_font();
    }

    m_font_info = new stbtt_fontinfo();
    if (!stbtt_InitFont(m_font_info, m_font_buffer, 0)) {
        delete m_font_info;
        delete[] m_font_buffer;
        m_font_info = nullptr;
        m_font_buffer = nullptr;
        return load_default_font();
    }

    m_initialized = true;
    preload_common_glyphs();
    return true;
}

bool rhi_ui_font_impl::load_from_memory(const void* data, size_t data_size, int font_size) {
    if (!data || data_size == 0) return false;

    cleanup();

    m_font_size = font_size;

    m_font_buffer = new unsigned char[data_size];
    memcpy(m_font_buffer, data, data_size);

    m_font_info = new stbtt_fontinfo();
    if (!stbtt_InitFont(m_font_info, m_font_buffer, 0)) {
        delete m_font_info;
        delete[] m_font_buffer;
        m_font_info = nullptr;
        m_font_buffer = nullptr;
        return false;
    }

    m_initialized = true;
    preload_common_glyphs();
    return true;
}

bool rhi_ui_font_impl::get_glyph(char32_t codepoint, ui_glyph& glyph) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // 未初始化或使用 fallback 位图字体时，返回固定宽度的回退字形
    if (!m_initialized) {
        set_fallback_glyph(codepoint, glyph);
        return true;
    }

    auto it = m_glyphs.find(codepoint);
    if (it != m_glyphs.end()) {
        fill_glyph_from_data(it->second, glyph);
        return true;
    }

    glyph_data gd;
    if (rasterize_glyph(codepoint, gd)) {
        m_glyphs[codepoint] = gd;
        fill_glyph_from_data(gd, glyph);
        return true;
    }

    // 渲染失败，使用回退
    set_fallback_glyph(codepoint, glyph);
    return true;
}

size rhi_ui_font_impl::measure_text(const std::string& text) {
    std::lock_guard<std::mutex> lock(m_mutex);

    if (!m_initialized) {
        // 使用 UTF-8 解码计算实际字符数
        size_t char_count = 0;
        size_t index = 0;
        while (index < text.length()) {
            char32_t cp = utf8_decode_next(text, index);
            if (cp == 0) break;
            char_count++;
        }
        size result = {static_cast<int>(char_count * m_font_size / 2), m_font_size};
        return result;
    }

    int width = 0;
    size_t index = 0;
    while (index < text.length()) {
        char32_t codepoint = utf8_decode_next(text, index);
        if (codepoint == 0) break;

        auto it = m_glyphs.find(codepoint);
        if (it != m_glyphs.end()) {
            width += it->second.advance_x;
        } else {
            float scale = stbtt_ScaleForPixelHeight(m_font_info, static_cast<float>(m_font_size));
            int advance, lsb;
            stbtt_GetCodepointHMetrics(m_font_info, static_cast<int>(codepoint), &advance, &lsb);
            width += static_cast<int>(advance * scale);
        }
    }

    return {width, m_font_size};
}

int rhi_ui_font_impl::get_ascent() const {
    if (!m_initialized || !m_font_info) return m_font_size;
    float scale = stbtt_ScaleForPixelHeight(m_font_info, static_cast<float>(m_font_size));
    int ascent, descent, lineGap;
    stbtt_GetFontVMetrics(m_font_info, &ascent, &descent, &lineGap);
    return static_cast<int>(ascent * scale);
}

int rhi_ui_font_impl::get_descent() const {
    if (!m_initialized || !m_font_info) return 0;
    float scale = stbtt_ScaleForPixelHeight(m_font_info, static_cast<float>(m_font_size));
    int ascent, descent, lineGap;
    stbtt_GetFontVMetrics(m_font_info, &ascent, &descent, &lineGap);
    return static_cast<int>(descent * scale);
}

// ==================== 私有方法 ====================

void rhi_ui_font_impl::cleanup() {
    for (auto& [ch, glyph] : m_glyphs) {
        if (glyph.texture_id != 0) {
            glDeleteTextures(1, &glyph.texture_id);
        }
    }
    m_glyphs.clear();

    if (m_font_info) {
        delete m_font_info;
        m_font_info = nullptr;
    }
    if (m_font_buffer) {
        delete[] m_font_buffer;
        m_font_buffer = nullptr;
    }
    m_initialized = false;
}

// 尝试从系统路径加载默认字体
// 遍历所有候选字体，找到第一个 stbtt 能正确加载的字体
bool rhi_ui_font_impl::load_default_font() {
    std::vector<std::string> candidate_fonts;
    find_all_system_fonts(candidate_fonts);

    for (const auto& font_path : candidate_fonts) {
        std::ifstream file(font_path, std::ios::binary | std::ios::ate);
        if (!file.is_open()) continue;

        size_t file_size = file.tellg();
        if (file_size == 0) continue;

        file.seekg(0, std::ios::beg);

        unsigned char* buffer = new unsigned char[file_size];
        if (!file.read(reinterpret_cast<char*>(buffer), file_size)) {
            delete[] buffer;
            continue;
        }

        stbtt_fontinfo* font_info = new stbtt_fontinfo();
        if (stbtt_InitFont(font_info, buffer, 0)) {
            // 加载成功，清理旧资源并设置新字体
            cleanup();

            m_font_path = font_path;
            m_font_buffer = buffer;
            m_font_info = font_info;
            m_initialized = true;
            preload_common_glyphs();
            return true;
        }

        // 加载失败，释放资源并尝试下一个字体
        delete font_info;
        delete[] buffer;
    }

    // 所有系统字体加载失败，使用内置 fallback 位图字体
    m_font_path = "__builtin_fallback__";
    m_initialized = false;
    return false;
}

// 查找所有可用的系统字体路径
void rhi_ui_font_impl::find_all_system_fonts(std::vector<std::string>& out_fonts) {
#ifdef _WIN32
    char fonts_dir[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_FONTS, NULL, 0, fonts_dir))) {
        // 按优先级排列：优先 .ttf（stbtt 兼容性好），其次 .ttc
        const char* win_fonts[] = {
            "simhei.ttf",    // 黑体 - 支持中文
            "arial.ttf",     // Arial - 通用
            "consola.ttf",   // Consolas - 等宽
            "times.ttf",     // Times New Roman
            "tahoma.ttf",    // Tahoma
            "segoeui.ttf",   // Segoe UI
            "msyh.ttc",      // 微软雅黑 - .ttc 可能不兼容 stbtt
            "simsun.ttc",    // 宋体 - .ttc 可能不兼容 stbtt
        };
        for (const char* name : win_fonts) {
            std::string path = std::string(fonts_dir) + "\\" + name;
            std::ifstream test(path, std::ios::binary);
            if (test.is_open()) {
                out_fonts.push_back(path);
            }
        }
    }
#elif defined(__APPLE__)
    const char* macos_fonts[] = {
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/Library/Fonts/Arial.ttf"
    };
    for (const char* p : macos_fonts) {
        std::ifstream test(p, std::ios::binary);
        if (test.is_open()) {
            out_fonts.push_back(p);
        }
    }
#else
    const char* linux_fonts[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf"
    };
    for (const char* p : linux_fonts) {
        std::ifstream test(p, std::ios::binary);
        if (test.is_open()) {
            out_fonts.push_back(p);
        }
    }
#endif
}

// 为未初始化状态或无法渲染的字形设置回退值
void rhi_ui_font_impl::set_fallback_glyph(char32_t /*codepoint*/, ui_glyph& glyph) {
    glyph.width = m_font_size / 2;
    glyph.height = m_font_size;
    glyph.x_offset = 0;
    glyph.y_offset = 0;
    glyph.advance_x = static_cast<float>(m_font_size / 2);
    glyph.advance_y = 0;
    glyph.texture = nullptr;
}

// 从 glyph_data 填充 ui_glyph
void rhi_ui_font_impl::fill_glyph_from_data(const glyph_data& gd, ui_glyph& glyph) {
    glyph.width = gd.width;
    glyph.height = gd.height;
    glyph.x_offset = gd.x_offset;
    glyph.y_offset = gd.y_offset;
    glyph.advance_x = static_cast<float>(gd.advance_x);
    glyph.advance_y = static_cast<float>(gd.advance_y);
    if (gd.texture_id != 0) {
        auto tex = std::make_shared<rhi_ui_texture>(gd.texture_id, gd.width, gd.height);
        tex->set_owns_texture(false); // 字形纹理由字体对象管理生命周期，wrapper 不拥有所有权
        glyph.texture = tex;
    } else {
        glyph.texture = nullptr;
    }
}

void rhi_ui_font_impl::preload_common_glyphs() {
    if (!m_initialized || !m_font_info) return;

    for (int ch = 32; ch < 127; ++ch) {
        glyph_data gd;
        if (rasterize_glyph(static_cast<char32_t>(ch), gd)) {
            m_glyphs[static_cast<char32_t>(ch)] = gd;
        }
    }
}

bool rhi_ui_font_impl::rasterize_glyph(char32_t codepoint, glyph_data& gd) {
    if (!m_initialized || !m_font_info) return false;

    float scale = stbtt_ScaleForPixelHeight(m_font_info, static_cast<float>(m_font_size));

    int width, height, x_offset, y_offset;
    unsigned char* bitmap = stbtt_GetCodepointBitmap(
        m_font_info,
        0, scale,
        static_cast<int>(codepoint),
        &width, &height,
        &x_offset, &y_offset
    );

    if (!bitmap || width <= 0 || height <= 0) {
        if (bitmap) stbtt_FreeBitmap(bitmap, nullptr);
        return false;
    }

    std::vector<unsigned char> rgba_data(width * height * 4);
    for (int i = 0; i < width * height; ++i) {
        rgba_data[i * 4 + 0] = 255;
        rgba_data[i * 4 + 1] = 255;
        rgba_data[i * 4 + 2] = 255;
        rgba_data[i * 4 + 3] = bitmap[i];
    }

    GLuint texture_id;
    glGenTextures(1, &texture_id);
    glBindTexture(GL_TEXTURE_2D, texture_id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba_data.data());
    glBindTexture(GL_TEXTURE_2D, 0);

    int advance, lsb;
    stbtt_GetCodepointHMetrics(m_font_info, static_cast<int>(codepoint), &advance, &lsb);

    gd.texture_id = texture_id;
    gd.width = width;
    gd.height = height;
    gd.x_offset = x_offset;
    gd.y_offset = y_offset;
    gd.advance_x = static_cast<int>(advance * scale);
    gd.advance_y = 0;

    stbtt_FreeBitmap(bitmap, nullptr);
    return true;
}

} // namespace ui