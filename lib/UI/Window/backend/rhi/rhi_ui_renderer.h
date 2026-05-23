#pragma once

#include "../../core/ui_renderer.h"
#include "../../core/ui_types.h"
#include "rhi_ui_texture_impl.h"
#include <GL/glew.h>
#include <memory>
#include <vector>
#include <stack>
#include <string>
#include <cstdio>

namespace ui {
    class rhi_ui_font_impl;
    
    // UTF-8 解码辅助函数：从字符串中获取下一个 Unicode 码点
    // 返回：解码后的码点，同时更新索引位置
    inline char32_t utf8_decode_next(const std::string& str, size_t& index) {
        if (index >= str.size()) return 0;
        
        unsigned char c1 = static_cast<unsigned char>(str[index]);
        
        // 单字节字符 (0xxxxxxx)
        if ((c1 & 0x80) == 0) {
            index++;
            return static_cast<char32_t>(c1);
        }
        
        // 双字节字符 (110xxxxx 10xxxxxx)
        if ((c1 & 0xE0) == 0xC0 && index + 1 < str.size()) {
            unsigned char c2 = static_cast<unsigned char>(str[index + 1]);
            if ((c2 & 0xC0) == 0x80) {
                index += 2;
                return static_cast<char32_t>(((c1 & 0x1F) << 6) | (c2 & 0x3F));
            }
        }
        
        // 三字节字符 (1110xxxx 10xxxxxx 10xxxxxx)
        if ((c1 & 0xF0) == 0xE0 && index + 2 < str.size()) {
            unsigned char c2 = static_cast<unsigned char>(str[index + 1]);
            unsigned char c3 = static_cast<unsigned char>(str[index + 2]);
            if ((c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80) {
                index += 3;
                return static_cast<char32_t>(((c1 & 0x0F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F));
            }
        }
        
        // 四字节字符 (11110xxx 10xxxxxx 10xxxxxx 10xxxxxx)
        if ((c1 & 0xF8) == 0xF0 && index + 3 < str.size()) {
            unsigned char c2 = static_cast<unsigned char>(str[index + 1]);
            unsigned char c3 = static_cast<unsigned char>(str[index + 2]);
            unsigned char c4 = static_cast<unsigned char>(str[index + 3]);
            if ((c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80 && (c4 & 0xC0) == 0x80) {
                index += 4;
                return static_cast<char32_t>(((c1 & 0x07) << 18) | ((c2 & 0x3F) << 12) | ((c3 & 0x3F) << 6) | (c4 & 0x3F));
            }
        }
        
        // 无效的 UTF-8 序列，跳过当前字节
        index++;
        return 0xFFFD; // Unicode 替换字符
    }
}

namespace ui {

    struct rhi_ui_vertex {
        float x, y;
        float u, v;
        uint8_t r, g, b, a;
    };

    class rhi_ui_texture : public ui_texture {
    public:
        rhi_ui_texture(GLuint texture_id, int width, int height)
            : m_texture_id(texture_id), m_width(width), m_height(height), m_format(texture_format::rgba8) {}

        ~rhi_ui_texture() override {
            if (m_texture_id != 0 && m_owns_texture) {
                glDeleteTextures(1, &m_texture_id);
            }
        }

        int get_width() const override { return m_width; }
        int get_height() const override { return m_height; }
        texture_format get_format() const override { return m_format; }
        
        bool update_data(const void* data, int width, int height, texture_format format) override {
            if (m_texture_id == 0) return false;
            glBindTexture(GL_TEXTURE_2D, m_texture_id);
            GLenum gl_format = (format == texture_format::r8) ? GL_RED : 
                              (format == texture_format::rgb8) ? GL_RGB : GL_RGBA;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, gl_format, GL_UNSIGNED_BYTE, data);
            glBindTexture(GL_TEXTURE_2D, 0);
            m_width = width;
            m_height = height;
            m_format = format;
            return true;
        }
        
        void* get_native_handle() const override {
            return reinterpret_cast<void*>(static_cast<intptr_t>(m_texture_id));
        }

        GLuint get_gl_texture() const { return m_texture_id; }
        void set_owns_texture(bool owns) { m_owns_texture = owns; }

    private:
        GLuint m_texture_id;
        int m_width;
        int m_height;
        texture_format m_format;
        bool m_owns_texture = true;
    };

    class rhi_ui_renderer : public ui_renderer {
    public:
        rhi_ui_renderer() 
            : m_vao(0), m_vbo(0), m_ibo(0), m_shader_program(0),
              m_current_texture(0), m_white_texture(0),
              m_current_width(0), m_current_height(0),
              m_draw_call_count(0), m_vertex_count(0),
              m_in_batch(false) {}

        ~rhi_ui_renderer() override {
            shutdown();
        }

        bool initialize(int width, int height) {
            m_current_width = width;
            m_current_height = height;

            if (!create_shader_program()) {
                return false;
            }

            create_buffers();

            m_projection[0] = 2.0f / width;
            m_projection[1] = 0.0f;
            m_projection[2] = 0.0f;
            m_projection[3] = 0.0f;

            m_projection[4] = 0.0f;
            m_projection[5] = -2.0f / height;
            m_projection[6] = 0.0f;
            m_projection[7] = 0.0f;

            m_projection[8] = 0.0f;
            m_projection[9] = 0.0f;
            m_projection[10] = -1.0f;
            m_projection[11] = 0.0f;

            m_projection[12] = -1.0f;
            m_projection[13] = 1.0f;
            m_projection[14] = 0.0f;
            m_projection[15] = 1.0f;

            glViewport(0, 0, width, height);

            glDisable(GL_DEPTH_TEST);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

            return true;
        }

        void shutdown() {
            if (m_vao != 0) {
                glDeleteVertexArrays(1, &m_vao);
                m_vao = 0;
            }
            if (m_vbo != 0) {
                glDeleteBuffers(1, &m_vbo);
                m_vbo = 0;
            }
            if (m_ibo != 0) {
                glDeleteBuffers(1, &m_ibo);
                m_ibo = 0;
            }
            if (m_shader_program != 0) {
                glDeleteProgram(m_shader_program);
                m_shader_program = 0;
            }
            if (m_white_texture != 0) {
                glDeleteTextures(1, &m_white_texture);
                m_white_texture = 0;
            }
        }

        void resize(int width, int height) {
            m_current_width = width;
            m_current_height = height;

            m_projection[0] = 2.0f / width;
            m_projection[5] = -2.0f / height;

            glViewport(0, 0, width, height);
        }

        void begin_frame() {
            m_draw_call_count = 0;
            m_vertex_count = 0;
            m_vertices.clear();
            m_indices.clear();
            m_current_texture = 0;

            glDisable(GL_DEPTH_TEST);
            glDisable(GL_CULL_FACE);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }

        void end_frame() {
            if (m_vertices.empty()) {
                return;
            }

            // 刷新最后一批
            flush_batch();

            // 检查 OpenGL 错误
            GLenum gl_err = glGetError();
            if (gl_err != GL_NO_ERROR) {
                print(MES::_err, "<RHI_Renderer> end_frame OpenGL 错误: " + std::to_string(gl_err));
            }

            // 清理 OpenGL 状态，解绑纹理
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, 0);
            glBindVertexArray(0);
            glUseProgram(0);
        }

        void clear(const color& c) {
            glClearColor(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        }

        void set_clip_rect(const rect* r) override {
            if (r) {
                glEnable(GL_SCISSOR_TEST);
                glScissor(static_cast<GLint>(r->x), 
                         static_cast<GLint>(m_current_height - r->y - r->height),
                         static_cast<GLsizei>(r->width), 
                         static_cast<GLsizei>(r->height));
            } else {
                reset_clip_rect();
            }
        }

        void reset_clip_rect() override {
            glDisable(GL_SCISSOR_TEST);
        }

        void set_blend_mode(blend_mode mode) override {
            switch (mode) {
                case blend_mode::none:
                    glDisable(GL_BLEND);
                    break;
                case blend_mode::alpha:
                    glEnable(GL_BLEND);
                    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                    break;
                case blend_mode::additive:
                    glEnable(GL_BLEND);
                    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                    break;
                case blend_mode::multiply:
                    glEnable(GL_BLEND);
                    glBlendFunc(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA);
                    break;
            }
        }

        void draw_rect(const rect& r, const color& fill, const color& border = color::transparent(), int border_width = 0) override {
            if (fill.a > 0) {
                add_rect_quad(r, fill);
            }
            if (border.a > 0 && border_width > 0) {
                int bw = border_width;
                add_rect_quad({r.x, r.y, r.width, bw}, border);
                add_rect_quad({r.x, r.y + r.height - bw, r.width, bw}, border);
                add_rect_quad({r.x, r.y, bw, r.height}, border);
                add_rect_quad({r.x + r.width - bw, r.y, bw, r.height}, border);
            }
        }

        void draw_text(const std::string& text, const point& p, ui_font* font, const color& c) override {
            if (text.empty()) return;
            
            if (font) {
                int x = p.x;
                int y = p.y;

                // 使用 UTF-8 解码正确处理多字节字符
                size_t index = 0;
                while (index < text.length()) {
                    char32_t codepoint = utf8_decode_next(text, index);
                    if (codepoint == 0) break;
                    
                    ui_glyph glyph;
                    if (font->get_glyph(codepoint, glyph)) {
                        if (glyph.texture) {
                            rect glyph_rect = {x + glyph.x_offset, y + glyph.y_offset, glyph.width, glyph.height};
                            draw_texture(glyph.texture.get(), glyph_rect, nullptr, c);
                        }
                        x += static_cast<int>(glyph.advance_x);
                    }
                }
            } else {
                // 无字体时，使用 UTF-8 解码计算字符数
                int x = p.x;
                int y = p.y;
                int char_width = 8;
                int char_height = 16;
                
                size_t index = 0;
                int char_count = 0;
                while (index < text.length()) {
                    char32_t codepoint = utf8_decode_next(text, index);
                    if (codepoint == 0) break;
                    
                    rect char_rect = {x + char_count * char_width, y, char_width - 1, char_height};
                    add_rect_quad(char_rect, c);
                    char_count++;
                }
            }
        }

        void draw_texture(ui_texture* tex, const rect& dest, const rect* src = nullptr, const color& tint = color::white()) override {
            if (!tex) return;

            GLuint tex_id = get_gl_texture_id(tex);
            if (tex_id == 0) return;

            (void)src;
            add_textured_quad(dest, tex_id, tint);
        }

        void draw_image(ui_texture* tex, const rect& dest, ui_scale_mode mode = ui_scale_mode::fit, const color& tint = color::white()) override {
            if (!tex) return;

            GLuint tex_id = get_gl_texture_id(tex);
            if (tex_id == 0) return;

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
                    int new_width = (std::min)(dest.width, tex->get_width());
                    int new_height = (std::min)(dest.height, tex->get_height());
                    actual_dest.x += (dest.width - new_width) / 2;
                    actual_dest.y += (dest.height - new_height) / 2;
                    actual_dest.width = new_width;
                    actual_dest.height = new_height;
                }
            }

            add_textured_quad(actual_dest, tex_id, tint);
        }

        void draw_image_rotated(ui_texture* tex, const rect& dest, float angle, const color& tint = color::white()) override {
            if (!tex) return;

            GLuint tex_id = get_gl_texture_id(tex);
            if (tex_id == 0) return;

            float cx = dest.x + dest.width / 2.0f;
            float cy = dest.y + dest.height / 2.0f;
            float rad = angle * 3.14159265f / 180.0f;
            float cos_a = std::cos(rad);
            float sin_a = std::sin(rad);

            float hw = dest.width / 2.0f;
            float hh = dest.height / 2.0f;

            float corners[4][2] = {
                {-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}
            };

            float uvs[4][2] = {
                {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}
            };

            uint32_t base_index = static_cast<uint32_t>(m_vertices.size());

            for (int i = 0; i < 4; ++i) {
                float rx = corners[i][0] * cos_a - corners[i][1] * sin_a;
                float ry = corners[i][0] * sin_a + corners[i][1] * cos_a;
                m_vertices.push_back({cx + rx, cy + ry, uvs[i][0], uvs[i][1],
                                     tint.r, tint.g, tint.b, tint.a});
            }

            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 1);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index + 3);

