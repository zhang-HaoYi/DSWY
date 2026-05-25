#pragma once

#include "../../core/ui_renderer.h"
#include "sdl2_texture.h"
#include "sdl2_font.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <stack>
#include <cmath>

namespace ui {

    class sdl2_renderer : public ui_renderer {
    public:
        explicit sdl2_renderer(SDL_Renderer* renderer)
            : m_renderer(renderer) {
            if (!m_renderer) {
                throw ui_error("Cannot create sdl2_renderer from null SDL_Renderer");
            }
        }

        ~sdl2_renderer() override = default;

        void set_clip_rect(const rect* r) override {
            if (r) {
                SDL_Rect sdl_rect = {r->x, r->y, r->width, r->height};
                SDL_RenderSetClipRect(m_renderer, &sdl_rect);
            } else {
                SDL_RenderSetClipRect(m_renderer, nullptr);
            }
        }

        void reset_clip_rect() override {
            SDL_RenderSetClipRect(m_renderer, nullptr);
        }

        void set_blend_mode(blend_mode mode) override {
            SDL_BlendMode sdl_mode = to_sdl_blend_mode(mode);
            SDL_SetRenderDrawBlendMode(m_renderer, sdl_mode);
        }

        void draw_rect(const rect& r, const color& fill, const color& border, int border_width) override {
            SDL_Rect sdl_rect = {r.x, r.y, r.width, r.height};

            if (fill.a > 0) {
                SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
                SDL_RenderFillRect(m_renderer, &sdl_rect);
                m_draw_calls++;
                m_vertices += 4;
            }

            if (border.a > 0 && border_width > 0) {
                SDL_SetRenderDrawColor(m_renderer, border.r, border.g, border.b, border.a);
                for (int i = 0; i < border_width; i++) {
                    SDL_Rect border_rect = {r.x + i, r.y + i, r.width - i * 2, r.height - i * 2};
                    SDL_RenderDrawRect(m_renderer, &border_rect);
                }
                m_draw_calls++;
                m_vertices += 4;
            }
        }

        void draw_text(const std::string& text, const point& p, ui_font* font, const color& c) override {
            if (!font || text.empty()) {
                return;
            }

            sdl2_font* sdl_font = dynamic_cast<sdl2_font*>(font);
            if (!sdl_font || !sdl_font->is_valid()) {
                return;
            }

            SDL_Surface* surface = sdl_font->render_text_blended(text, c);
            if (!surface) {
                return;
            }

            SDL_Texture* texture = SDL_CreateTextureFromSurface(m_renderer, surface);
            SDL_FreeSurface(surface);

            if (!texture) {
                return;
            }

            int tex_width = 0, tex_height = 0;
            SDL_QueryTexture(texture, nullptr, nullptr, &tex_width, &tex_height);

            SDL_Rect dest = {p.x, p.y, tex_width, tex_height};
            SDL_RenderCopy(m_renderer, texture, nullptr, &dest);
            SDL_DestroyTexture(texture);

            m_draw_calls++;
            m_vertices += 4;
        }

        void draw_texture(ui_texture* tex, const rect& dest, const rect* src, const color& tint) override {
            if (!tex) {
                return;
            }

            sdl2_texture* sdl_tex = dynamic_cast<sdl2_texture*>(tex);
            if (!sdl_tex || !sdl_tex->is_valid()) {
                return;
            }

            SDL_Texture* texture = sdl_tex->get_sdl_texture();
            SDL_Rect dest_rect = {dest.x, dest.y, dest.width, dest.height};
            SDL_Rect* src_ptr = nullptr;
            SDL_Rect src_rect;

            if (src) {
                src_rect = {src->x, src->y, src->width, src->height};
                src_ptr = &src_rect;
            }

            if (tint != color::white()) {
                SDL_SetTextureColorMod(texture, tint.r, tint.g, tint.b);
                SDL_SetTextureAlphaMod(texture, tint.a);
            }

            SDL_RenderCopy(m_renderer, texture, src_ptr, &dest_rect);

            if (tint != color::white()) {
                SDL_SetTextureColorMod(texture, 255, 255, 255);
                SDL_SetTextureAlphaMod(texture, 255);
            }

            m_draw_calls++;
            m_vertices += 4;
        }

        void draw_image(ui_texture* tex, const rect& dest, ui_scale_mode mode = ui_scale_mode::fit, const color& tint = color::white()) override {
            (void)mode;
            draw_texture(tex, dest, nullptr, tint);
        }

        void draw_image_rotated(ui_texture* tex, const rect& dest, float angle, const color& tint = color::white()) override {
            (void)angle;
            draw_texture(tex, dest, nullptr, tint);
        }

