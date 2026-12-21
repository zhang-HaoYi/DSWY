#include "../../include/UI/Window/backend/rhi/rhi_ui_font_impl.h"
#include "../../include/rhi/active_device.h"
#include "../../include/rhi/device.h"
#include "../../include/rhi/resources.h"
#include "../../include/message/print.hpp"
#include "../../include/rhi/opengl/gl_submit_executor.h"

#include <cassert>

#include <GL/glew.h>
#include <cstring> // memcpy

namespace ui {

// T4/F1 同线程自证（C8）：字形纹理创建/删除由窗口线程（GL context owner）驱动，
// 下列裸 GL 调用与 owner 同线程，调用结构保持不变。只在开启执行器且有 owner 时断言；
// 关闭态（RHI_GL_SUBMIT_EXECUTOR=0）或无 owner 时不断言，保持旧路径逐位一致（C3）。
static void assert_ui_gl_owner_thread() {
    auto& ex = rhi::opengl::gl_submit_executor::instance();
    if (ex.enabled() && ex.has_owner() && !ex.is_owner_thread()) {
        print(MES::_err, "<UI_RHI> F1 契约破坏：字形纹理入口不在 GL owner 线程");
        assert(false && "UI GL 入口必须运行在 GL owner 线程");
    }
}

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
        m_glyphs[codepoint] = std::move(gd);
        fill_glyph_from_data(m_glyphs[codepoint], glyph);
        return true;
    }

    // 渲染失败，尝试备用字体链
    for (auto* fallback : m_fallback_fonts) {
        if (fallback && fallback != this) {
            ui_glyph fb_glyph;
            if (fallback->get_glyph(codepoint, fb_glyph) && fb_glyph.texture) {
                glyph = fb_glyph;
                return true;
            }
        }
    }

    // 所有字体均无此字形，使用占位回退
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
            // 尝试备用字体获取宽度
            bool found = false;
            for (auto* fallback : m_fallback_fonts) {
                if (fallback && fallback != this) {
                    ui_glyph fb_glyph;
                    if (fallback->get_glyph(codepoint, fb_glyph)) {
                        width += static_cast<int>(fb_glyph.advance_x);
                        found = true;
                        break;
                    }
                }
            }
            if (found) continue;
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
    assert_ui_gl_owner_thread();  // F1：legacy GL 纹理删除与 owner 同线程
    // 仅在 GL 后端（或无设备）下删除 legacy GL 纹理；
    // DX12 无当前 GL 上下文，调用 glDeleteTextures 属未定义行为。
    auto* active_dev = rhi::get_active_device();
    const bool gl_available = !active_dev ||
        active_dev->get_backend_type() == rhi::backend_type::opengl;

    if (gl_available) {
        for (auto& [ch, glyph] : m_glyphs) {
            if (glyph.legacy_gl_texture_id != nullptr) {
                GLuint tex_id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(glyph.legacy_gl_texture_id));
                glDeleteTextures(1, &tex_id);
                glyph.legacy_gl_texture_id = nullptr;
            }
        }
    }
    m_glyphs.clear();

    // 清理图集
    if (m_atlas) {
        m_atlas->clear();
    }
    m_atlas_texture.reset();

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
    
    // 图集路径仅在 DX12（无 GL 上下文，legacy 分支不可用）下启用；
    // GL 保持既有 legacy per-glyph 纹理路径（已验证稳定），行为不变。
    auto* active_dev = rhi::get_active_device();
    const bool is_dx = active_dev &&
        active_dev->get_backend_type() == rhi::backend_type::directx12;

    static bool s_glyph_logged = false;
    if (!s_glyph_logged) {
        s_glyph_logged = true;
        print(MES::_inf, "<RHI_Font> fill_glyph 首次: is_dx=" +
              std::to_string(static_cast<int>(is_dx)) + " in_atlas=" +
              std::to_string(static_cast<int>(gd.in_atlas)) + " atlas=" +
              std::to_string(static_cast<int>(m_atlas != nullptr)) + " legacy=" +
              std::to_string(static_cast<int>(gd.legacy_gl_texture_id != nullptr)) +
              " active_dev=" + std::to_string(static_cast<int>(active_dev != nullptr)));
    }

    // 优先使用图集纹理
    if (gd.in_atlas && m_atlas && is_dx) {
        // 惰性创建图集包装器（旧实现从未赋值 m_atlas_texture；DX 下 legacy GL
        // 分支不可用，故此处启用图集路径承载字形）
        if (!m_atlas_texture) {
            m_atlas_texture = std::make_shared<atlas_texture>();
        }
        // 确保图集纹理已上传到 GPU
        m_atlas->flush_to_gpu();

        // 设置图集纹理
        m_atlas_texture->set_texture(m_atlas->get_texture(), m_atlas->get_width(), m_atlas->get_height());
        glyph.texture = m_atlas_texture;

        // 设置UV坐标
        glyph.uv_u0 = gd.atlas_entry.uv.u0;
        glyph.uv_v0 = gd.atlas_entry.uv.v0;
        glyph.uv_u1 = gd.atlas_entry.uv.u1;
        glyph.uv_v1 = gd.atlas_entry.uv.v1;
        glyph.use_atlas_uv = true;
    } else if (gd.legacy_gl_texture_id != nullptr) {
        // 降级路径：使用遗留 GL 纹理
        GLuint tex_id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(gd.legacy_gl_texture_id));
        auto tex = std::make_shared<rhi_ui_texture>(tex_id, gd.width, gd.height);
        tex->set_owns_texture(false);
        glyph.texture = tex;
        glyph.use_atlas_uv = false;
    } else {
        glyph.texture = nullptr;
        glyph.use_atlas_uv = false;
    }
}

