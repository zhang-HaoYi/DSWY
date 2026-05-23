#pragma once

#include "../../core/ui_context.h"
#include "../../core/ui_device.h"
#include "rhi_ui_renderer.h"
#include <GL/glew.h>
#include <memory>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <sstream>
#include <mutex>
#include <stb_truetype.h>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #include <Windows.h>
    #include <ShlObj.h>
#else
    #include <dirent.h>
    #include <sys/stat.h>
    #include <cstdlib>
#endif
#include <algorithm>

namespace ui {

    // 内联的内置 fallback 字体数据（基础 ASCII 位图字体，仅用于无法加载任何系统字体时的回退显示）
    // 提供最基本的 ASCII 字符渲染能力
    static const unsigned char g_fallback_bitmap_font[] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x18, 0x3C, 0x3C, 0x18, 0x18, 0x00, 0x18, 0x00,
        0x6C, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x6C, 0x6C, 0xFE, 0x6C, 0xFE, 0x6C, 0x6C, 0x00,
        0x18, 0x3E, 0x60, 0x3C, 0x06, 0x7C, 0x18, 0x00,
        0x00, 0xC6, 0xCC, 0x18, 0x30, 0x66, 0xC6, 0x00,
        0x38, 0x6C, 0x38, 0x76, 0xDC, 0xCC, 0x76, 0x00,
        0x18, 0x18, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x0C, 0x18, 0x30, 0x30, 0x30, 0x18, 0x0C, 0x00,
        0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x18, 0x30, 0x00,
        0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00,
        0x00, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x30,
        0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00,
        0x06, 0x0C, 0x18, 0x30, 0x60, 0xC0, 0x80, 0x00,
        0x7C, 0xC6, 0xCE, 0xDE, 0xF6, 0xE6, 0x7C, 0x00,
        0x18, 0x38, 0x78, 0x18, 0x18, 0x18, 0x7E, 0x00,
        0x7C, 0xC6, 0x06, 0x1C, 0x30, 0x60, 0xFE, 0x00,
        0x7C, 0xC6, 0x06, 0x3C, 0x06, 0xC6, 0x7C, 0x00,
        0x1C, 0x3C, 0x6C, 0xCC, 0xFE, 0x0C, 0x1E, 0x00,
        0xFE, 0xC0, 0xFC, 0x06, 0x06, 0xC6, 0x7C, 0x00,
        0x38, 0x60, 0xC0, 0xFC, 0xC6, 0xC6, 0x7C, 0x00,
        0xFE, 0xC6, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x00,
        0x7C, 0xC6, 0xC6, 0x7C, 0xC6, 0xC6, 0x7C, 0x00,
        0x7C, 0xC6, 0xC6, 0x7E, 0x06, 0x0C, 0x78, 0x00,
        0x00, 0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00,
        0x00, 0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x30,
        0x0C, 0x18, 0x30, 0x60, 0x30, 0x18, 0x0C, 0x00,
        0x00, 0x00, 0x7E, 0x00, 0x7E, 0x00, 0x00, 0x00,
        0x60, 0x30, 0x18, 0x0C, 0x18, 0x30, 0x60, 0x00,
        0x7C, 0xC6, 0x0C, 0x18, 0x18, 0x00, 0x18, 0x00
    };
    static const int g_fallback_glyph_w = 8;
    static const int g_fallback_glyph_h = 8;

    // 查找系统默认字体路径（跨平台）
    // 优先选择支持中文的字体
    inline bool find_system_default_font(std::string& out_path) {
#ifdef _WIN32
        // 使用 SHGetFolderPath 获取 Windows 字体目录
        char fonts_dir[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_FONTS, NULL, 0, fonts_dir))) {
            // 优先使用支持中文的字体：微软雅黑 > 宋体 > 其他
            const char* win_fonts[] = {
                "msyh.ttc",      // 微软雅黑 - 支持中文
                "simhei.ttf",    // 黑体 - 支持中文
                "simsun.ttc",    // 宋体 - 支持中文
                "segoeui.ttf",   // Segoe UI - 仅英文
                "arial.ttf",     // Arial - 仅英文
                "consola.ttf",   // Consolas - 仅英文
                "times.ttf",     // Times New Roman - 仅英文
                "tahoma.ttf"     // Tahoma - 仅英文
            };
            for (const char* name : win_fonts) {
                std::string path = std::string(fonts_dir) + "\\" + name;
                std::ifstream test(path, std::ios::binary);
                if (test.is_open()) {
                    out_path = path;
                    return true;
                }
            }
        }
        // 回退到硬编码路径
        const char* fallback_paths[] = {
            "C:\\Windows\\Fonts\\msyh.ttc",
            "C:\\Windows\\Fonts\\simhei.ttf",
            "C:\\Windows\\Fonts\\simsun.ttc",
            "C:\\Windows\\Fonts\\segoeui.ttf",
            "C:\\Windows\\Fonts\\arial.ttf"
        };
        for (const char* p : fallback_paths) {
            std::ifstream test(p, std::ios::binary);
            if (test.is_open()) {
                out_path = p;
                return true;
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
                out_path = p;
                return true;
            }
        }