            m_current_texture = tex_id;
        }

        void draw_line(const point& p1, const point& p2, const color& c, int width = 1) override {
            float dx = static_cast<float>(p2.x - p1.x);
            float dy = static_cast<float>(p2.y - p1.y);
            float len = std::sqrt(dx * dx + dy * dy);
            if (len < 0.001f) return;

            float thickness = static_cast<float>(width);
            float nx = -dy / len * thickness * 0.5f;
            float ny = dx / len * thickness * 0.5f;

            uint32_t base_index = static_cast<uint32_t>(m_vertices.size());

            m_vertices.push_back({static_cast<float>(p1.x) + nx, static_cast<float>(p1.y) + ny, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
            m_vertices.push_back({static_cast<float>(p1.x) - nx, static_cast<float>(p1.y) - ny, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
            m_vertices.push_back({static_cast<float>(p2.x) - nx, static_cast<float>(p2.y) - ny, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
            m_vertices.push_back({static_cast<float>(p2.x) + nx, static_cast<float>(p2.y) + ny, 0.0f, 0.0f, c.r, c.g, c.b, c.a});

            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 1);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index + 3);
        }

        void draw_circle(const point& center, int radius, const color& fill, const color& /*border*/ = color::transparent()) override {
            int segments = 32;
            if (segments < 3) segments = 3;

            uint32_t center_index = static_cast<uint32_t>(m_vertices.size());

            m_vertices.push_back({static_cast<float>(center.x), static_cast<float>(center.y), 0.0f, 0.0f, fill.r, fill.g, fill.b, fill.a});

            for (int i = 0; i <= segments; ++i) {
                float angle = 2.0f * 3.14159265f * i / segments;
                float x = static_cast<float>(center.x) + radius * std::cos(angle);
                float y = static_cast<float>(center.y) + radius * std::sin(angle);

                m_vertices.push_back({x, y, 0.0f, 0.0f, fill.r, fill.g, fill.b, fill.a});
            }

            for (int i = 0; i < segments; ++i) {
                m_indices.push_back(center_index);
                m_indices.push_back(center_index + 1 + i);
                m_indices.push_back(center_index + 2 + i);
            }
        }

        void draw_path(const std::vector<point>& points, const color& c, int width = 1) override {
            if (points.size() < 2) return;

            for (size_t i = 0; i < points.size() - 1; ++i) {
                draw_line(points[i], points[i + 1], c, width);
            }
        }

        void begin_batch() override {
            m_in_batch = true;
        }

        void end_batch() override {
            m_in_batch = false;
            flush();
        }

        void flush() override {
            flush_batch();
        }

        size_t get_draw_call_count() const override { return m_draw_call_count; }
        size_t get_vertex_count() const override { return m_vertex_count; }

        void reset_stats() override {
            m_draw_call_count = 0;
            m_vertex_count = 0;
        }

        void push_scissor(const rect& r) override {
            m_scissor_stack.push(r);
            apply_scissor(r);
        }

        void pop_scissor() override {
            if (!m_scissor_stack.empty()) {
                m_scissor_stack.pop();
                if (!m_scissor_stack.empty()) {
                    apply_scissor(m_scissor_stack.top());
                } else {
                    glDisable(GL_SCISSOR_TEST);
                }
            }
        }

        rect get_current_scissor() const override {
            if (m_scissor_stack.empty()) {
                return {0, 0, m_current_width, m_current_height};
            }
            return m_scissor_stack.top();
        }

        ui_texture* create_texture(int width, int height, const void* data = nullptr) {
            GLuint texture_id;
            glGenTextures(1, &texture_id);
            glBindTexture(GL_TEXTURE_2D, texture_id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
            glBindTexture(GL_TEXTURE_2D, 0);

            return new rhi_ui_texture(texture_id, width, height);
        }

        void destroy_texture(ui_texture* texture) {
            delete texture;
        }

    private:
        GLuint m_vao;
        GLuint m_vbo;
        GLuint m_ibo;
        GLuint m_shader_program;
        GLint m_projection_location;
        GLint m_texture_location;
        GLuint m_current_texture;  // 当前绑定的纹理，用于批次刷新
        GLuint m_white_texture;    // 1x1 白色纹理，用于无纹理绘制

        int m_current_width;
        int m_current_height;
        float m_projection[16];

        std::vector<rhi_ui_vertex> m_vertices;
        std::vector<uint32_t> m_indices;
        std::stack<rect> m_scissor_stack;

        size_t m_draw_call_count;
        size_t m_vertex_count;
        bool m_in_batch;

        GLuint get_gl_texture_id(ui_texture* tex) {
            if (!tex) return 0;

            auto* rhi_tex = dynamic_cast<rhi_ui_texture*>(tex);
            if (rhi_tex) {
                return rhi_tex->get_gl_texture();
            }

            auto* impl_tex = dynamic_cast<rhi_ui_texture_impl*>(tex);
            if (impl_tex) {
                return impl_tex->get_gl_texture_id();
            }

            return 0;
        }

        bool create_shader_program() {
            // 确保有 OpenGL 上下文
            GLint current_program = 0;
            glGetIntegerv(GL_CURRENT_PROGRAM, &current_program);
            
            const char* vertex_shader_source = R"(
#version 460 core
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_tex_coord;
layout(location = 2) in vec4 a_color;

uniform mat4 u_projection;

out vec2 v_tex_coord;
out vec4 v_color;

void main() {
    gl_Position = u_projection * vec4(a_position, 0.0, 1.0);
    v_tex_coord = a_tex_coord;
    v_color = a_color;
}
)";

            const char* fragment_shader_source = R"(
#version 460 core
in vec2 v_tex_coord;
in vec4 v_color;

uniform sampler2D u_texture;

out vec4 frag_color;

void main() {
    vec4 tex_color = texture(u_texture, v_tex_coord);
    frag_color = v_color * tex_color;
}
)";

            GLuint vertex_shader = glCreateShader(GL_VERTEX_SHADER);
            glShaderSource(vertex_shader, 1, &vertex_shader_source, nullptr);
            glCompileShader(vertex_shader);

            GLint success;
            glGetShaderiv(vertex_shader, GL_COMPILE_STATUS, &success);
            if (!success) {
                char info_log[512];
                glGetShaderInfoLog(vertex_shader, 512, nullptr, info_log);
                print(MES::_err, std::string("<RHI_UI_Renderer> 顶点着色器编译失败: ") + info_log);
                glDeleteShader(vertex_shader);
                return false;
            }

            GLuint fragment_shader = glCreateShader(GL_FRAGMENT_SHADER);
            glShaderSource(fragment_shader, 1, &fragment_shader_source, nullptr);
            glCompileShader(fragment_shader);

            glGetShaderiv(fragment_shader, GL_COMPILE_STATUS, &success);
            if (!success) {
                char info_log[512];
                glGetShaderInfoLog(fragment_shader, 512, nullptr, info_log);
                print(MES::_err, std::string("<RHI_UI_Renderer> 片段着色器编译失败: ") + info_log);
                glDeleteShader(vertex_shader);
                glDeleteShader(fragment_shader);
                return false;
            }

            m_shader_program = glCreateProgram();
            glAttachShader(m_shader_program, vertex_shader);
            glAttachShader(m_shader_program, fragment_shader);
            glLinkProgram(m_shader_program);

            glGetProgramiv(m_shader_program, GL_LINK_STATUS, &success);
            if (!success) {
                char info_log[512];
                glGetProgramInfoLog(m_shader_program, 512, nullptr, info_log);
                print(MES::_err, std::string("<RHI_UI_Renderer> 着色器程序链接失败: ") + info_log);
                glDeleteShader(vertex_shader);
                glDeleteShader(fragment_shader);
                return false;
            }

            glDeleteShader(vertex_shader);
            glDeleteShader(fragment_shader);

            m_projection_location = glGetUniformLocation(m_shader_program, "u_projection");
            m_texture_location = glGetUniformLocation(m_shader_program, "u_texture");

            print(MES::_inf, "<RHI_UI_Renderer> 着色器初始化成功");
            return true;
        }

        void create_buffers() {
            glGenVertexArrays(1, &m_vao);
            glGenBuffers(1, &m_vbo);
            glGenBuffers(1, &m_ibo);

            glBindVertexArray(m_vao);

            glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
            glBufferData(GL_ARRAY_BUFFER, 65536 * sizeof(rhi_ui_vertex), nullptr, GL_STREAM_DRAW);

            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(rhi_ui_vertex), 
                                 reinterpret_cast<void*>(offsetof(rhi_ui_vertex, x)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(rhi_ui_vertex), 
                                 reinterpret_cast<void*>(offsetof(rhi_ui_vertex, u)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(rhi_ui_vertex), 
                                 reinterpret_cast<void*>(offsetof(rhi_ui_vertex, r)));

            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, 196608 * sizeof(uint32_t), nullptr, GL_STREAM_DRAW);

            glBindVertexArray(0);
            
            // 创建 1x1 白色纹理用于无纹理绘制
            glGenTextures(1, &m_white_texture);
            glBindTexture(GL_TEXTURE_2D, m_white_texture);
            unsigned char white_pixel[4] = {255, 255, 255, 255};
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white_pixel);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glBindTexture(GL_TEXTURE_2D, 0);
        }

        void apply_scissor(const rect& r) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(static_cast<GLint>(r.x), 
                     static_cast<GLint>(m_current_height - r.y - r.height),
                     static_cast<GLsizei>(r.width), 
                     static_cast<GLsizei>(r.height));
        }

        void add_rect_quad(const rect& r, const color& c) {
            // 从纹理模式切换到无纹理模式时刷新批次
            if (m_current_texture != 0 && !m_vertices.empty()) {
                flush_batch();
            }
            
            // 设置为无纹理模式（使用白色纹理）
            m_current_texture = 0;
            
            uint32_t base_index = static_cast<uint32_t>(m_vertices.size());

            m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y), 0.0f, 0.0f, c.r, c.g, c.b, c.a});
            m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y), 1.0f, 0.0f, c.r, c.g, c.b, c.a});
            m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), 1.0f, 1.0f, c.r, c.g, c.b, c.a});
            m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height), 0.0f, 1.0f, c.r, c.g, c.b, c.a});

            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 1);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index + 3);
        }

        void add_textured_quad(const rect& r, GLuint texture_id, const color& tint) {
            // 纹理变化时刷新批次（包括从无纹理切换到有纹理，或不同纹理之间切换）
            if (m_current_texture != texture_id && !m_vertices.empty()) {
                flush_batch();
            }
            
            m_current_texture = texture_id;

            uint32_t base_index = static_cast<uint32_t>(m_vertices.size());

            m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y), 0.0f, 0.0f, tint.r, tint.g, tint.b, tint.a});
            m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y), 1.0f, 0.0f, tint.r, tint.g, tint.b, tint.a});
            m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), 1.0f, 1.0f, tint.r, tint.g, tint.b, tint.a});
            m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height), 0.0f, 1.0f, tint.r, tint.g, tint.b, tint.a});

            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 1);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index + 3);
        }
        
        // 刷新当前批次到 GPU
        void flush_batch() {
            if (m_vertices.empty()) return;
            
            // 确保 OpenGL 状态正确
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_CULL_FACE);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            
            glUseProgram(m_shader_program);
            glUniformMatrix4fv(m_projection_location, 1, GL_FALSE, m_projection);
            glUniform1i(m_texture_location, 0);  // 设置纹理单元 0

            // 绑定当前纹理或白色纹理
            glActiveTexture(GL_TEXTURE0);
            if (m_current_texture != 0) {
                glBindTexture(GL_TEXTURE_2D, m_current_texture);
            } else {
                glBindTexture(GL_TEXTURE_2D, m_white_texture);
            }

            glBindVertexArray(m_vao);

            glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
            glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(rhi_ui_vertex), 
                        m_vertices.data(), GL_STREAM_DRAW);

            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, m_indices.size() * sizeof(uint32_t), 
                        m_indices.data(), GL_STREAM_DRAW);

            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(m_indices.size()), 
                          GL_UNSIGNED_INT, nullptr);

            m_draw_call_count++;
            m_vertex_count += m_vertices.size();
            
            m_vertices.clear();
            m_indices.clear();
            
            // 解绑纹理，防止状态污染
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
    };

}
