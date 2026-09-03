#pragma once

#include "../../core/ui_device.h"
#include "sdl2_renderer.h"
#include "sdl2_texture.h"
#include "sdl2_font.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <atomic>
#include <memory>
#include <unordered_map>
#include <fstream>
#include <vector>
#include <cstdio>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
    #define NOMINMAX
    #endif
    #include <Windows.h>
    #include <ShlObj.h>
#endif

namespace ui {

    class sdl2_device : public ui_device {
    public:
        explicit sdl2_device(SDL_Renderer* renderer)
            : m_renderer(renderer) {
            if (!m_renderer) {
                throw ui_error("Cannot create sdl2_device from null SDL_Renderer");
            }
            m_ui_renderer = std::make_unique<sdl2_renderer>(renderer);
        }

        ~sdl2_device() override = default;

        std::unique_ptr<ui_texture> create_texture(int width, int height, texture_format format) override {
            return std::make_unique<sdl2_texture>(m_renderer, width, height, format);
        }

        std::unique_ptr<ui_texture> load_texture(const std::string& path) override {
            SDL_Surface* surface = IMG_Load(path.c_str());
            if (!surface) {
                throw ui_error("Failed to load texture: " + path + " - " + IMG_GetError());
            }

            SDL_Texture* texture = SDL_CreateTextureFromSurface(m_renderer, surface);
            int width = surface->w;
            int height = surface->h;
            SDL_FreeSurface(surface);

            if (!texture) {
                throw ui_error("Failed to create texture from surface: " + std::string(SDL_GetError()));
            }

            // 显式设置混合模式，确保透明度效果正常工作
            SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);

            m_stats->texture_count++;
            m_stats->memory_usage += static_cast<size_t>(width) * height * 4;

            auto result = std::make_unique<sdl2_texture>(m_renderer, texture, width, height);
            // S: 析构回调捕获共享统计块（而非 device 的 this）。
            // 纹理可能被控件/静态缓存持有到 device 与渲染上下文销毁之后才析构，
            // 捕获本 device 的裸 this 会在回调执行时访问已释放内存 → 悬垂解引用崩溃。
            // 改为捕获 m_stats（shared_ptr），使计数递减与 device 生命周期解耦、安全可控。
            result->set_destroy_callback([stats = m_stats, mem = static_cast<size_t>(width) * height * 4]() {
                if (stats->texture_count > 0) stats->texture_count--;
                if (stats->memory_usage >= mem) stats->memory_usage -= mem;
            });
            return result;
        }

        std::unique_ptr<ui_font> create_font(const std::string& path, int size) override {
            TTF_Font* font = TTF_OpenFont(path.c_str(), size);
            if (!font) {
                throw ui_error("Failed to load font: " + path + " - " + TTF_GetError());
            }

            m_stats->font_count++;
            auto result = std::make_unique<sdl2_font>(font, path, size);
            // S: 同 load_texture，捕获共享统计块而非 device 的 this，避免悬垂解引用。
            result->set_destroy_callback([stats = m_stats]() {
                if (stats->font_count > 0) stats->font_count--;
            });
            return result;
        }

        std::unique_ptr<ui_font> create_default_font(int size) override {
            // 收集候选字体路径（跨平台）
            // 优先选择支持中文的字体
            std::vector<std::pair<std::string, int>> candidates;  // (path, face_index)

#ifdef _WIN32
            char fonts_dir[MAX_PATH];
            if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_FONTS, NULL, 0, fonts_dir))) {
                std::string dir(fonts_dir);
                // 优先使用支持中文的字体：微软雅黑 > 黑体 > 宋体 > 其他
                // .ttc 文件是字体集合，需要指定 face index
                candidates.push_back({dir + "\\msyh.ttc", 0});      // 微软雅黑 - 支持中文
                candidates.push_back({dir + "\\msyh.ttc", 1});      // 微软雅黑粗体
                candidates.push_back({dir + "\\simhei.ttf", 0});    // 黑体 - 支持中文
                candidates.push_back({dir + "\\simsun.ttc", 0});    // 宋体 - 支持中文
                candidates.push_back({dir + "\\simsun.ttc", 1});    // 宋体粗体
                candidates.push_back({dir + "\\segoeui.ttf", 0});   // Segoe UI - 仅英文
                candidates.push_back({dir + "\\arial.ttf", 0});     // Arial - 仅英文
            }
            // 备用路径
            candidates.push_back({"C:\\Windows\\Fonts\\msyh.ttc", 0});
            candidates.push_back({"C:\\Windows\\Fonts\\simhei.ttf", 0});
            candidates.push_back({"C:\\Windows\\Fonts\\simsun.ttc", 0});
            candidates.push_back({"C:\\Windows\\Fonts\\segoeui.ttf", 0});
            candidates.push_back({"C:\\Windows\\Fonts\\arial.ttf", 0});
