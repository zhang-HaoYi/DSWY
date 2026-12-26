#include "../../../include/UI/Window/backend/rhi/rhi_ui_renderer.h"
#include "ui_rhi_draw_state.h"
#include "../../../include/UI/Window/backend/rhi/rhi_ui_font_impl.h"
#include "../../../include/UI/Window/backend/rhi/shaders/ui_main_shader.h"
#include "../../../include/UI/Window/backend/rhi/shaders/ui_sdf_shader.h"
#include "../../../include/UI/Window/backend/rhi/shaders/ui_sdf_text_shader.h"
#include "../../../include/rhi/active_device.h"
#include "../../../include/rhi/device.h"
#include "../../../include/rhi/resources.h"
#include "../../../include/message/print.hpp"

#include <cmath>
#include <algorithm>
#include <cstring>

namespace ui {

    using rhi::utf8_decode_next;

    static rhi::texture* rhi_texture_from_ui(ui_texture* tex) {
        if (!tex) return nullptr;
        if (auto* r = dynamic_cast<rhi_ui_texture*>(tex)) return r->get_rhi_texture();
        if (auto* b = dynamic_cast<rhi_backed_ui_texture*>(tex)) return b->get_rhi_texture();
        if (auto* a = dynamic_cast<atlas_texture*>(tex)) return a->get_rhi_texture();
        return nullptr;
    }

    rhi_ui_renderer::rhi_ui_renderer()
        : m_current_width(0), m_current_height(0),
          m_draw_call_count(0), m_vertex_count(0), m_in_batch(false) {
        for (int i = 0; i < 16; ++i) m_projection[i] = 0.0f;
    }

    rhi_ui_renderer::~rhi_ui_renderer() {
        shutdown();
    }

    bool rhi_ui_renderer::initialize(int width, int height) {
        return initialize(width, height, rhi::get_active_device());
    }

    bool rhi_ui_renderer::initialize(int width, int height, rhi::device* device) {
        m_rhi_device = device ? device : rhi::get_active_device();
        if (!m_rhi_device) {
            print(MES::_err, "<RHI_Renderer> 无活动 RHI 设备，UI 渲染器初始化失败");
            return false;
        }
        m_current_width = width;
        m_current_height = height;
        // 正交投影（屏幕像素 → NDC）：GL 与 D3D 视口都把 NDC y=+1 映射到屏幕顶部，
        // 屏幕坐标 y 向下，故两后端同式 y' = 1 - 2y/h（不可按后端翻转 y 符号，
        // 否则 DX12 画面上下颠倒）。
        m_projection[0] = 2.0f / width;
        m_projection[5] = -2.0f / height;
        m_projection[10] = -1.0f;
        m_projection[12] = -1.0f;
        m_projection[13] = 1.0f;
        m_projection[15] = 1.0f;

        if (!initialize_rhi_resources()) {
            shutdown();
            return false;
        }
        print(MES::_inf, "<RHI_Renderer> RHI 资源初始化成功, backend=" +
              std::to_string(static_cast<int>(m_rhi_device->get_backend_type())));
        return true;
    }