#else
        // Linux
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
                out_path = p;
                return true;
            }
        }
#endif
        return false;
    }

    // 字体元信息结构
    struct font_info {
        std::string name;
        std::string path;
        bool is_bold = false;
        bool is_italic = false;
    };

    // 系统字体扫描器 - 递归扫描系统字体目录，发现所有可用字体
    class system_font_scanner {
    public:
        static system_font_scanner& instance() {
            static system_font_scanner scanner;
            return scanner;
        }

        // 扫描所有系统字体目录
        void scan() {
            if (m_scanned) return;

            std::vector<std::string> dirs = get_font_directories();
            for (const auto& dir : dirs) {
                scan_directory(dir);
            }

            m_scanned = true;
            print(MES::_inf, "<FontScanner> 发现 " + std::to_string(m_fonts.size()) + " 个字体文件");
        }

        // 获取所有已扫描的字体
        const std::vector<font_info>& get_fonts() {
            scan();
            return m_fonts;
        }

        // 按名称查找字体
        bool find_font(const std::string& name, font_info& result) {
            scan();
            for (const auto& f : m_fonts) {
                if (f.name == name) {
                    result = f;
                    return true;
                }
            }
            return false;
        }

        // 获取字体数量
        size_t get_font_count() {
            scan();
            return m_fonts.size();
        }

        // 重新扫描
        void rescan() {
            m_scanned = false;
            m_fonts.clear();
            scan();
        }

    private:
        system_font_scanner() = default;

        static bool is_font_file(const std::string& filename) {
            auto pos = filename.rfind('.');
            if (pos == std::string::npos) return false;
            std::string ext = filename.substr(pos);
            for (auto& c : ext) c = static_cast<char>(std::tolower(c));
            return ext == ".ttf" || ext == ".ttc" || ext == ".otf" ||
                   ext == ".woff" || ext == ".woff2";
        }

        static std::string extract_font_name(const std::string& filename) {
            auto pos = filename.rfind('\\');
            if (pos == std::string::npos) pos = filename.rfind('/');
            std::string name = (pos != std::string::npos) ? filename.substr(pos + 1) : filename;
            auto dot = name.rfind('.');
            if (dot != std::string::npos) name = name.substr(0, dot);
            return name;
        }

#ifdef _WIN32
        std::vector<std::string> get_font_directories() {
            std::vector<std::string> dirs;

            char fonts_dir[MAX_PATH];
            if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_FONTS, NULL, 0, fonts_dir))) {
                dirs.push_back(fonts_dir);
            }

            dirs.push_back("C:\\Windows\\Fonts");
            return dirs;
        }

        void scan_directory(const std::string& dir) {
            WIN32_FIND_DATAA find_data;
            std::string pattern = dir + "\\*";
            HANDLE h_find = FindFirstFileA(pattern.c_str(), &find_data);

            if (h_find == INVALID_HANDLE_VALUE) return;

            do {
                std::string name = find_data.cFileName;
                if (find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    if (name != "." && name != "..") {
                        scan_directory(dir + "\\" + name);
                    }
                } else if (is_font_file(name)) {
                    font_info fi;
                    fi.name = extract_font_name(name);
                    fi.path = dir + "\\" + name;
                    fi.is_bold = (name.find("Bold") != std::string::npos ||
                                  name.find("bold") != std::string::npos);
                    fi.is_italic = (name.find("Italic") != std::string::npos ||
                                    name.find("italic") != std::string::npos);
                    m_fonts.push_back(std::move(fi));
                }
            } while (FindNextFileA(h_find, &find_data));

            FindClose(h_find);
        }
