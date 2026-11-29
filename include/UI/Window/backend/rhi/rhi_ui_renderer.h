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
#include <cstdio>

namespace ui {
    class rhi_ui_font_impl;
    using rhi::utf8_decode_next;

    // 前向声明：OpenGL 状态 PIMPL（在 .cpp 中定义，避免公有头暴露 GL 类型）
    struct ui_renderer_opengl_state;
}

namespace ui {

    struct rhi_ui_vertex {
        float x, y;
        float u, v;
        uint8_t r, g, b, a;
    };

    // Phase 4c/4d: RHI 渲染资源集合
    // 当 m_rhi_device 可用时，使用这些 RHI 抽象资源替代直接 GL 调用
    struct rhi_rendering_resources {
        std::unique_ptr<rhi::shader> vertex_shader;
        std::unique_ptr<rhi::shader> fragment_shader;
        std::unique_ptr<rhi::graphics_pipeline> pipeline;
        std::unique_ptr<rhi::pipeline_layout> pipeline_layout;
        std::unique_ptr<rhi::render_pass> render_pass;
        std::unique_ptr<rhi::buffer> vertex_buffer;
        std::unique_ptr<rhi::buffer> index_buffer;
        std::unique_ptr<rhi::command_pool> command_pool;
        std::unique_ptr<rhi::command_buffer> command_buffer;
        bool valid = false;  // RHI 资源是否已初始化成功
    };

    class rhi_ui_renderer : public ui_renderer {
    public:
        rhi_ui_renderer();
        ~rhi_ui_renderer() override;

        bool initialize(int width, int height);
        // Phase 4a: RHI 设备感知初始化（后端无关，逐步替代直接 GL 调用）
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

        void reset_stats() override {
            m_draw_call_count = 0;
            m_vertex_count = 0;
        }

        void push_scissor(const rect& r) override;
        void pop_scissor() override;

        // RHI-only 模式下出图链路是否已接通。
        // 里程碑 A 已完成：DX12 的 RTV 绑定 / 资源 barrier / 纹理 SRV 根参数已接通，
        // flush 时正常录制命令（GL/RHI 与 DX12 均可出图）。
        bool rhi_output_ready() const;

        // DX12 清屏色（RHI-only 模式 begin_ui_render_pass 用）；GL 路径忽略
        void set_clear_color(const color& c);

        rect get_current_scissor() const override {
            if (m_scissor_stack.empty()) {
                return {0, 0, m_current_width, m_current_height};
            }
            return m_scissor_stack.top();
        }

        // P2-5: 返回 unique_ptr，调用方获取纹理所有权
        std::unique_ptr<ui_texture> create_texture(int width, int height, const void* data = nullptr);
        void destroy_texture(ui_texture* texture);

    private:
        // ===== OpenGL 状态 PIMPL（在 .cpp 中定义，避免公有头暴露 GL 类型）=====
        std::unique_ptr<ui_renderer_opengl_state> m_gl_state;
        // 纹理句柄（void*，GL 后端时为 GLuint cast）
        void* m_current_texture_handle = nullptr;
        void* m_white_texture_handle = nullptr;
        // uniform 位置（uint32_t，跨后端兼容）
        uint32_t m_projection_location = 0;
        uint32_t m_texture_location = 0;

        int m_current_width;
        int m_current_height;
        float m_projection[16];

        std::vector<rhi_ui_vertex> m_vertices;
        std::vector<uint32_t> m_indices;
        std::stack<rect> m_scissor_stack;

        size_t m_draw_call_count;
        size_t m_vertex_count;
        bool m_in_batch;

        // ===== RHI 抽象路径成员 =====
        rhi::device* m_rhi_device = nullptr; // Phase 4a: RHI 设备引用（可选，nullptr 时降级为直接 GL 调用）
        rhi_rendering_resources m_rhi_res;   // Phase 4c/4d: RHI 渲染资源
        // RHI-only 模式：由 initialize(w,h,device) 在 device 非空时置位。
        // 该模式下渲染器不得触碰任何裸 GL 调用（DX 窗口无 GL 上下文，触碰即 AV）；
        // 传统 GL 适配器（无 device）不受影响，仍走直接 GL 路径。
        bool m_rhi_only_mode = false;

