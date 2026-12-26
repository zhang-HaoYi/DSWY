#pragma once

#include "../../core/ui_renderer.h"
#include "../../core/ui_types.h"
#include "rhi_ui_texture_impl.h"
#include "../../../../rhi/utils/utf8.h"
#include "../../../../rhi/device.h"
#include "../../../../rhi/resources.h"
#include <memory>
#include <vector>
#include <stack>
#include <string>
#include <unordered_map>

namespace ui {

    struct rhi_ui_vertex {
        float x, y;
        float u, v;
        uint8_t r, g, b, a;
    };

    // T4：RHI 渲染资源集合（全部经 rhi::device 抽象接口创建，GL/DX12 共用）
    struct rhi_rendering_resources {
        std::vector<std::unique_ptr<rhi::shader>> shaders;
        std::unique_ptr<rhi::graphics_pipeline> main_pipeline;
        std::unique_ptr<rhi::graphics_pipeline> sdf_pipeline;
        std::unique_ptr<rhi::graphics_pipeline> sdf_text_pipeline;
        std::unique_ptr<rhi::pipeline_layout> pipeline_layout;
        std::unique_ptr<rhi::render_pass> render_pass;
        std::unique_ptr<rhi::buffer> vertex_buffer;
        std::unique_ptr<rhi::buffer> index_buffer;
        std::unique_ptr<rhi::command_pool> command_pool;
        std::unique_ptr<rhi::command_buffer> command_buffer;
        bool valid = false;
    };

    class rhi_ui_renderer : public ui_renderer {
    public:
        rhi_ui_renderer();
        ~rhi_ui_renderer() override;

        bool initialize(int width, int height);
        bool initialize(int width, int height, rhi::device* device);
        void shutdown();
        void resize(int width, int height);
        void begin_frame();
        void end_frame();
        void clear(const color& c);
        void set_blend_mode(blend_mode mode) override;
        void draw_rect(const rect& r, const color& fill, const color& border = color::transparent(), int border_width = 0) override;
        void draw_text(const std::string& text, const point& p, ui_font* font, const color& c) override;
        void draw_texture(ui_texture* tex, const rect& dest, const rect* src = nullptr, const color& tint = color::white()) override;
        void draw_image(ui_texture* tex, const rect& dest, ui_scale_mode mode = ui_scale_mode::fit, float angle = 0.0f, const color& tint = color::white()) override;
        void draw_line(const point& p1, const point& p2, const color& c, int width = 1) override;
        void draw_circle(const point& center, int radius, const color& fill, const color& /*border*/ = color::transparent()) override;
        void draw_rounded_rect(const rect& r, int radius, const color& fill, const color& border = color::transparent(), int border_width = 0) override;
        void draw_shadow(const rect& r, int elevation, const color& shadow_color = color::from_hex(0x00000040), int offset_x = 1, int offset_y = 2) override;
        void draw_gradient_rect(const rect& r, const color& top_left, const color& top_right, const color& bottom_left, const color& bottom_right) override;
        void draw_path(const std::vector<point>& points, const color& c, int width = 1) override;
        void begin_batch() override;
        void end_batch() override;
        void flush() override;

        size_t get_draw_call_count() const override { return m_draw_call_count; }
        size_t get_vertex_count() const override { return m_vertex_count; }
        void reset_stats() override { m_draw_call_count = 0; m_vertex_count = 0; }

        void push_scissor(const rect& r) override;
        void pop_scissor() override;

        bool rhi_output_ready() const;
        void set_clear_color(const color& c);
        // 设置离屏渲染目标（附件化 framebuffer；传 nullptr 回默认回缓冲）
        void set_render_target(rhi::render_pass* rp, rhi::framebuffer* fb);

        rect get_current_scissor() const override {
            if (m_scissor_stack.empty()) return {0, 0, m_current_width, m_current_height};
            return m_scissor_stack.top();
        }

        std::unique_ptr<ui_texture> create_texture(int width, int height, const void* data = nullptr);
        void destroy_texture(ui_texture* texture);

    private:
        int m_current_width;
        int m_current_height;
        float m_projection[16];
        float m_clear_color[4] = {25.0f / 255.0f, 25.0f / 255.0f, 25.0f / 255.0f, 1.0f};

        std::vector<rhi_ui_vertex> m_vertices;
        std::vector<uint32_t> m_indices;
        std::stack<rect> m_scissor_stack;

        size_t m_draw_call_count;
        size_t m_vertex_count;
        bool m_in_batch;
        bool m_frame_cleared = false;
        bool m_scissor_enabled = false;

        rhi::device* m_rhi_device = nullptr;
        rhi::render_pass* m_target_render_pass = nullptr;
        rhi::framebuffer* m_target_framebuffer = nullptr;
        rhi_rendering_resources m_rhi_res;
        std::unique_ptr<rhi::texture> m_white_texture;
        std::unique_ptr<rhi::sampler> m_sampler;
        rhi::texture* m_current_texture = nullptr;    // nullptr = 白色纹理

        // 抽象 uniform 位置（GL = glGetUniformLocation；DX12 = b0 根常量浮点偏移）
        int m_projection_location = -1;
        int m_texture_location = -1;
        int m_sdf_projection_loc = -1, m_sdf_rect_loc = -1, m_sdf_radius_loc = -1;
        int m_sdf_color_loc = -1, m_sdf_border_width_loc = -1, m_sdf_border_color_loc = -1;
        int m_sdf_text_projection_loc = -1, m_sdf_text_texture_loc = -1;
        int m_sdf_text_color_loc = -1, m_sdf_text_scale_loc = -1;
        bool m_sdf_shader_valid = false;
        bool m_sdf_text_shader_valid = false;

        void* get_texture_native_handle(ui_texture* tex);
        bool initialize_rhi_resources();
        bool create_pipelines();
        void apply_scissor(const rect& r);
        void disable_scissor();
        void add_rect_quad(const rect& r, const color& c);
        void add_textured_quad(const rect& r, rhi::texture* tex, const color& tint);
        void add_textured_quad(const rect& r, rhi::texture* tex, const color& tint,
                               float u0, float v0, float u1, float v1);
        void add_rounded_rect_vertices(const rect& r, int radius, const color& fill);
        void add_corner_arc(int cx, int cy, int radius, int start_deg, int end_deg,
                            const color& fill, int segments = 8);
        void draw_sdf_rounded_rect(const rect& r, int radius, const color& fill,
                                   const color& border = color::transparent(), int border_width = 0);
        void draw_sdf_text(const std::string& text, const point& p, ui_font* font, const color& c);
        void add_gradient_quad(const rect& r, const color& tl, const color& tr,
                               const color& bl, const color& br);
        void draw_shadow_ring(const rect& r, int grow, int offset_x, int offset_y, const color& c);
        void flush_batch();
        void flush_batch_rhi();
        void begin_target_pass(rhi::command_buffer* cmd, bool clear);
        void apply_viewport_scissor(rhi::command_buffer* cmd);
    };

}