void rhi_ui_font_impl::preload_common_glyphs() {
    if (!m_initialized || !m_font_info) return;

    for (int ch = 32; ch < 127; ++ch) {
        glyph_data gd;
        if (rasterize_glyph(static_cast<char32_t>(ch), gd)) {
            m_glyphs[static_cast<char32_t>(ch)] = std::move(gd);
        }
    }
}

bool rhi_ui_font_impl::rasterize_glyph(char32_t codepoint, glyph_data& gd) {
    assert_ui_gl_owner_thread();  // F1：per-glyph 纹理创建的裸 GL 调用与 owner 同线程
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

    // SDF 模式：从灰度位图生成有符号距离场
    std::vector<unsigned char> rgba_data(width * height * 4);
    if (m_sdf_mode) {
        constexpr int kSpread = 8;
        std::vector<uint8_t> sdf = generate_sdf(bitmap, width, height, kSpread);
        // SDF 数据存入 alpha 通道，RGB 设为白色
        for (int i = 0; i < width * height; ++i) {
            rgba_data[i * 4 + 0] = 255;
            rgba_data[i * 4 + 1] = 255;
            rgba_data[i * 4 + 2] = 255;
            rgba_data[i * 4 + 3] = sdf[i];
        }
    } else {
        // 标准模式：将单通道灰度数据转换为 RGBA（白字 + alpha 通道）
        for (int i = 0; i < width * height; ++i) {
            rgba_data[i * 4 + 0] = 255;
            rgba_data[i * 4 + 1] = 255;
            rgba_data[i * 4 + 2] = 255;
            rgba_data[i * 4 + 3] = bitmap[i];
        }
    }

    // 获取字形度量
    int advance, lsb;
    stbtt_GetCodepointHMetrics(m_font_info, static_cast<int>(codepoint), &advance, &lsb);

    auto* active_dev = rhi::get_active_device();
    const bool is_dx = active_dev &&
        active_dev->get_backend_type() == rhi::backend_type::directx12;
    const bool gl_available = !active_dev ||
        active_dev->get_backend_type() == rhi::backend_type::opengl;

    if (is_dx) {
        // DX12：打包到图集（优先路径）
        atlas_glyph_entry atlas_entry;
        if (m_atlas && m_atlas->pack_glyph(codepoint, width, height, x_offset, y_offset,
                                            static_cast<int>(advance * scale),
                                            rgba_data.data(), atlas_entry)) {
            gd.in_atlas = true;
            gd.atlas_entry = atlas_entry;
        }
        // pack_glyph 失败时 in_atlas 保持 false，DX12 无 GL 上下文无法降级，
        // 该字形 texture 为空，渲染时自然跳过。
    } else {
        // OpenGL 或无设备（preload 阶段）：仅在 GL 上下文可用时创建 per-glyph 纹理。
        // 无设备时跳过 GPU 纹理创建，仅保留 CPU 端 glyph_data（度量信息），
        // 待设备注入后首次 get_glyph 时通过图集路径重建纹理。
        gd.in_atlas = false;
        if (gl_available) {
            GLuint texture_id;
            glGenTextures(1, &texture_id);
            glBindTexture(GL_TEXTURE_2D, texture_id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba_data.data());
            glBindTexture(GL_TEXTURE_2D, 0);
            gd.legacy_gl_texture_id = reinterpret_cast<void*>(static_cast<uintptr_t>(texture_id));
        }
    }

    gd.width = width;
    gd.height = height;
    gd.x_offset = x_offset;
    gd.y_offset = y_offset;
    gd.advance_x = static_cast<int>(advance * scale);
    gd.advance_y = 0;

    stbtt_FreeBitmap(bitmap, nullptr);
    return true;
}