#elif defined(__APPLE__)
            // macOS: 优先使用支持中文的字体
            candidates.push_back({"/System/Library/Fonts/PingFang.ttc", 0});
            candidates.push_back({"/System/Library/Fonts/STHeiti Light.ttc", 0});
            candidates.push_back({"/System/Library/Fonts/Helvetica.ttc", 0});
            candidates.push_back({"/System/Library/Fonts/Supplemental/Arial.ttf", 0});
            candidates.push_back({"/Library/Fonts/Arial.ttf", 0});
#else
            // Linux: 优先使用支持中文的字体
            candidates.push_back({"/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc", 0});
            candidates.push_back({"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", 0});
            candidates.push_back({"/usr/share/fonts/truetype/wqy/wqy-microhei.ttc", 0});
            candidates.push_back({"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", 0});
            candidates.push_back({"/usr/share/fonts/TTF/DejaVuSans.ttf", 0});
            candidates.push_back({"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", 0});
            candidates.push_back({"/usr/share/fonts/noto/NotoSans-Regular.ttf", 0});
            candidates.push_back({"/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf", 0});
#endif

            for (const auto& [font_path, face_index] : candidates) {
                TTF_Font* font = nullptr;
                
                // 检查文件是否存在
                FILE* f = fopen(font_path.c_str(), "r");
                if (!f) continue;
                fclose(f);
                
                // 尝试加载字体
                if (face_index > 0) {
                    font = TTF_OpenFontIndex(font_path.c_str(), size, face_index);
                } else {
                    font = TTF_OpenFont(font_path.c_str(), size);
                }
                
                if (font) {
                    m_stats->font_count++;
                    auto result = std::make_unique<sdl2_font>(font, font_path, size);
                    // S: 同 create_font，捕获共享统计块而非 device 的 this。
                    result->set_destroy_callback([stats = m_stats]() {
                        if (stats->font_count > 0) stats->font_count--;
                    });
                    return result;
                }
            }

            throw ui_error("Failed to load any default font");
        }

        ui_renderer* get_renderer() override {
            return m_ui_renderer.get();
        }

        size_t get_texture_count() const override {
            return m_stats->texture_count;
        }

        size_t get_font_count() const override {
            return m_stats->font_count;
        }

        size_t get_memory_usage() const override {
            return m_stats->memory_usage;
        }

        std::string get_device_name() const override {
            return "SDL2 Renderer Device";
        }

        ui_backend_type get_backend_type() const override {
            return ui_backend_type::sdl2;
        }

        bool is_feature_supported(const std::string& feature) const override {
            static const std::unordered_map<std::string, bool> features = {
                {"texture", true},
                {"font", true},
                {"batch_rendering", false},
                {"shader", false},
                {"vsync", true}
            };

            auto it = features.find(feature);
            return it != features.end() ? it->second : false;
        }

        SDL_Renderer* get_sdl_renderer() const { return m_renderer; }

    private:
        SDL_Renderer* m_renderer = nullptr;
        std::unique_ptr<sdl2_renderer> m_ui_renderer;

        // 纹理/字体计数与内存占用统计（生命周期独立于 device）。
        // 由 shared_ptr 持有并被各资源析构回调捕获：即使资源在 device 销毁之后才被释放
        //（例如 font_manager / sdl2_font_cache 等进程静态缓存跨窗口存活），回调仍能安全递减，
        // 不会通过 device 的裸 this 访问已释放内存。
        // 计数用 std::atomic：各资源的析构回调可能由非主线程执行
        //（async/静态缓存可能在异步线程释放资源），原子类型避免多线程
        // 并发增减时产生数据竞争 / 计数错乱。
        struct sdl2_device_stats {
            std::atomic<size_t> texture_count { 0 };
            std::atomic<size_t> font_count { 0 };
            std::atomic<size_t> memory_usage { 0 };
        };
        std::shared_ptr<sdl2_device_stats> m_stats = std::make_shared<sdl2_device_stats>();
    };

}