#else
        std::vector<std::string> get_font_directories() {
            std::vector<std::string> dirs = {
                "/usr/share/fonts",
                "/usr/local/share/fonts",
                "/System/Library/Fonts",
                "/System/Library/Fonts/Supplemental",
                "/Library/Fonts",
                std::string(getenv("HOME") ? getenv("HOME") : "") + "/.fonts"
            };
            return dirs;
        }

        void scan_directory(const std::string& dir) {
            DIR* d = opendir(dir.c_str());
            if (!d) return;

            struct dirent* entry;
            while ((entry = readdir(d)) != nullptr) {
                std::string name = entry->d_name;
                if (name == "." || name == "..") continue;

                std::string full_path = dir + "/" + name;

                struct stat stat_buf;
                if (stat(full_path.c_str(), &stat_buf) != 0) continue;

                if (S_ISDIR(stat_buf.st_mode)) {
                    scan_directory(full_path);
                } else if (S_ISREG(stat_buf.st_mode) && is_font_file(name)) {
                    font_info fi;
                    fi.name = extract_font_name(name);
                    fi.path = full_path;
                    fi.is_bold = (name.find("Bold") != std::string::npos ||
                                  name.find("bold") != std::string::npos);
                    fi.is_italic = (name.find("Italic") != std::string::npos ||
                                    name.find("italic") != std::string::npos);
                    m_fonts.push_back(std::move(fi));
                }
            }

            closedir(d);
        }
#endif

        bool m_scanned = false;
        std::vector<font_info> m_fonts;
    };

    // 便捷访问函数
    inline const std::vector<font_info>& get_system_fonts() {
        return system_font_scanner::instance().get_fonts();
    }

    inline bool find_system_font(const std::string& name, font_info& result) {
        return system_font_scanner::instance().find_font(name, result);
    }

    class rhi_ui_font_impl : public ui_font {
    public:
        struct glyph_data {
            GLuint texture_id = 0;
            int width = 0;
            int height = 0;
            int x_offset = 0;
            int y_offset = 0;
            int advance_x = 0;
            int advance_y = 0;
        };

        rhi_ui_font_impl() 
            : m_font_size(16), m_font_info(nullptr), m_font_buffer(nullptr), 
              m_initialized(false), m_atlas_width(512), m_atlas_height(512) {}

        ~rhi_ui_font_impl() override {
            cleanup();
        }

        bool load(const std::string& font_path, int size) {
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

        bool load_from_memory(const void* data, size_t data_size, int font_size) {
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

        bool get_glyph(char32_t codepoint, ui_glyph& glyph) override {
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

        size measure_text(const std::string& text) override {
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

        int get_font_size() const override { return m_font_size; }
        int get_line_height() const override { return static_cast<int>(m_font_size * 1.2f); }
        const std::string& get_font_path() const override { return m_font_path; }
        
        int get_ascent() const override {
            if (!m_initialized || !m_font_info) return m_font_size;
            float scale = stbtt_ScaleForPixelHeight(m_font_info, static_cast<float>(m_font_size));
            int ascent, descent, lineGap;
            stbtt_GetFontVMetrics(m_font_info, &ascent, &descent, &lineGap);
            return static_cast<int>(ascent * scale);
        }
        
        int get_descent() const override {
            if (!m_initialized || !m_font_info) return 0;
            float scale = stbtt_ScaleForPixelHeight(m_font_info, static_cast<float>(m_font_size));
            int ascent, descent, lineGap;
            stbtt_GetFontVMetrics(m_font_info, &ascent, &descent, &lineGap);
            return static_cast<int>(descent * scale);
        }

    private:
        std::string m_font_path;
        int m_font_size;
        stbtt_fontinfo* m_font_info;
        unsigned char* m_font_buffer;
        bool m_initialized;
        
        int m_atlas_width;
        int m_atlas_height;
        
        std::unordered_map<char32_t, glyph_data> m_glyphs;
        mutable std::mutex m_mutex;

        void cleanup() {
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
        bool load_default_font() {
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
        void find_all_system_fonts(std::vector<std::string>& out_fonts) {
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
        void set_fallback_glyph(char32_t /*codepoint*/, ui_glyph& glyph) {
            glyph.width = m_font_size / 2;
            glyph.height = m_font_size;
            glyph.x_offset = 0;
            glyph.y_offset = 0;
            glyph.advance_x = static_cast<float>(m_font_size / 2);
            glyph.advance_y = 0;
            glyph.texture = nullptr;
        }

        // 从 glyph_data 填充 ui_glyph
        void fill_glyph_from_data(const glyph_data& gd, ui_glyph& glyph) {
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

        void preload_common_glyphs() {
            if (!m_initialized || !m_font_info) return;

            for (int ch = 32; ch < 127; ++ch) {
                glyph_data gd;
                if (rasterize_glyph(static_cast<char32_t>(ch), gd)) {
                    m_glyphs[static_cast<char32_t>(ch)] = gd;
                }
            }
        }

        bool rasterize_glyph(char32_t codepoint, glyph_data& gd) {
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
    };

}