// 从灰度 alpha 位图生成 SDF（有符号距离场）
// 使用 8-邻域距离传播算法（简化版 Jump Flooding）
// 返回值：每个像素的 SDF 值（0=边缘内部，255=远离边缘外部）
std::vector<uint8_t> rhi_ui_font_impl::generate_sdf(
    const uint8_t* alpha_bitmap, int width, int height, int spread)
{
    const int total = width * height;
    std::vector<uint8_t> sdf(total);

    // 初始化：边缘像素 = 0，内部 = 0，外部 = 255
    // 先二值化 alpha（阈值 128）
    std::vector<bool> inside(total);
    for (int i = 0; i < total; ++i) {
        inside[i] = (alpha_bitmap[i] > 128);
    }

    // 为每个像素找到最近的边缘像素（8-邻域 BFS 近似）
    // 使用两遍扫描（前向+后向）近似距离场
    constexpr int kMaxDist = 1000;
    std::vector<int> dist_pos(total, kMaxDist); // 到最近正边缘的距离
    std::vector<int> dist_neg(total, kMaxDist); // 到最近负边缘的距离

    // 前向扫描（左上→右下）
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int idx = y * width + x;
            if (inside[idx]) {
                dist_pos[idx] = 0;
            } else {
                dist_neg[idx] = 0;
            }

            // 检查 8 个邻居中已处理的（左、上、左上、右上）
            int neighbors[4][2] = {{-1, 0}, {0, -1}, {-1, -1}, {1, -1}};
            for (auto& [dx, dy] : neighbors) {
                int nx = x + dx, ny = y + dy;
                if (nx < 0 || nx >= width || ny < 0 || ny >= height) continue;
                int nidx = ny * width + nx;
                int d = (dx * dx + dy * dy == 2) ? 14 : 10; // 对角线≈1.414*10，直角=10
                if (inside[idx]) {
                    dist_pos[idx] = (std::min)(dist_pos[idx], dist_pos[nidx] + d);
                } else {
                    dist_neg[idx] = (std::min)(dist_neg[idx], dist_neg[nidx] + d);
                }
            }
        }
    }

    // 后向扫描（右下→左上）
    for (int y = height - 1; y >= 0; --y) {
        for (int x = width - 1; x >= 0; --x) {
            int idx = y * width + x;
            int neighbors[4][2] = {{1, 0}, {0, 1}, {1, 1}, {-1, 1}};
            for (auto& [dx, dy] : neighbors) {
                int nx = x + dx, ny = y + dy;
                if (nx < 0 || nx >= width || ny < 0 || ny >= height) continue;
                int nidx = ny * width + nx;
                int d = (dx * dx + dy * dy == 2) ? 14 : 10;
                if (inside[idx]) {
                    dist_pos[idx] = (std::min)(dist_pos[idx], dist_pos[nidx] + d);
                } else {
                    dist_neg[idx] = (std::min)(dist_neg[idx], dist_neg[nidx] + d);
                }
            }
        }
    }

    // 合成 SDF：内部为正距离，外部为负距离
    // 归一化到 [0, 255]，0.5 处为边缘
    float max_dist = static_cast<float>(spread) * 10.0f; // 10 = 1.0 的整数表示
    for (int i = 0; i < total; ++i) {
        float dist;
        if (inside[i]) {
            // 内部：距离从边缘(0.5)到中心(1.0)
            dist = 0.5f + static_cast<float>(dist_pos[i]) / max_dist * 0.5f;
        } else {
            // 外部：距离从边缘(0.5)到远处(0.0)
            dist = 0.5f - static_cast<float>(dist_neg[i]) / max_dist * 0.5f;
        }
        // clamp 到 [0, 1]
        dist = (std::max)(0.0f, (std::min)(1.0f, dist));
        sdf[i] = static_cast<uint8_t>(dist * 255.0f + 0.5f);
    }

    return sdf;
}

} // namespace ui