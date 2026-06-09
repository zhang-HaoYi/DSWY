#pragma once

#include "../../core/ui_device.h"
#include "sdl2_renderer.h"
#include "sdl2_texture.h"
#include "sdl2_font.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <memory>
#include <unordered_map>
#include <fstream>
#include <vector>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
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

            m_texture_count++;
            m_memory_usage += static_cast<size_t>(width) * height * 4;

            return std::make_unique<sdl2_texture>(m_renderer, texture, width, height);
        }

        std::unique_ptr<ui_font> create_font(const std::string& path, int size) override {
            TTF_Font* font = TTF_OpenFont(path.c_str(), size);
            if (!font) {
                throw ui_error("Failed to load font: " + path + " - " + TTF_GetError());
            }

            m_font_count++;
            return std::make_unique<sdl2_font>(font, path, size);
        }

        std::unique_ptr<ui_font> create_default_font(int size) override {
            // 收集候选字体路径（跨平台）
            // 优先选择支持中文的字体
            std::vector<std::string> candidates;

#ifdef _WIN32
            char fonts_dir[MAX_PATH];
            if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_FONTS, NULL, 0, fonts_dir))) {
                // 优先使用支持中文的字体：微软雅黑 > 黑体 > 宋体 > 其他
                const char* win_font_names[] = {
                    "msyh.ttc",      // 微软雅黑 - 支持中文
                    "simhei.ttf",    // 黑体 - 支持中文
                    "simsun.ttc",    // 宋体 - 支持中文
                    "segoeui.ttf",   // Segoe UI - 仅英文
                    "arial.ttf",     // Arial - 仅英文
                    "consola.ttf",   // Consolas - 仅英文
                    "times.ttf",     // Times New Roman - 仅英文
                    "tahoma.ttf"     // Tahoma - 仅英文
                };
                for (const char* name : win_font_names) {
                    candidates.push_back(std::string(fonts_dir) + "\\" + name);
                }
            }
            candidates.push_back("C:\\Windows\\Fonts\\msyh.ttc");
            candidates.push_back("C:\\Windows\\Fonts\\simhei.ttf");
            candidates.push_back("C:\\Windows\\Fonts\\simsun.ttc");
            candidates.push_back("C:\\Windows\\Fonts\\segoeui.ttf");
            candidates.push_back("C:\\Windows\\Fonts\\arial.ttf");
#elif defined(__APPLE__)
            // macOS: 优先使用支持中文的字体
            candidates.push_back("/System/Library/Fonts/PingFang.ttc");
            candidates.push_back("/System/Library/Fonts/STHeiti Light.ttc");
            candidates.push_back("/System/Library/Fonts/Helvetica.ttc");
            candidates.push_back("/System/Library/Fonts/Supplemental/Arial.ttf");
            candidates.push_back("/Library/Fonts/Arial.ttf");
#else
            // Linux: 优先使用支持中文的字体
            candidates.push_back("/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc");
            candidates.push_back("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc");
            candidates.push_back("/usr/share/fonts/truetype/wqy/wqy-microhei.ttc");
            candidates.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
            candidates.push_back("/usr/share/fonts/TTF/DejaVuSans.ttf");
            candidates.push_back("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf");
            candidates.push_back("/usr/share/fonts/noto/NotoSans-Regular.ttf");
            candidates.push_back("/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf");
#endif

            for (const auto& font_path : candidates) {
                TTF_Font* font = TTF_OpenFont(font_path.c_str(), size);
                if (font) {
                    m_font_count++;
                    return std::make_unique<sdl2_font>(font, font_path, size);
                }
            }

            throw ui_error("Failed to load any default font");
        }

        ui_renderer* get_renderer() override {
            return m_ui_renderer.get();
        }

        size_t get_texture_count() const override {
            return m_texture_count;
        }

        size_t get_font_count() const override {
            return m_font_count;
        }

        size_t get_memory_usage() const override {
            return m_memory_usage;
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
        size_t m_texture_count = 0;
        size_t m_font_count = 0;
        size_t m_memory_usage = 0;
    };

}
