#pragma once

#include "../../core/ui_renderer.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <list>
#include <memory>
#include <sstream>
#include <mutex>
#include <functional>

namespace ui {

    class sdl2_font : public ui_font {
    public:
        sdl2_font(TTF_Font* font, const std::string& path, int size)
            : m_font(font)
            , m_path(path)
            , m_size(size) {
            if (!m_font) {
                throw ui_error("Cannot create sdl2_font from null TTF_Font");
            }
        }

        ~sdl2_font() override {
            if (m_font) {
                TTF_CloseFont(m_font);
                m_font = nullptr;
            }
            // P2-2: 析构时回调通知 device 递减计数器
            if (m_on_destroy) {
                m_on_destroy();
            }
        }

        // P2-2: 设置析构回调
        void set_destroy_callback(std::function<void()> cb) {
            m_on_destroy = std::move(cb);
        }

        size measure_text(const std::string& text) override {
            if (!m_font || text.empty()) {
                return {0, 0};
            }

            int w = 0, h = 0;
            if (TTF_SizeUTF8(m_font, text.c_str(), &w, &h) != 0) {
                return {0, 0};
            }

            return {w, h};
        }

        int get_font_size() const override { return m_size; }
        const std::string& get_font_path() const override { return m_path; }

        int get_line_height() const override {
            if (!m_font) {
                return 0;
            }
            return TTF_FontLineSkip(m_font);
        }

        int get_ascent() const override {
            if (!m_font) {
                return 0;
            }
            return TTF_FontAscent(m_font);
        }

        int get_descent() const override {
            if (!m_font) {
                return 0;
            }
            return TTF_FontDescent(m_font);
        }

        // 获取原生句柄
        void* get_native_handle() const override {
            return static_cast<void*>(m_font);
        }

        // 获取真实字形度量信息（使用 TTF_GlyphMetrics）
        bool get_glyph(char32_t codepoint, ui_glyph& glyph) override {
            if (!m_font) {
                glyph.width = m_size / 2;
                glyph.height = m_size;
                glyph.x_offset = 0;
                glyph.y_offset = 0;
                glyph.advance_x = static_cast<float>(m_size / 2);
                glyph.advance_y = 0;
                glyph.texture = nullptr;
                return true;
            }

            // 使用 SDL_ttf 获取真实的字形度量
            int minx, maxx, miny, maxy, advance;
            if (TTF_GlyphMetrics(m_font, static_cast<Uint16>(codepoint),
                                 &minx, &maxx, &miny, &maxy, &advance) != 0) {
                // 获取度量失败，返回合理的回退值
                glyph.width = m_size / 2;
                glyph.height = m_size;
                glyph.x_offset = 0;
                glyph.y_offset = 0;
                glyph.advance_x = static_cast<float>(m_size / 2);
                glyph.advance_y = 0;
                glyph.texture = nullptr;
                return true;
            }

            glyph.width = maxx - minx;
            glyph.height = maxy - miny;
            glyph.x_offset = minx;
            glyph.y_offset = miny;
            glyph.advance_x = static_cast<float>(advance);
            glyph.advance_y = 0;
            // SDL2 后端通过 SDL_Renderer 直接渲染文本，字形纹理由 draw_text 内部处理
            glyph.texture = nullptr;
            return true;
        }

        TTF_Font* get_ttf_font() const { return m_font; }
        bool is_valid() const { return m_font != nullptr; }

        SDL_Surface* render_text_solid(const std::string& text, const color& c) {
            if (!m_font || text.empty()) {
                return nullptr;
            }

            SDL_Color sdl_color = {c.r, c.g, c.b, c.a};
            return TTF_RenderUTF8_Solid(m_font, text.c_str(), sdl_color);
        }

        SDL_Surface* render_text_blended(const std::string& text, const color& c) {
            if (!m_font || text.empty()) {
                return nullptr;
            }

            SDL_Color sdl_color = {c.r, c.g, c.b, c.a};
            return TTF_RenderUTF8_Blended(m_font, text.c_str(), sdl_color);
        }

    private:
        TTF_Font* m_font = nullptr;
        std::string m_path;
        int m_size = 0;
        std::function<void()> m_on_destroy;  // P2-2: 析构回调
    };

    // 字体缓存条目，包含最近访问时间戳用于 LRU 淘汰
    struct font_cache_entry {
        std::shared_ptr<sdl2_font> font;
        uint64_t last_access = 0;
    };

    // 带 LRU 淘汰和线程安全的字体缓存
    class sdl2_font_cache {
    public:
        static sdl2_font_cache& instance() {
            static sdl2_font_cache cache;
            return cache;
        }

        // 获取或加载字体，线程安全
        std::shared_ptr<sdl2_font> get_or_load(const std::string& path, int size) {
            std::lock_guard<std::mutex> lock(m_mutex);

            std::string key = make_key(path, size);

            auto it = m_cache.find(key);
            if (it != m_cache.end()) {
                it->second.last_access = ++m_access_counter;
                return it->second.font;
            }

            // 缓存已满时，淘汰最久未使用的条目
            if (m_cache.size() >= m_max_capacity) {
                evict_lru();
            }

            TTF_Font* font = TTF_OpenFont(path.c_str(), size);
            if (!font) {
                return nullptr;
            }

            auto sdl2_font_ptr = std::make_shared<sdl2_font>(font, path, size);
            font_cache_entry entry;
            entry.font = sdl2_font_ptr;
            entry.last_access = ++m_access_counter;
            m_cache[key] = std::move(entry);

            return sdl2_font_ptr;
        }

        void clear() {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_cache.clear();
            m_access_counter = 0;
        }

        void remove(const std::string& path, int size) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_cache.erase(make_key(path, size));
        }

        size_t size() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_cache.size();
        }

        void set_max_capacity(size_t max_cap) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_max_capacity = max_cap;
        }

        size_t get_max_capacity() const { return m_max_capacity; }

    private:
        sdl2_font_cache() = default;
        ~sdl2_font_cache() = default;

        static std::string make_key(const std::string& path, int size) {
            std::ostringstream key_stream;
            key_stream << path << "_" << size;
            return key_stream.str();
        }

        // 淘汰最久未访问的条目
        void evict_lru() {
            if (m_cache.empty()) return;

            auto oldest = m_cache.begin();
            for (auto it = m_cache.begin(); it != m_cache.end(); ++it) {
                if (it->second.last_access < oldest->second.last_access) {
                    oldest = it;
                }
            }
            m_cache.erase(oldest);
        }

        std::unordered_map<std::string, font_cache_entry> m_cache;
        size_t m_max_capacity = 64;
        uint64_t m_access_counter = 0;
        mutable std::mutex m_mutex;
    };

}