    bool rhi_ui_renderer::initialize_rhi_resources() {
        if (!m_rhi_device) return false;
        auto* dev = m_rhi_device;
        const bool is_dx = dev->get_backend_type() == rhi::backend_type::directx12;
        try {
            // 1. 着色器（GL 组合源码 / DX12 原生 HLSL）
            auto add_shader = [&](const std::string& code, const std::string& entry) -> rhi::shader* {
                auto sh = dev->create_shader(code, entry);
                rhi::shader* raw = sh.get();
                if (raw) m_rhi_res.shaders.push_back(std::move(sh));
                return raw;
            };

            rhi::shader* main_vs = nullptr;
            rhi::shader* main_fs = nullptr;
            rhi::shader* sdf_vs = nullptr;
            rhi::shader* sdf_fs = nullptr;
            rhi::shader* sdf_text_vs = nullptr;
            rhi::shader* sdf_text_fs = nullptr;
            if (is_dx) {
                main_vs = add_shader(rhi_shaders::k_ui_main_vs_hlsl, "main");
                main_fs = add_shader(rhi_shaders::k_ui_main_fs_hlsl, "main");
                sdf_vs = add_shader(rhi_shaders::k_ui_sdf_vs_hlsl, "main");
                sdf_fs = add_shader(rhi_shaders::k_ui_sdf_fs_hlsl, "main");
                sdf_text_vs = add_shader(rhi_shaders::k_ui_sdf_text_vs_hlsl, "main");
                sdf_text_fs = add_shader(rhi_shaders::k_ui_sdf_text_fs_hlsl, "main");
            } else {
                main_vs = add_shader(rhi_shaders::ui_main_combined_glsl(), "main");
                sdf_vs = add_shader(rhi_shaders::ui_sdf_combined_glsl(), "main");
                sdf_text_vs = add_shader(rhi_shaders::ui_sdf_text_combined_glsl(), "main");
            }
            if (!main_vs || !sdf_vs || !sdf_text_vs || (is_dx && (!main_fs || !sdf_fs || !sdf_text_fs))) {
                print(MES::_err, "<RHI_Renderer> 着色器编译失败: " +
                      (main_vs ? dev->get_shader_compile_log(*main_vs) : std::string("main_vs 为空")));
                return false;
            }

            // 2. 渲染通道与管线布局
            rhi::render_pass_create_info rp_info;
            rp_info.attachments.push_back({});
            rp_info.attachments[0].format = rhi::texture_format::r8g8b8a8_unorm;
            rp_info.attachments[0].color_load_op = rhi::load_op::load;
            rp_info.attachments[0].color_store_op = rhi::store_op::store;
            m_rhi_res.render_pass = dev->create_render_pass(rp_info);
            m_rhi_res.pipeline_layout = dev->create_pipeline_layout();

            // 3. 三条图形管线（主批 / SDF 圆角 / SDF 文本）
            rhi::graphics_pipeline_create_info info;
            info.name = "ui_main";
            info.vertex_input.bindings.push_back({0, sizeof(rhi_ui_vertex), false});
            info.vertex_input.attributes.push_back({0, 0, rhi::vertex_format::float32x2, offsetof(rhi_ui_vertex, x)});
            info.vertex_input.attributes.push_back({1, 0, rhi::vertex_format::float32x2, offsetof(rhi_ui_vertex, u)});
            info.vertex_input.attributes.push_back({2, 0, rhi::vertex_format::unorm8x4, offsetof(rhi_ui_vertex, r)});
            info.input_assembly.topology = rhi::primitive_topology::triangle_list;
            info.rasterization.cull_mode_ = rhi::cull_mode::none;
            info.depth_stencil.depth_test_enable = false;
            info.depth_stencil.depth_write_enable = false;
            rhi::color_blend_attachment_state blend;
            blend.blend_enable = true;
            blend.src_color_blend_factor = rhi::blend_factor::src_alpha;
            blend.dst_color_blend_factor = rhi::blend_factor::one_minus_src_alpha;
            blend.src_alpha_blend_factor = rhi::blend_factor::one;
            blend.dst_alpha_blend_factor = rhi::blend_factor::one_minus_src_alpha;
            info.color_blend.attachments.push_back(blend);
            info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);

            auto make_pipe = [&](const char* name, rhi::shader* vs, rhi::shader* fs) {
                rhi::graphics_pipeline_create_info ci = info;
                ci.name = name;
                return dev->create_graphics_pipeline(ci, vs, fs,
                                                     m_rhi_res.pipeline_layout.get(),
                                                     m_rhi_res.render_pass.get());
            };
            m_rhi_res.main_pipeline = make_pipe("ui_main", main_vs, is_dx ? main_fs : nullptr);
            m_rhi_res.sdf_pipeline = make_pipe("ui_sdf_rounded", sdf_vs, is_dx ? sdf_fs : nullptr);
            m_rhi_res.sdf_text_pipeline = make_pipe("ui_sdf_text", sdf_text_vs, is_dx ? sdf_text_fs : nullptr);
            if (!m_rhi_res.main_pipeline || !m_rhi_res.sdf_pipeline || !m_rhi_res.sdf_text_pipeline) {
                print(MES::_err, "<RHI_Renderer> 创建图形管线失败");
                return false;
            }

            // 4. 抽象 uniform 位置（GL: uniform location；DX12: b0 根常量浮点偏移）
            m_projection_location = dev->get_uniform_location(*main_vs, "u_projection");
            m_texture_location = dev->get_uniform_location(*main_vs, "u_texture");
            m_sdf_projection_loc = dev->get_uniform_location(*sdf_vs, "u_projection");
            m_sdf_rect_loc = dev->get_uniform_location(*sdf_vs, "u_rect");
            m_sdf_radius_loc = dev->get_uniform_location(*sdf_vs, "u_radius");
            m_sdf_color_loc = dev->get_uniform_location(*sdf_vs, "u_color");
            m_sdf_border_width_loc = dev->get_uniform_location(*sdf_vs, "u_border_width");
            m_sdf_border_color_loc = dev->get_uniform_location(*sdf_vs, "u_border_color");
            m_sdf_text_projection_loc = dev->get_uniform_location(*sdf_text_vs, "u_projection");
            m_sdf_text_texture_loc = dev->get_uniform_location(*sdf_text_vs, "u_texture");
            m_sdf_text_color_loc = dev->get_uniform_location(*sdf_text_vs, "u_color");
            m_sdf_text_scale_loc = dev->get_uniform_location(*sdf_text_vs, "u_sdf_scale");
            m_sdf_shader_valid = m_sdf_projection_loc >= 0 && m_sdf_rect_loc >= 0;
            m_sdf_text_shader_valid = m_sdf_text_projection_loc >= 0 && m_sdf_text_scale_loc >= 0;
            if (m_projection_location < 0) {
                print(MES::_err, "<RHI_Renderer> 未反射到 u_projection，编译日志: " +
                      dev->get_shader_compile_log(*main_vs));
                return false;
            }

            // 5. 顶点/索引缓冲与命令缓冲
            m_rhi_res.vertex_buffer = dev->create_buffer(65536 * sizeof(rhi_ui_vertex),
                rhi::buffer_type::vertex, rhi::buffer_usage::vertex_buffer, rhi::memory_property::host_visible);
            m_rhi_res.index_buffer = dev->create_buffer(196608 * sizeof(uint32_t),
                rhi::buffer_type::index, rhi::buffer_usage::index_buffer, rhi::memory_property::host_visible);
            m_rhi_res.command_pool = dev->create_command_pool();
            if (m_rhi_res.command_pool) m_rhi_res.command_buffer = m_rhi_res.command_pool->create_command_buffer();
            if (!m_rhi_res.vertex_buffer || !m_rhi_res.index_buffer || !m_rhi_res.command_buffer) return false;

            // 6. 1x1 白色纹理与线性/CLAMP 采样器（跨后端统一）
            m_white_texture = dev->create_texture(rhi::texture_type::texture_2d,
                rhi::texture_format::r8g8b8a8_unorm, rhi::extents3d{1, 1, 1}, 1, 1,
                rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst);
            static const uint8_t k_white[4] = {255, 255, 255, 255};
            if (m_white_texture) m_white_texture->upload_data(k_white);
            m_sampler = dev->create_sampler(rhi::filter_mode::linear, rhi::filter_mode::linear,
                rhi::address_mode::clamp_to_edge, rhi::address_mode::clamp_to_edge,
                rhi::address_mode::clamp_to_edge);
            if (!m_white_texture || !m_sampler) return false;

            m_rhi_res.valid = true;
            return true;
        } catch (const std::exception& e) {
            print(MES::_err, std::string("<RHI_Renderer> RHI 资源初始化异常: ") + e.what());
            return false;
        }
    }

    void rhi_ui_renderer::shutdown() {
        m_current_texture = nullptr;
        m_sampler.reset();
        m_white_texture.reset();
        m_rhi_res.command_buffer.reset();
        m_rhi_res.command_pool.reset();
        m_rhi_res.index_buffer.reset();
        m_rhi_res.vertex_buffer.reset();
        m_rhi_res.main_pipeline.reset();
        m_rhi_res.sdf_pipeline.reset();
        m_rhi_res.sdf_text_pipeline.reset();
        m_rhi_res.pipeline_layout.reset();
        m_rhi_res.render_pass.reset();
        m_rhi_res.shaders.clear();
        m_rhi_res.valid = false;
        m_rhi_device = nullptr;
        m_sdf_shader_valid = false;
        m_sdf_text_shader_valid = false;
    }

    void rhi_ui_renderer::resize(int width, int height) {
        m_current_width = width;
        m_current_height = height;
        m_projection[0] = 2.0f / width;
        m_projection[5] = -2.0f / height;
        m_projection[12] = -1.0f;
        m_projection[13] = 1.0f;
    }

    void rhi_ui_renderer::begin_frame() {
        // 帧初统一上传上一帧新打包的字形图集（每次仅一次全图上传，避免逐字形同步上传）
        glyph_atlas::flush_all_dirty();
        m_draw_call_count = 0;
        m_vertex_count = 0;
        m_vertices.clear();
        m_indices.clear();
        m_current_texture = nullptr;
        m_frame_cleared = false;
        m_scissor_enabled = false;
    }

    void rhi_ui_renderer::end_frame() {
        if (!m_vertices.empty()) {
            flush_batch();
        } else if (!m_frame_cleared) {
            // 空帧也清一次默认回缓冲：FLIP_DISCARD 交换链每帧丢弃旧内容
            const color clear_color(
                static_cast<uint8_t>(m_clear_color[0] * 255.0f + 0.5f),
                static_cast<uint8_t>(m_clear_color[1] * 255.0f + 0.5f),
                static_cast<uint8_t>(m_clear_color[2] * 255.0f + 0.5f),
                static_cast<uint8_t>(m_clear_color[3] * 255.0f + 0.5f));
            clear(clear_color);
        }
    }

    void rhi_ui_renderer::clear(const color& c) {
        set_clear_color(c);
        if (!m_rhi_res.valid || !m_rhi_res.command_buffer) return;
        auto* cmd = m_rhi_res.command_buffer.get();
        cmd->begin();
        begin_target_pass(cmd, true);
        if (m_target_render_pass && m_target_framebuffer) cmd->end_render_pass();
        else cmd->end_default_render_pass();
        cmd->end();
        cmd->submit_and_wait();
        m_frame_cleared = true;
    }

    void rhi_ui_renderer::set_clear_color(const color& c) {
        m_clear_color[0] = c.r / 255.0f;
        m_clear_color[1] = c.g / 255.0f;
        m_clear_color[2] = c.b / 255.0f;
        m_clear_color[3] = c.a / 255.0f;
    }

    void rhi_ui_renderer::set_render_target(rhi::render_pass* rp, rhi::framebuffer* fb) {
        m_target_render_pass = rp;
        m_target_framebuffer = fb;
    }

    void rhi_ui_renderer::begin_target_pass(rhi::command_buffer* cmd, bool clear) {
        if (m_target_render_pass && m_target_framebuffer) {
            cmd->begin_render_pass(*m_target_render_pass, *m_target_framebuffer);
            if (clear) {
                cmd->clear_framebuffer_attachment(*m_target_framebuffer, 0, rhi::clear_value::color_clear(
                    m_clear_color[0], m_clear_color[1], m_clear_color[2], m_clear_color[3]));
            }
        } else {
            cmd->begin_default_render_pass(m_clear_color, clear, false);
        }
    }

    void rhi_ui_renderer::set_blend_mode(blend_mode /*mode*/) {
        // T4：alpha 混合状态由管线预设，set_blend_state 在 flush 时经 RHI 统一设置
    }

    void rhi_ui_renderer::draw_rect(const rect& r, const color& fill, const color& border, int border_width) {
        if (fill.a > 0) add_rect_quad(r, fill);
        if (border.a > 0 && border_width > 0) {
            int bw = border_width;
            add_rect_quad({r.x, r.y, r.width, bw}, border);
            add_rect_quad({r.x, r.y + r.height - bw, r.width, bw}, border);
            add_rect_quad({r.x, r.y, bw, r.height}, border);
            add_rect_quad({r.x + r.width - bw, r.y, bw, r.height}, border);
        }
    }

    void rhi_ui_renderer::draw_text(const std::string& text, const point& p, ui_font* font, const color& c) {
        if (text.empty()) return;
        if (font) {
            auto* font_impl = dynamic_cast<class rhi_ui_font_impl*>(font);
            const bool use_sdf = font_impl && font_impl->get_sdf_mode() && m_sdf_text_shader_valid;
            if (use_sdf) {
                draw_sdf_text(text, p, font, c);
                return;
            }
            int x = p.x;
            int y = p.y + font->get_ascent();
            size_t index = 0;
            while (index < text.length()) {
                char32_t codepoint = utf8_decode_next(text, index);
                if (codepoint == 0) break;
                ui_glyph glyph;
                if (font->get_glyph(codepoint, glyph)) {
                    if (glyph.texture) {
                        rect glyph_rect = {x + glyph.x_offset, y + glyph.y_offset, glyph.width, glyph.height};
                        if (glyph.use_atlas_uv) {
                            rect src_rect;
                            src_rect.x = static_cast<int>(glyph.uv_u0 * glyph.texture->get_width());
                            src_rect.y = static_cast<int>(glyph.uv_v0 * glyph.texture->get_height());
                            src_rect.width = static_cast<int>((glyph.uv_u1 - glyph.uv_u0) * glyph.texture->get_width());
                            src_rect.height = static_cast<int>((glyph.uv_v1 - glyph.uv_v0) * glyph.texture->get_height());
                            draw_texture(glyph.texture.get(), glyph_rect, &src_rect, c);
                        } else {
                            draw_texture(glyph.texture.get(), glyph_rect, nullptr, c);
                        }
                    }
                    x += static_cast<int>(glyph.advance_x);
                }
            }
        } else {
            int x = p.x, y = p.y;
            size_t index = 0;
            int char_count = 0;
            while (index < text.length()) {
                char32_t codepoint = utf8_decode_next(text, index);
                if (codepoint == 0) break;
                rect char_rect = {x + char_count * 8, y, 7, 16};
                add_rect_quad(char_rect, c);
                char_count++;
            }
        }
    }

    void rhi_ui_renderer::draw_texture(ui_texture* tex, const rect& dest, const rect* src, const color& tint) {
        if (!tex) return;
        rhi::texture* rtex = rhi_texture_from_ui(tex);
        if (!rtex) return;
        if (src) {
            float tex_w = static_cast<float>(tex->get_width());
            float tex_h = static_cast<float>(tex->get_height());
            if (tex_w > 0.0f && tex_h > 0.0f) {
                float u0 = static_cast<float>(src->x) / tex_w;
                float v0 = static_cast<float>(src->y) / tex_h;
                float u1 = static_cast<float>(src->x + src->width) / tex_w;
                float v1 = static_cast<float>(src->y + src->height) / tex_h;
                add_textured_quad(dest, rtex, tint, u0, v0, u1, v1);
                return;
            }
        }
        add_textured_quad(dest, rtex, tint);
    }

    void rhi_ui_renderer::draw_image(ui_texture* tex, const rect& dest, ui_scale_mode mode, float angle, const color& tint) {
        if (!tex) return;
        rhi::texture* rtex = rhi_texture_from_ui(tex);
        if (!rtex) return;
        if (angle != 0.0f) {
            float cx = dest.x + dest.width / 2.0f;
            float cy = dest.y + dest.height / 2.0f;
            float rad = angle * 3.14159265f / 180.0f;
            float cos_a = std::cos(rad), sin_a = std::sin(rad);
            float hw = dest.width / 2.0f, hh = dest.height / 2.0f;
            float corners[4][2] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
            float uvs[4][2] = {{0,0}, {1,0}, {1,1}, {0,1}};
            uint32_t base_index = static_cast<uint32_t>(m_vertices.size());
            for (int i = 0; i < 4; ++i) {
                float rx = corners[i][0] * cos_a - corners[i][1] * sin_a;
                float ry = corners[i][0] * sin_a + corners[i][1] * cos_a;
                m_vertices.push_back({cx + rx, cy + ry, uvs[i][0], uvs[i][1],
                                     tint.r, tint.g, tint.b, tint.a});
            }
            m_indices.push_back(base_index); m_indices.push_back(base_index + 1); m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index); m_indices.push_back(base_index + 2); m_indices.push_back(base_index + 3);
            m_current_texture = rtex;
            return;
        }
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
        add_textured_quad(actual_dest, rtex, tint);
    }

    void rhi_ui_renderer::draw_line(const point& p1, const point& p2, const color& c, int width) {
        float dx = static_cast<float>(p2.x - p1.x);
        float dy = static_cast<float>(p2.y - p1.y);
        float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.001f) return;
        float thickness = static_cast<float>(width);
        float nx = -dy / len * thickness * 0.5f;
        float ny = dx / len * thickness * 0.5f;
        uint32_t base_index = static_cast<uint32_t>(m_vertices.size());
        m_vertices.push_back({static_cast<float>(p1.x) + nx, static_cast<float>(p1.y) + ny, 0, 0, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(p1.x) - nx, static_cast<float>(p1.y) - ny, 0, 0, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(p2.x) - nx, static_cast<float>(p2.y) - ny, 0, 0, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(p2.x) + nx, static_cast<float>(p2.y) + ny, 0, 0, c.r, c.g, c.b, c.a});
        m_indices.push_back(base_index); m_indices.push_back(base_index + 1); m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index); m_indices.push_back(base_index + 2); m_indices.push_back(base_index + 3);
    }

    void rhi_ui_renderer::draw_circle(const point& center, int radius, const color& fill, const color& /*border*/) {
        int segments = (std::max)(8, (std::min)(64, radius * 2));
        if (segments < 3) segments = 3;
        uint32_t center_index = static_cast<uint32_t>(m_vertices.size());
        m_vertices.push_back({static_cast<float>(center.x), static_cast<float>(center.y), 0, 0,
                              fill.r, fill.g, fill.b, fill.a});
        for (int i = 0; i <= segments; ++i) {
            float angle = 2.0f * 3.14159265f * i / segments;
            float x = static_cast<float>(center.x) + radius * std::cos(angle);
            float y = static_cast<float>(center.y) + radius * std::sin(angle);
            m_vertices.push_back({x, y, 0, 0, fill.r, fill.g, fill.b, fill.a});
        }
        for (int i = 0; i < segments; ++i) {
            m_indices.push_back(center_index);
            m_indices.push_back(center_index + 1 + i);
            m_indices.push_back(center_index + 2 + i);
        }
    }

    void rhi_ui_renderer::draw_rounded_rect(const rect& r, int radius, const color& fill,
        const color& border, int border_width) {
        int max_r = (std::min)(r.width, r.height) / 2;
        if (radius > max_r) radius = (std::max)(0, max_r);
        if (radius <= 0 || (fill.a == 0 && border.a == 0)) {
            draw_rect(r, fill, border, border_width);
            return;
        }
        if (m_sdf_shader_valid) {
            draw_sdf_rounded_rect(r, radius, fill, border, border_width);
            return;
        }
        if (m_current_texture != nullptr && !m_vertices.empty()) flush_batch();
        m_current_texture = nullptr;
        if (border.a > 0 && border_width > 0) {
            add_rounded_rect_vertices(r, radius, border);
            rect inner = {r.x + border_width, r.y + border_width,
                          r.width - 2 * border_width, r.height - 2 * border_width};
            if (inner.width > 0 && inner.height > 0 && fill.a > 0) {
                add_rounded_rect_vertices(inner, (std::max)(0, radius - border_width), fill);
            }
        } else if (fill.a > 0) {
            add_rounded_rect_vertices(r, radius, fill);
        }
    }

    void rhi_ui_renderer::draw_sdf_rounded_rect(const rect& r, int radius, const color& fill,
        const color& border, int border_width) {
        if (!m_sdf_shader_valid || !m_rhi_res.valid || r.width <= 0 || r.height <= 0) {
            draw_rounded_rect(r, radius, fill, border, border_width);
            return;
        }
        int max_r = (std::min)(r.width, r.height) / 2;
        if (radius > max_r) radius = (std::max)(0, max_r);
        if (radius <= 0) {
            draw_rect(r, fill, border, border_width);
            return;
        }
        if (!m_vertices.empty()) flush_batch();

        const rhi_ui_vertex verts[4] = {
            {static_cast<float>(r.x), static_cast<float>(r.y), 0, 0, 255, 255, 255, 255},
            {static_cast<float>(r.x + r.width), static_cast<float>(r.y), 1, 0, 255, 255, 255, 255},
            {static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), 1, 1, 255, 255, 255, 255},
            {static_cast<float>(r.x), static_cast<float>(r.y + r.height), 0, 1, 255, 255, 255, 255}
        };
        const uint32_t indices[6] = {0, 1, 2, 0, 2, 3};
        auto* vbuf = m_rhi_res.vertex_buffer.get();
        auto* ibuf = m_rhi_res.index_buffer.get();
        void* vdata = vbuf->map();
        void* idata = ibuf->map();
        if (!vdata || !idata) return;
        std::memcpy(vdata, verts, sizeof(verts));
        std::memcpy(idata, indices, sizeof(indices));
        vbuf->unmap();
        ibuf->unmap();

        auto* cmd = m_rhi_res.command_buffer.get();
        cmd->begin();
        begin_target_pass(cmd, !m_frame_cleared);
        m_frame_cleared = true;
        apply_viewport_scissor(cmd);
        cmd->set_blend_state(true);
        cmd->bind_graphics_pipeline(m_rhi_res.sdf_pipeline.get(), m_rhi_res.pipeline_layout.get());
        cmd->set_graphics_uniform_matrix4f(static_cast<uint32_t>(m_sdf_projection_loc), m_projection);
        const float rect_v[4] = {static_cast<float>(r.x), static_cast<float>(r.y),
                                 static_cast<float>(r.width), static_cast<float>(r.height)};
        cmd->set_graphics_uniform_vec4(static_cast<uint32_t>(m_sdf_rect_loc), rect_v);
        cmd->set_graphics_uniform_float(static_cast<uint32_t>(m_sdf_radius_loc), static_cast<float>(radius));
        const float fill_v[4] = {fill.r / 255.0f, fill.g / 255.0f, fill.b / 255.0f, fill.a / 255.0f};
        cmd->set_graphics_uniform_vec4(static_cast<uint32_t>(m_sdf_color_loc), fill_v);
        cmd->set_graphics_uniform_float(static_cast<uint32_t>(m_sdf_border_width_loc), static_cast<float>(border_width));
        const float border_v[4] = {border.r / 255.0f, border.g / 255.0f, border.b / 255.0f, border.a / 255.0f};
        cmd->set_graphics_uniform_vec4(static_cast<uint32_t>(m_sdf_border_color_loc), border_v);
        cmd->bind_graphics_texture(0, m_white_texture.get());
        cmd->bind_graphics_sampler(0, m_sampler.get());
        cmd->bind_vertex_buffer(0, *vbuf, 0, sizeof(rhi_ui_vertex));
        cmd->bind_index_buffer(*ibuf, 0, rhi::index_type::uint32);
        cmd->draw_indexed(6);
        if (m_target_render_pass && m_target_framebuffer) cmd->end_render_pass();
        else cmd->end_default_render_pass();
        cmd->end();
        cmd->submit_and_wait();
        m_draw_call_count++;
        m_vertex_count += 4;
    }

    void rhi_ui_renderer::draw_sdf_text(const std::string& text, const point& p, ui_font* font, const color& c) {
        if (!m_rhi_res.valid || !font) return;
        if (!m_vertices.empty()) flush_batch();
        std::vector<rhi_ui_vertex> glyph_verts;
        std::vector<uint32_t> glyph_indices;
        rhi::texture* atlas = nullptr;
        int x = p.x;
        int y = p.y + font->get_ascent();
        size_t index = 0;
        while (index < text.length()) {
            char32_t codepoint = utf8_decode_next(text, index);
            if (codepoint == 0) break;
            ui_glyph glyph;
            if (font->get_glyph(codepoint, glyph) && glyph.texture && glyph.use_atlas_uv) {
                rhi::texture* rtex = rhi_texture_from_ui(glyph.texture.get());
                if (rtex) atlas = rtex;
                rect glyph_rect = {x + glyph.x_offset, y + glyph.y_offset, glyph.width, glyph.height};
                float tex_w = static_cast<float>(glyph.texture->get_width());
                float tex_h = static_cast<float>(glyph.texture->get_height());
                float u0 = glyph.uv_u0, v0 = glyph.uv_v0, u1 = glyph.uv_u1, v1 = glyph.uv_v1;
                (void)tex_w; (void)tex_h;
                uint32_t base = static_cast<uint32_t>(glyph_verts.size());
                glyph_verts.push_back({static_cast<float>(glyph_rect.x), static_cast<float>(glyph_rect.y), u0, v0, 255, 255, 255, 255});
                glyph_verts.push_back({static_cast<float>(glyph_rect.x + glyph_rect.width), static_cast<float>(glyph_rect.y), u1, v0, 255, 255, 255, 255});
                glyph_verts.push_back({static_cast<float>(glyph_rect.x + glyph_rect.width), static_cast<float>(glyph_rect.y + glyph_rect.height), u1, v1, 255, 255, 255, 255});
                glyph_verts.push_back({static_cast<float>(glyph_rect.x), static_cast<float>(glyph_rect.y + glyph_rect.height), u0, v1, 255, 255, 255, 255});
                glyph_indices.push_back(base); glyph_indices.push_back(base + 1); glyph_indices.push_back(base + 2);
                glyph_indices.push_back(base); glyph_indices.push_back(base + 2); glyph_indices.push_back(base + 3);
            }
            x += static_cast<int>(glyph.advance_x);
        }
        if (glyph_verts.empty() || glyph_verts.size() * sizeof(rhi_ui_vertex) > m_rhi_res.vertex_buffer->get_size() ||
            glyph_indices.size() * sizeof(uint32_t) > m_rhi_res.index_buffer->get_size()) return;
        auto* vbuf = m_rhi_res.vertex_buffer.get();
        auto* ibuf = m_rhi_res.index_buffer.get();
        void* vdata = vbuf->map();
        void* idata = ibuf->map();
        if (!vdata || !idata) return;
        std::memcpy(vdata, glyph_verts.data(), glyph_verts.size() * sizeof(rhi_ui_vertex));
        std::memcpy(idata, glyph_indices.data(), glyph_indices.size() * sizeof(uint32_t));
        vbuf->unmap();
        ibuf->unmap();

        auto* cmd = m_rhi_res.command_buffer.get();
        cmd->begin();
        begin_target_pass(cmd, !m_frame_cleared);
        m_frame_cleared = true;
        apply_viewport_scissor(cmd);
        cmd->set_blend_state(true);
        cmd->bind_graphics_pipeline(m_rhi_res.sdf_text_pipeline.get(), m_rhi_res.pipeline_layout.get());
        cmd->set_graphics_uniform_matrix4f(static_cast<uint32_t>(m_sdf_text_projection_loc), m_projection);
        const float color_v[4] = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
        cmd->set_graphics_uniform_vec4(static_cast<uint32_t>(m_sdf_text_color_loc), color_v);
        cmd->set_graphics_uniform_float(static_cast<uint32_t>(m_sdf_text_scale_loc), 0.15f);
        cmd->bind_graphics_texture(0, atlas ? atlas : m_white_texture.get());
        cmd->bind_graphics_sampler(0, m_sampler.get());
        cmd->bind_vertex_buffer(0, *vbuf, 0, sizeof(rhi_ui_vertex));
        cmd->bind_index_buffer(*ibuf, 0, rhi::index_type::uint32);
        cmd->draw_indexed(static_cast<uint32_t>(glyph_indices.size()));
        if (m_target_render_pass && m_target_framebuffer) cmd->end_render_pass();
        else cmd->end_default_render_pass();
        cmd->end();
        cmd->submit_and_wait();
        m_draw_call_count++;
        m_vertex_count += glyph_verts.size();
    }

    void rhi_ui_renderer::draw_shadow(const rect& r, int elevation, const color& shadow_color, int offset_x, int offset_y) {
        if (elevation <= 0 || shadow_color.a == 0) return;
        if (elevation > 5) elevation = 5;
        static const float alpha_table[6][3] = {
            {0.00f, 0.00f, 0.00f}, {0.12f, 0.08f, 0.04f},
            {0.16f, 0.12f, 0.08f}, {0.19f, 0.15f, 0.10f},
            {0.22f, 0.18f, 0.12f}, {0.26f, 0.21f, 0.15f}
        };
        if (m_current_texture != nullptr && !m_vertices.empty()) flush_batch();
        m_current_texture = nullptr;
        const int base_spread = 1 + elevation;
        for (int layer = 0; layer < 3; layer++) {
            const float af = alpha_table[elevation][layer];
            if (af <= 0.0f) continue;
            const color lc = shadow_color.with_alpha(static_cast<uint8_t>(shadow_color.a * af));
            const int ring = base_spread - layer;
            if (ring <= 0) continue;
            const int grow = ring + layer * (base_spread / 2);
            draw_shadow_ring(r, grow, offset_x, offset_y, lc);
        }
    }

    void rhi_ui_renderer::draw_shadow_ring(const rect& r, int grow, int offset_x, int offset_y, const color& c) {
        if (grow <= 0 || c.a == 0 || r.width <= 0 || r.height <= 0) return;
        const int ox = offset_x, oy = offset_y;
        const rect outer(r.x + ox - grow, r.y + oy - grow, r.width + 2 * grow, r.height + 2 * grow);
        const rect inner(r.x + ox, r.y + oy, r.width, r.height);
        add_rect_quad(rect(outer.x, outer.y, outer.width, inner.y - outer.y), c);
        add_rect_quad(rect(outer.x, inner.get_bottom(), outer.width, outer.get_bottom() - inner.get_bottom()), c);
        add_rect_quad(rect(outer.x, inner.y, inner.x - outer.x, inner.height), c);
        add_rect_quad(rect(inner.get_right(), inner.y, outer.get_right() - inner.get_right(), inner.height), c);
    }

    void rhi_ui_renderer::draw_gradient_rect(const rect& r,
        const color& top_left, const color& top_right, const color& bottom_left, const color& bottom_right) {
        if (r.width <= 0 || r.height <= 0) return;
        if (m_current_texture != nullptr && !m_vertices.empty()) flush_batch();
        m_current_texture = nullptr;
        add_gradient_quad(r, top_left, top_right, bottom_left, bottom_right);
    }

    void rhi_ui_renderer::draw_path(const std::vector<point>& points, const color& c, int width) {
        if (points.size() < 2) return;
        for (size_t i = 0; i < points.size() - 1; ++i) draw_line(points[i], points[i + 1], c, width);
    }

    void rhi_ui_renderer::begin_batch() { m_in_batch = true; }
    void rhi_ui_renderer::end_batch() { m_in_batch = false; flush(); }
    void rhi_ui_renderer::flush() { flush_batch(); }

    void rhi_ui_renderer::push_scissor(const rect& r) {
        const rect prev = m_scissor_stack.empty()
            ? rect(0, 0, m_current_width, m_current_height)
            : m_scissor_stack.top();
        const rect next = ui::rhi_detail::nested_scissor(
            m_scissor_stack.empty() ? nullptr : &m_scissor_stack.top(), r);
        if (ui::rhi_detail::needs_flush_before_scissor_switch(!m_vertices.empty(), prev, next)) {
            flush_batch();
        }
        m_scissor_stack.push(next);
        apply_scissor(next);
    }

    void rhi_ui_renderer::pop_scissor() {
        if (m_scissor_stack.empty()) return;
        if (!m_vertices.empty()) flush_batch();
        m_scissor_stack.pop();
        if (!m_scissor_stack.empty()) apply_scissor(m_scissor_stack.top());
        else disable_scissor();
    }

    std::unique_ptr<ui_texture> rhi_ui_renderer::create_texture(int width, int height, const void* data) {
        auto* dev = m_rhi_device ? m_rhi_device : rhi::get_active_device();
        if (!dev) return nullptr;
        rhi::extents3d ext = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
        auto rhi_tex = dev->create_texture(rhi::texture_type::texture_2d,
            rhi::texture_format::r8g8b8a8_unorm, ext, 1, 1,
            rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst);
        if (!rhi_tex) return nullptr;
        if (data) rhi_tex->upload_data(data);
        return std::make_unique<rhi_ui_texture>(std::move(rhi_tex), width, height);
    }

    void rhi_ui_renderer::destroy_texture(ui_texture* texture) { delete texture; }

    void* rhi_ui_renderer::get_texture_native_handle(ui_texture* tex) {
        if (rhi::texture* rt = rhi_texture_from_ui(tex)) return rt->get_native_handle();
        return nullptr;
    }

    void rhi_ui_renderer::apply_scissor(const rect& r) { m_scissor_enabled = true; (void)r; }
    void rhi_ui_renderer::disable_scissor() { m_scissor_enabled = false; }

    void rhi_ui_renderer::add_rect_quad(const rect& r, const color& c) {
        if (m_current_texture != nullptr && !m_vertices.empty()) flush_batch();
        m_current_texture = nullptr;
        uint32_t base_index = static_cast<uint32_t>(m_vertices.size());
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y), 0, 0, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y), 1, 0, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), 1, 1, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height), 0, 1, c.r, c.g, c.b, c.a});
        m_indices.push_back(base_index); m_indices.push_back(base_index + 1); m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index); m_indices.push_back(base_index + 2); m_indices.push_back(base_index + 3);
    }

    void rhi_ui_renderer::add_textured_quad(const rect& r, rhi::texture* tex, const color& tint) {
        if (m_current_texture != tex && !m_vertices.empty()) flush_batch();
        m_current_texture = tex;
        uint32_t base_index = static_cast<uint32_t>(m_vertices.size());
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y), 0, 0, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y), 1, 0, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), 1, 1, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height), 0, 1, tint.r, tint.g, tint.b, tint.a});
        m_indices.push_back(base_index); m_indices.push_back(base_index + 1); m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index); m_indices.push_back(base_index + 2); m_indices.push_back(base_index + 3);
    }

    void rhi_ui_renderer::add_textured_quad(const rect& r, rhi::texture* tex, const color& tint,
                                              float u0, float v0, float u1, float v1) {
        if (m_current_texture != tex && !m_vertices.empty()) flush_batch();
        m_current_texture = tex;
        uint32_t base_index = static_cast<uint32_t>(m_vertices.size());
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y), u0, v0, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y), u1, v0, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), u1, v1, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height), u0, v1, tint.r, tint.g, tint.b, tint.a});
        m_indices.push_back(base_index); m_indices.push_back(base_index + 1); m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index); m_indices.push_back(base_index + 2); m_indices.push_back(base_index + 3);
    }

    void rhi_ui_renderer::add_rounded_rect_vertices(const rect& r, int radius, const color& fill) {
        if (fill.a == 0 || r.width <= 0 || r.height <= 0) return;
        const ui::rhi_detail::rounded_tiles t = ui::rhi_detail::make_rounded_tiles(r, radius);
        if (t.radius <= 0) { add_rect_quad(r, fill); return; }
        add_rect_quad(t.center, fill);
        add_rect_quad(t.top, fill);
        add_rect_quad(t.bottom, fill);
        add_rect_quad(t.left, fill);
        add_rect_quad(t.right, fill);
        const int seg = ui::rhi_detail::corner_segment_count(t.radius);
        add_corner_arc(t.corner_centers[0].x, t.corner_centers[0].y, t.radius, 180, 270, fill, seg);
        add_corner_arc(t.corner_centers[1].x, t.corner_centers[1].y, t.radius, 270, 360, fill, seg);
        add_corner_arc(t.corner_centers[2].x, t.corner_centers[2].y, t.radius,   0,  90, fill, seg);
        add_corner_arc(t.corner_centers[3].x, t.corner_centers[3].y, t.radius,  90, 180, fill, seg);
    }

    void rhi_ui_renderer::add_corner_arc(int cx, int cy, int radius, int start_deg, int end_deg,
                                         const color& fill, int segments) {
        if (radius <= 0) return;
        if (segments < 2) segments = 2;
        float start_rad = start_deg * 3.14159265f / 180.0f;
        float end_rad = end_deg * 3.14159265f / 180.0f;
        if (end_rad <= start_rad) end_rad += 2.0f * 3.14159265f;
        float step = (end_rad - start_rad) / static_cast<float>(segments);
        uint32_t center_idx = static_cast<uint32_t>(m_vertices.size());
        m_vertices.push_back({static_cast<float>(cx), static_cast<float>(cy), 0, 0, fill.r, fill.g, fill.b, fill.a});
        for (int i = 0; i <= segments; ++i) {
            float a = start_rad + step * i;
            float x = static_cast<float>(cx) + static_cast<float>(radius) * std::cos(a);
            float y = static_cast<float>(cy) + static_cast<float>(radius) * std::sin(a);
            m_vertices.push_back({x, y, 0, 0, fill.r, fill.g, fill.b, fill.a});
        }
        for (int i = 0; i < segments; ++i) {
            m_indices.push_back(center_idx);
            m_indices.push_back(center_idx + 1 + i);
            m_indices.push_back(center_idx + 2 + i);
        }
    }

    void rhi_ui_renderer::add_gradient_quad(const rect& r,
        const color& tl, const color& tr, const color& bl, const color& br) {
        uint32_t base_idx = static_cast<uint32_t>(m_vertices.size());
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y), 0, 0, tl.r, tl.g, tl.b, tl.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y), 1, 0, tr.r, tr.g, tr.b, tr.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), 1, 1, br.r, br.g, br.b, br.a});
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height), 0, 1, bl.r, bl.g, bl.b, bl.a});
        m_indices.push_back(base_idx); m_indices.push_back(base_idx + 1); m_indices.push_back(base_idx + 2);
        m_indices.push_back(base_idx); m_indices.push_back(base_idx + 2); m_indices.push_back(base_idx + 3);
    }

    void rhi_ui_renderer::flush_batch() { flush_batch_rhi(); }

    bool rhi_ui_renderer::rhi_output_ready() const {
        return m_rhi_res.valid && m_rhi_device != nullptr;
    }

    // RHI 唯一出图路径（GL 与 DX12 共用，无任何后端特判或具体类型 downcast）
    void rhi_ui_renderer::flush_batch_rhi() {
        if (m_vertices.empty() || !rhi_output_ready()) {
            m_vertices.clear();
            m_indices.clear();
            return;
        }
        const size_t vertex_bytes = m_vertices.size() * sizeof(rhi_ui_vertex);
        const size_t index_bytes = m_indices.size() * sizeof(uint32_t);
        auto* vbuf = m_rhi_res.vertex_buffer.get();
        auto* ibuf = m_rhi_res.index_buffer.get();
        if (vertex_bytes > vbuf->get_size() || index_bytes > ibuf->get_size()) {
            print(MES::_war, "<RHI_Renderer> 批次超出顶点/索引缓冲容量，丢弃本批");
            m_vertices.clear();
            m_indices.clear();
            return;
        }
        void* vdata = vbuf->map();
        if (vdata) { std::memcpy(vdata, m_vertices.data(), vertex_bytes); vbuf->unmap(); }
        void* idata = ibuf->map();
        if (idata) { std::memcpy(idata, m_indices.data(), index_bytes); ibuf->unmap(); }
        if (!vdata || !idata) {
            m_vertices.clear();
            m_indices.clear();
            return;
        }

        auto* cmd = m_rhi_res.command_buffer.get();
        cmd->begin();
        begin_target_pass(cmd, !m_frame_cleared);
        m_frame_cleared = true;
        apply_viewport_scissor(cmd);
        cmd->set_blend_state(true);
        cmd->bind_graphics_pipeline(m_rhi_res.main_pipeline.get(), m_rhi_res.pipeline_layout.get());
        cmd->set_graphics_uniform_matrix4f(static_cast<uint32_t>(m_projection_location), m_projection);
        if (m_texture_location >= 0) {
            cmd->set_graphics_uniform_int(static_cast<uint32_t>(m_texture_location), 0);
        }
        cmd->bind_graphics_texture(0, m_current_texture ? m_current_texture : m_white_texture.get());
        cmd->bind_graphics_sampler(0, m_sampler.get());
        cmd->bind_vertex_buffer(0, *vbuf, 0, sizeof(rhi_ui_vertex));
        cmd->bind_index_buffer(*ibuf, 0, rhi::index_type::uint32);
        cmd->draw_indexed(static_cast<uint32_t>(m_indices.size()));
        if (m_target_render_pass && m_target_framebuffer) cmd->end_render_pass();
        else cmd->end_default_render_pass();
        cmd->end();
        cmd->submit_and_wait();

        m_draw_call_count++;
        m_vertex_count += m_vertices.size();
        m_vertices.clear();
        m_indices.clear();
    }

    void rhi_ui_renderer::apply_viewport_scissor(rhi::command_buffer* cmd) {
        if (!cmd) return;
        cmd->set_viewport(0, 0, static_cast<float>(m_current_width), static_cast<float>(m_current_height));
        const rect sc = get_current_scissor();
        const int32_t sx = (std::max)(0, sc.x);
        const int32_t sy = (std::max)(0, sc.y);
        const uint32_t sw = static_cast<uint32_t>((std::max)(0, (std::min)(sc.width, m_current_width - sx)));
        const uint32_t sh = static_cast<uint32_t>((std::max)(0, (std::min)(sc.height, m_current_height - sy)));
        cmd->set_scissor(sx, sy, sw, sh);
    }

} // namespace ui