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
            // 默认启用 alpha 混合（与 RHI 后端 begin_frame 行为一致）
            SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
        }

        ~sdl2_renderer() override = default;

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

        void draw_image(ui_texture* tex, const rect& dest, ui_scale_mode mode = ui_scale_mode::fit, float angle = 0.0f, const color& tint = color::white()) override {
            if (!tex) return;

            sdl2_texture* sdl_tex = dynamic_cast<sdl2_texture*>(tex);
            if (!sdl_tex || !sdl_tex->is_valid()) return;

            SDL_Texture* texture = sdl_tex->get_sdl_texture();

            // 计算实际绘制区域（支持缩放模式）
            rect actual_dest = dest;
            if (mode != ui_scale_mode::stretch && tex->get_width() > 0 && tex->get_height() > 0) {
                float tex_aspect = static_cast<float>(tex->get_width()) / tex->get_height();
                float dest_aspect = static_cast<float>(dest.width) / dest.height;

                if (mode == ui_scale_mode::fit) {
                    if (tex_aspect > dest_aspect) {
                        int new_height = static_cast<int>(dest.width / tex_aspect);
                        actual_dest.y += (dest.height - new_height) / 2;
                        actual_dest.height = new_height;
                    } else {
                        int new_width = static_cast<int>(dest.height * tex_aspect);
                        actual_dest.x += (dest.width - new_width) / 2;
                        actual_dest.width = new_width;
                    }
                } else if (mode == ui_scale_mode::fill) {
                    if (tex_aspect < dest_aspect) {
                        int new_height = static_cast<int>(dest.width / tex_aspect);
                        actual_dest.y += (dest.height - new_height) / 2;
                        actual_dest.height = new_height;
                    } else {
                        int new_width = static_cast<int>(dest.height * tex_aspect);
                        actual_dest.x += (dest.width - new_width) / 2;
                        actual_dest.width = new_width;
                    }
                } else if (mode == ui_scale_mode::center) {
                    actual_dest.x = dest.x + (dest.width - tex->get_width()) / 2;
                    actual_dest.y = dest.y + (dest.height - tex->get_height()) / 2;
                    actual_dest.width = tex->get_width();
                    actual_dest.height = tex->get_height();
                }
            }

            if (tint != color::white()) {
                SDL_SetTextureColorMod(texture, tint.r, tint.g, tint.b);
                SDL_SetTextureAlphaMod(texture, tint.a);
            }

            SDL_Rect dest_rect = {actual_dest.x, actual_dest.y, actual_dest.width, actual_dest.height};

            if (angle != 0.0f) {
                // 旋转绘制
                SDL_RenderCopyEx(m_renderer, texture, nullptr, &dest_rect,
                    static_cast<double>(angle), nullptr, SDL_FLIP_NONE);
            } else {
                SDL_RenderCopy(m_renderer, texture, nullptr, &dest_rect);
            }

            if (tint != color::white()) {
                SDL_SetTextureColorMod(texture, 255, 255, 255);
                SDL_SetTextureAlphaMod(texture, 255);
            }

            m_draw_calls++;
            m_vertices += 4;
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
                    float nx = -dy / length;
                    float ny = dx / length;
                    int half = width / 2;
                    for (int i = -half; i <= half; i++) {
                        int ox = static_cast<int>(nx * i);
                        int oy = static_cast<int>(ny * i);
                        SDL_RenderDrawLine(m_renderer,
                            p1.x + ox, p1.y + oy,
                            p2.x + ox, p2.y + oy);
                    }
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

        void draw_rounded_rect(const rect& r, int radius, const color& fill,
            const color& border, int border_width) override {
            // 限制半径不超过最短边的一半
            int max_r = (std::min)(r.width, r.height) / 2;
            if (radius > max_r) radius = (std::max)(0, max_r);
            if (radius <= 0) {
                draw_rect(r, fill, border, border_width);
                return;
            }

            // 方案B: 用 scissor + 矩形 + 圆形组合实现圆角
            // 先剪裁到目标区域，绘制超出边缘的部分会被裁掉
            push_scissor(r);

            if (border.a > 0 && border_width > 0) {
                // 先画外圈（边框色）
                fill_rounded_rect_core(r, radius, border);
                // 再画内圈（填充色）留出边框厚度
                rect inner = {r.x + border_width, r.y + border_width,
                              r.width - border_width * 2, r.height - border_width * 2};
                if (inner.width > 0 && inner.height > 0) {
                    int inner_r = (std::max)(0, radius - border_width);
                    fill_rounded_rect_core(inner, inner_r, fill);
                }
            } else if (fill.a > 0) {
                fill_rounded_rect_core(r, radius, fill);
            }

            pop_scissor();

            m_draw_calls++;
            m_vertices += 12 + 4 * radius * 4;
        }

        void draw_shadow(const rect& r, int elevation,
            const color& shadow_color, int offset_x, int offset_y) override {
            if (elevation <= 0 || shadow_color.a == 0) return;
            if (elevation > 5) elevation = 5;

            // Material Design 风格阴影层级表
            // 每层 x3 子层模拟模糊衰减
            static const float alpha_table[6][3] = {
                {0.00f, 0.00f, 0.00f}, {0.12f, 0.08f, 0.04f},
                {0.16f, 0.12f, 0.08f}, {0.19f, 0.15f, 0.10f},
                {0.22f, 0.18f, 0.12f}, {0.26f, 0.21f, 0.15f}
            };

            const int blur_span = 1 + elevation;  // 模糊扩散范围

            for (int layer = 0; layer < 3; layer++) {
                float af = alpha_table[elevation][layer];
                if (af <= 0.0f) continue;
                color lc = shadow_color.with_alpha(
                    static_cast<uint8_t>(shadow_color.a * af));

                int spread = layer * blur_span / 2;
                for (int d = -spread; d <= spread; d += 1 + layer) {
                    rect sr = {r.x + offset_x + d, r.y + offset_y + d,
                               r.width, r.height};
                    fill_rounded_rect_core(sr, 2, lc);
                }
            }
            m_draw_calls += elevation * 3;
        }

        void draw_gradient_rect(const rect& r,
            const color& top_left, const color& top_right,
            const color& bottom_left, const color& bottom_right) override {
            if (r.height <= 0 || r.width <= 0) return;

            // 逐行插值绘制（每行再水平插值）
            for (int y = 0; y < r.height; y++) {
                float t = (r.height > 1) ? static_cast<float>(y) / (r.height - 1) : 0.0f;

                auto lerp_ch = [t](uint8_t a, uint8_t b) -> uint8_t {
                    return static_cast<uint8_t>(static_cast<float>(a) * (1.0f - t) +
                                                static_cast<float>(b) * t);
                };

                uint8_t row_r_l = lerp_ch(top_left.r, bottom_left.r);
                uint8_t row_g_l = lerp_ch(top_left.g, bottom_left.g);
                uint8_t row_b_l = lerp_ch(top_left.b, bottom_left.b);
                uint8_t row_a_l = lerp_ch(top_left.a, bottom_left.a);
                uint8_t row_r_r = lerp_ch(top_right.r, bottom_right.r);
                uint8_t row_g_r = lerp_ch(top_right.g, bottom_right.g);
                uint8_t row_b_r = lerp_ch(top_right.b, bottom_right.b);
                uint8_t row_a_r = lerp_ch(top_right.a, bottom_right.a);

                for (int x = 0; x < r.width; x++) {
                    float s = (r.width > 1) ? static_cast<float>(x) / (r.width - 1) : 0.0f;
                    auto hlerp = [s](uint8_t a, uint8_t b) {
                        return static_cast<uint8_t>(static_cast<float>(a) * (1.0f - s) +
                                                    static_cast<float>(b) * s);
                    };
                    color pixel = {hlerp(row_r_l, row_r_r), hlerp(row_g_l, row_g_r),
                                   hlerp(row_b_l, row_b_r), hlerp(row_a_l, row_a_r)};
                    SDL_SetRenderDrawColor(m_renderer, pixel.r, pixel.g, pixel.b, pixel.a);
                    SDL_RenderDrawPoint(m_renderer, r.x + x, r.y + y);
                }
            }
            m_draw_calls++;
            m_vertices += r.width * r.height;
        }

        void draw_icon(const rect& dest, void* icon_surface) override {
            if (!icon_surface) return;
            SDL_Surface* surface = static_cast<SDL_Surface*>(icon_surface);
            SDL_Texture* texture = SDL_CreateTextureFromSurface(m_renderer, surface);
            if (!texture) return;

            SDL_Rect dest_rect = {dest.x, dest.y, dest.width, dest.height};
            SDL_RenderCopy(m_renderer, texture, nullptr, &dest_rect);
            SDL_DestroyTexture(texture);

            m_draw_calls++;
            m_vertices += 4;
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
            SDL_Rect sdl_rect = {r.x, r.y, r.width, r.height};
            SDL_RenderSetClipRect(m_renderer, &sdl_rect);
        }

        void pop_scissor() override {
            if (m_scissor_stack.empty()) {
                return;
            }

            m_scissor_stack.pop();

            if (m_scissor_stack.empty()) {
                SDL_RenderSetClipRect(m_renderer, nullptr);
            } else {
                rect top = m_scissor_stack.top();
                SDL_Rect sdl_rect = {top.x, top.y, top.width, top.height};
                SDL_RenderSetClipRect(m_renderer, &sdl_rect);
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

        // 内部: 直接画填充圆角矩形核心（不计数、不推拉scissor）
        // 调用者需确保剪裁和颜色已设置
        void fill_rounded_rect_core(const rect& r, int radius, const color& fill) {
            if (fill.a == 0) return;
            if (radius <= 0) {
                SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
                SDL_Rect sr = {r.x, r.y, r.width, r.height};
                SDL_RenderFillRect(m_renderer, &sr);
                return;
            }
            // 三段矩形 + 四个角圆（在 scissor 保护下）
            auto draw_rect_direct = [&](const rect& rr) {
                if (rr.width <= 0 || rr.height <= 0) return;
                SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
                SDL_Rect sr = {rr.x, rr.y, rr.width, rr.height};
                SDL_RenderFillRect(m_renderer, &sr);
            };
            auto fill_circle_direct = [&](int cx, int cy, int r2) {
                if (r2 <= 0) return;
                SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
                for (int dy = -r2; dy <= r2; dy++)
                    for (int dx = -r2; dx <= r2; dx++)
                        if (dx * dx + dy * dy <= r2 * r2)
                            SDL_RenderDrawPoint(m_renderer, cx + dx, cy + dy);
            };
            draw_rect_direct({r.x, r.y + radius, r.width, r.height - 2 * radius});
            draw_rect_direct({r.x + radius, r.y, r.width - 2 * radius, radius});
            draw_rect_direct({r.x + radius, r.y + r.height - radius, r.width - 2 * radius, radius});
            fill_circle_direct(r.x + radius, r.y + radius, radius);
            fill_circle_direct(r.x + r.width - radius, r.y + radius, radius);
            fill_circle_direct(r.x + radius, r.y + r.height - radius, radius);
            fill_circle_direct(r.x + r.width - radius, r.y + r.height - radius, radius);
        }
    };

}