        // ===== DX12 RHI-only 出图路径（里程碑A）=====
        // 批次纹理跟踪去 GL 化：句柄 = 纹理原生句柄（ID3D12Resource*），null = 白纹理
        void* m_dx_current_tex = nullptr;
        // 原生句柄 → rhi::texture 注册表（只增不减；destroy_texture 尽力反注册。
        // 查不到 ⇒ 回退白纹理，不崩溃）
        std::unordered_map<void*, rhi::texture*> m_dx_tex_registry;
        // 1x1 白色纹理（无纹理模式矩形/渐变/圆角采样）
        std::unique_ptr<rhi::texture> m_dx_white_tex;
        // DX 清屏色（set_clear_color 更新；begin_ui_render_pass 每帧首批清除用）
        float m_dx_clear_color[4] = {25.0f / 255.0f, 25.0f / 255.0f, 25.0f / 255.0f, 1.0f};
        // 本帧是否已执行过清色（多批次时仅首批 clear，避免抹除前序批次内容）
        bool m_dx_frame_cleared = false;
        // DX12：命令列表是否已在本帧 begin（统一提交模式：全帧一个命令列表，最后提交一次）
        bool m_dx_cmd_recording = false;

        // ===== SDF 着色器 =====
        uint32_t m_sdf_shader_program = 0;  // SDF 圆角矩形着色器程序
        uint32_t m_sdf_projection_loc = 0;  // u_projection uniform 位置
        uint32_t m_sdf_rect_loc = 0;        // u_rect uniform 位置 (x,y,w,h)
        uint32_t m_sdf_radius_loc = 0;      // u_radius uniform 位置
        uint32_t m_sdf_color_loc = 0;       // u_color uniform 位置
        uint32_t m_sdf_border_width_loc = 0;// u_border_width uniform 位置
        uint32_t m_sdf_border_color_loc = 0;// u_border_color uniform 位置
        bool m_sdf_shader_valid = false;    // SDF 着色器是否可用

        // ===== SDF 文本着色器 =====
        uint32_t m_sdf_text_shader = 0;     // SDF 文本着色器程序
        uint32_t m_sdf_text_projection_loc = 0;
        uint32_t m_sdf_text_texture_loc = 0;
        uint32_t m_sdf_text_color_loc = 0;
        uint32_t m_sdf_text_scale_loc = 0;  // SDF 缩放因子
        bool m_sdf_text_shader_valid = false;

        // ===== 辅助方法 =====
        void* get_texture_native_handle(ui_texture* tex);
        // DX 模式：把 RHI 纹理注册进句柄注册表（幂等；空指针安全）
        void register_dx_texture(rhi::texture* tex);
        bool create_shader_program();
        void create_buffers();
        void apply_scissor(const rect& r);
        void add_rect_quad(const rect& r, const color& c);
        void add_textured_quad(const rect& r, void* texture_id, const color& tint);
        // 支持自定义 UV 坐标的纹理四边形
        void add_textured_quad(const rect& r, void* texture_id, const color& tint,
                               float u0, float v0, float u1, float v1);
        // 圆角矩形三角化: 将圆角矩形分解为不相交的瓦片 + 4 个 1/4 圆盘（保持batch兼容）
        // 几何真值见 src/ui_rhi/ui_rhi_draw_state.h（make_rounded_tiles / rounded_rect_contains）
        void add_rounded_rect_vertices(const rect& r, int radius, const color& fill);
        // 角弧三角扇辅助（segments 由 corner_segment_count 按弦高误差自适应给出）
        void add_corner_arc(int cx, int cy, int radius, int start_deg, int end_deg,
                            const color& fill, int segments = 8);
        // SDF 圆角矩形（单 drawcall，着色器计算圆角）
        void draw_sdf_rounded_rect(const rect& r, int radius, const color& fill,
                                   const color& border = color::transparent(), int border_width = 0);
        // 渐变四边形（每顶点不同颜色，利用shader插值）
        void add_gradient_quad(const rect& r, const color& tl, const color& tr,
                               const color& bl, const color& br);
        // 阴影环带：只画在实体外侧，避免多层阴影压住内部填色
        void draw_shadow_ring(const rect& r, int grow, int offset_x, int offset_y,
                              const color& c);
        void flush_batch();

        // Phase 4c: 初始化 RHI 资源（着色器、管线、缓冲区）
        bool initialize_rhi_resources();
        // Phase 4d: RHI 路径刷新批次
        void flush_batch_rhi();
        // SDF 着色器初始化
        bool create_sdf_shader();
    };

}