#pragma once

#include "../../core/ui_context.h"
#include "../../core/ui_device.h"
#include "rhi_ui_renderer.h"
#include "glyph_atlas.h"
#include "../../../../rhi/active_device.h"
#include "../../../../message/print.hpp"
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
    #ifndef NOMINMAX
    #define NOMINMAX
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

    // 共享的系统字体目录列表（跨平台）
    inline std::vector<std::string> get_system_font_directories() {
        std::vector<std::string> dirs;
#ifdef _WIN32
        char fonts_dir[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_FONTS, NULL, 0, fonts_dir))) {
            dirs.push_back(fonts_dir);
        }
        dirs.push_back("C:\\Windows\\Fonts");
#elif defined(__APPLE__)
        dirs.push_back("/System/Library/Fonts");
        dirs.push_back("/System/Library/Fonts/Supplemental");
        dirs.push_back("/Library/Fonts");
        {
            const char* home = getenv("HOME");
            if (home) {
                dirs.push_back(std::string(home) + "/Library/Fonts");
            }
        }
#else
        dirs.push_back("/usr/share/fonts");
        dirs.push_back("/usr/local/share/fonts");
        {
            const char* home = getenv("HOME");
            if (home) {
                dirs.push_back(std::string(home) + "/.fonts");
            }
        }
#endif
        return dirs;
    }

    // 查找系统默认字体路径（跨平台）
    // 优先选择支持中文的字体
    inline bool find_system_default_font(std::string& out_path) {
#ifdef _WIN32
        // 优先使用支持中文的字体：微软雅黑 > 黑体 > 宋体 > 其他
        const char* preferred_win_fonts[] = {
            "msyh.ttc",      // 微软雅黑 - 支持中文
            "msyhbd.ttc",    // 微软雅黑粗体
            "simhei.ttf",    // 黑体 - 支持中文
            "simsun.ttc",    // 宋体 - 支持中文
            "segoeui.ttf",   // Segoe UI - 仅英文
            "arial.ttf",     // Arial - 仅英文
            "consola.ttf",   // Consolas - 仅英文
            "times.ttf",     // Times New Roman - 仅英文
            "tahoma.ttf"     // Tahoma - 仅英文
        };
        // 在所有系统字体目录中查找
        auto dirs = get_system_font_directories();
        for (const auto& dir : dirs) {
            for (const char* name : preferred_win_fonts) {
                std::string path = dir + "\\" + name;
                std::ifstream test(path, std::ios::binary);
                if (test.is_open()) {
                    out_path = path;
                    return true;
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

        // 统一的字体目录获取（平台无关，共享给 find_system_default_font）
        std::vector<std::string> get_font_directories() {
            return get_system_font_directories();
        }

#ifdef _WIN32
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

    /**
     * @brief RHI 字体实现类（基于 stb_truetype）
     * 
     * 字体加载流程：
     * 1. load() → 读取 .ttf 字体文件到内存缓冲
     * 2. 使用 stb_truetype 解析字体元信息（度量、字形映射）
     * 3. get_glyph() → 按需栅格化字形为 OpenGL 纹理
     * 4. 字形纹理由图元对象管理生命周期（set_owns_texture(false)）
     * 
     * @note 已知限制：
     * - 不支持 .ttc 字体集合（TrueType Collection）
     * - 不支持 WOFF/WOFF2 压缩字体格式
     * - 不支持彩色字体（如 Apple Color Emoji）
     * - 不支持可变字体（OpenType Variable Fonts）
     */
    class rhi_ui_font_impl : public ui_font {
    public:
        struct glyph_data {
            // 图集中的位置信息
            atlas_glyph_entry atlas_entry;
            bool in_atlas = false;
            // 遗留 GL 纹理 ID（降级路径，当图集不可用时使用）
            void* legacy_gl_texture_id = nullptr;
            int width = 0;
            int height = 0;
            int x_offset = 0;
            int y_offset = 0;
            int advance_x = 0;
            int advance_y = 0;
        };

        rhi_ui_font_impl()
            : m_font_size(16), m_font_info(nullptr), m_font_buffer(nullptr),
              m_initialized(false), m_atlas(std::make_unique<glyph_atlas>()) {}

        ~rhi_ui_font_impl() override {
            cleanup();
        }

        bool load(const std::string& font_path, int size);
        bool load_from_memory(const void* data, size_t data_size, int font_size);
        bool get_glyph(char32_t codepoint, ui_glyph& glyph) override;
        size measure_text(const std::string& text) override;

        int get_font_size() const override { return m_font_size; }
        int get_line_height() const override { return static_cast<int>(m_font_size * 1.2f); }
        const std::string& get_font_path() const override { return m_font_path; }
        int get_ascent() const override;
        int get_descent() const override;
        void* get_native_handle() const override {
            return static_cast<void*>(m_font_info);
        }

        // 获取字形图集（用于渲染器直接访问）
        glyph_atlas* get_atlas() const { return m_atlas.get(); }
        atlas_texture* get_atlas_texture() const { return m_atlas_texture.get(); }

        // 设置备用字体链（按优先级排列，当前字体 miss 时依次尝试）
        void set_fallback_fonts(std::vector<rhi_ui_font_impl*> fallbacks) {
            m_fallback_fonts = std::move(fallbacks);
        }

        const std::vector<rhi_ui_font_impl*>& get_fallback_fonts() const {
            return m_fallback_fonts;
        }

        // 启用/禁用 SDF 模式（字形纹理使用有符号距离场，支持无损缩放）
        void set_sdf_mode(bool enabled) { m_sdf_mode = enabled; }
        bool get_sdf_mode() const { return m_sdf_mode; }

    private:
        std::string m_font_path;
        int m_font_size;
        stbtt_fontinfo* m_font_info;
        unsigned char* m_font_buffer;
        bool m_initialized;

        std::unordered_map<char32_t, glyph_data> m_glyphs;
        mutable std::mutex m_mutex;

        // 字形图集
        std::unique_ptr<glyph_atlas> m_atlas;
        std::shared_ptr<atlas_texture> m_atlas_texture;

        // 备用字体链
        std::vector<rhi_ui_font_impl*> m_fallback_fonts;

        // SDF 模式
        bool m_sdf_mode = false;

        void cleanup();
        bool load_default_font();
        void find_all_system_fonts(std::vector<std::string>& out_fonts);
        void set_fallback_glyph(char32_t codepoint, ui_glyph& glyph);
        void fill_glyph_from_data(const glyph_data& gd, ui_glyph& glyph);
        void preload_common_glyphs();
        bool rasterize_glyph(char32_t codepoint, glyph_data& gd);

        // 从灰度位图生成 SDF（有符号距离场）
        // spread: 距离场传播范围（像素），越大缩放余量越大
        static std::vector<uint8_t> generate_sdf(
            const uint8_t* alpha_bitmap, int width, int height, int spread = 8);
    };

}