        void draw_line(const point& p1, const point& p2, const color& c, int width) override {
            SDL_SetRenderDrawColor(m_renderer, c.r, c.g, c.b, c.a);
            
            if (width <= 1) {
                SDL_RenderDrawLine(m_renderer, p1.x, p1.y, p2.x, p2.y);
            } else {
                int dx = p2.x - p1.x;
                int dy = p2.y - p1.y;
                float length = std::sqrt(static_cast<float>(dx * dx + dy * dy));
                if (length > 0) {
                    float nx = -dy / length * width / 2.0f;
                    float ny = dx / length * width / 2.0f;

                    SDL_Point points[4] = {
                        {static_cast<int>(p1.x + nx), static_cast<int>(p1.y + ny)},
                        {static_cast<int>(p1.x - nx), static_cast<int>(p1.y - ny)},
                        {static_cast<int>(p2.x - nx), static_cast<int>(p2.y - ny)},
                        {static_cast<int>(p2.x + nx), static_cast<int>(p2.y + ny)}
                    };
                    SDL_RenderFillRect(m_renderer, nullptr);
                }
            }

            m_draw_calls++;
            m_vertices += 2;
        }

        void draw_circle(const point& center, int radius, const color& fill, const color& border) override {
            if (fill.a > 0) {
                SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
                fill_circle(center.x, center.y, radius);
            }

            if (border.a > 0) {
                SDL_SetRenderDrawColor(m_renderer, border.r, border.g, border.b, border.a);
                draw_circle_outline(center.x, center.y, radius);
            }

            m_draw_calls++;
        }

        void draw_path(const std::vector<point>& points, const color& c, [[maybe_unused]] int width) override {
            if (points.size() < 2) {
                return;
            }

            SDL_SetRenderDrawColor(m_renderer, c.r, c.g, c.b, c.a);

            for (size_t i = 1; i < points.size(); i++) {
                SDL_RenderDrawLine(m_renderer, 
                    points[i - 1].x, points[i - 1].y,
                    points[i].x, points[i].y);
            }

            m_draw_calls++;
            m_vertices += points.size();
        }

        void begin_batch() override {
            m_batching = true;
        }

        void end_batch() override {
            m_batching = false;
            flush();
        }

        void flush() override {
        }

        size_t get_draw_call_count() const override {
            return m_draw_calls;
        }

        size_t get_vertex_count() const override {
            return m_vertices;
        }

        void reset_stats() override {
            m_draw_calls = 0;
            m_vertices = 0;
        }

        void push_scissor(const rect& r) override {
            m_scissor_stack.push(r);
            set_clip_rect(&r);
        }

        void pop_scissor() override {
            if (m_scissor_stack.empty()) {
                return;
            }

            m_scissor_stack.pop();

            if (m_scissor_stack.empty()) {
                reset_clip_rect();
            } else {
                rect top = m_scissor_stack.top();
                set_clip_rect(&top);
            }
        }

        rect get_current_scissor() const override {
            if (m_scissor_stack.empty()) {
                return {0, 0, 10000, 10000};
            }
            return m_scissor_stack.top();
        }

        SDL_Renderer* get_sdl_renderer() const { return m_renderer; }

    private:
        SDL_Renderer* m_renderer = nullptr;
        size_t m_draw_calls = 0;
        size_t m_vertices = 0;
        bool m_batching = false;
        std::stack<rect> m_scissor_stack;

        static SDL_BlendMode to_sdl_blend_mode(blend_mode mode) {
            switch (mode) {
                case blend_mode::none:
                    return SDL_BLENDMODE_NONE;
                case blend_mode::alpha:
                    return SDL_BLENDMODE_BLEND;
                case blend_mode::additive:
                    return SDL_BLENDMODE_ADD;
                case blend_mode::multiply:
                    return SDL_BLENDMODE_MOD;
                default:
                    return SDL_BLENDMODE_BLEND;
            }
        }

        void fill_circle(int cx, int cy, int radius) {
            for (int y = -radius; y <= radius; y++) {
                for (int x = -radius; x <= radius; x++) {
                    if (x * x + y * y <= radius * radius) {
                        SDL_RenderDrawPoint(m_renderer, cx + x, cy + y);
                    }
                }
            }
        }

        void draw_circle_outline(int cx, int cy, int radius) {
            int x = radius;
            int y = 0;
            int err = 0;

            while (x >= y) {
                SDL_RenderDrawPoint(m_renderer, cx + x, cy + y);
                SDL_RenderDrawPoint(m_renderer, cx + y, cy + x);
                SDL_RenderDrawPoint(m_renderer, cx - y, cy + x);
                SDL_RenderDrawPoint(m_renderer, cx - x, cy + y);
                SDL_RenderDrawPoint(m_renderer, cx - x, cy - y);
                SDL_RenderDrawPoint(m_renderer, cx - y, cy - x);
                SDL_RenderDrawPoint(m_renderer, cx + y, cy - x);
                SDL_RenderDrawPoint(m_renderer, cx + x, cy - y);

                y++;
                err += 1 + 2 * y;
                if (2 * (err - x) + 1 > 0) {
                    x--;
                    err += 1 - 2 * x;
                }
            }
        }
    };

}
