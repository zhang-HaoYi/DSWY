#pragma once

#include "ui_types.h"
#include "ui_event.h"
#include <vector>
#include <memory>

namespace ui {

    // 前向声明
    class ui_font;
    class ui_texture;
    class ui_device;

    // 渲染器抽象接口
    class ui_renderer {
    public:
        virtual ~ui_renderer() = default;

        // ===== 渲染状态管理 =====

        // 设置混合模式
        virtual void set_blend_mode(blend_mode mode) = 0;

        // ===== 基础绘制命令 =====

        // 绘制矩形
        virtual void draw_rect(const rect& r, const color& fill, const color& border = color::transparent(), int border_width = 0) = 0;

        // 绘制文本
        virtual void draw_text(const std::string& text, const point& p, ui_font* font, const color& c) = 0;

        // 绘制纹理（低层 API，直接指定源区域）
        virtual void draw_texture(ui_texture* tex, const rect& dest, const rect* src = nullptr, const color& tint = color::white()) = 0;

        // 绘制图片（支持缩放模式和旋转，统一高层 API）
        // mode: 缩放模式（stretch/fit/fill/center）
        // angle: 旋转角度（度，0=不旋转）
        virtual void draw_image(ui_texture* tex, const rect& dest, ui_scale_mode mode = ui_scale_mode::fit, float angle = 0.0f, const color& tint = color::white()) = 0;

        // 绘制线条
        virtual void draw_line(const point& p1, const point& p2, const color& c, int width = 1) = 0;

        // 绘制圆形
        virtual void draw_circle(const point& center, int radius, const color& fill, const color& border = color::transparent()) = 0;

        // 绘制路径
        virtual void draw_path(const std::vector<point>& points, const color& c, int width = 1) = 0;

        // 绘制图标（icon_surface 为 SDL_Surface* 等平台原生 surface）
        virtual void draw_icon(const rect& dest, void* icon_surface) {}

        // ===== 新样式绘制命令 =====

        // 绘制圆角矩形（方案B: SDL2用几何组合/RHI用shader SDF）
        // radius: 圆角半径（px）；fill: 填充色；border: 边框色（透明=无边框）
        // border_width: 边框宽度（仅 border 非透明时有效）
        virtual void draw_rounded_rect(const rect& r, int radius, const color& fill,
            const color& border = color::transparent(), int border_width = 0) = 0;

        // 绘制阴影层
        // elevation: 阴影层级 (0-5, 越高阴影越大越深)
        // shadow_color: 阴影基色; offset_x/y: 阴影偏移方向
        virtual void draw_shadow(const rect& r, int elevation,
            const color& shadow_color = color::from_hex(0x00000040),
            int offset_x = 1, int offset_y = 2) = 0;

        // 绘制渐变矩形（四角颜色插值）
        virtual void draw_gradient_rect(const rect& r,
            const color& top_left, const color& top_right,
            const color& bottom_left, const color& bottom_right) = 0;

        // 简便版本: 垂直/水平渐变
        void draw_gradient_v(const rect& r, const color& top, const color& bottom) {
            draw_gradient_rect(r, top, top, bottom, bottom);
        }
        void draw_gradient_h(const rect& r, const color& left, const color& right) {
            draw_gradient_rect(r, left, right, left, right);
        }

        // ===== 批处理优化 =====

        // 开始批处理
        virtual void begin_batch() = 0;

        // 结束批处理
        virtual void end_batch() = 0;

        // 刷新渲染命令
        virtual void flush() = 0;

        // ===== 性能统计 =====

        // 获取绘制调用次数
        virtual size_t get_draw_call_count() const = 0;

        // 获取顶点数量
        virtual size_t get_vertex_count() const = 0;

        // 重置统计数据
        virtual void reset_stats() = 0;

        // ===== 高级功能 =====

        // 推入裁剪区域
        virtual void push_scissor(const rect& r) = 0;

        // 弹出裁剪区域
        virtual void pop_scissor() = 0;

        // 获取当前裁剪区域
        virtual rect get_current_scissor() const = 0;
    };

    // 字形数据结构
    struct ui_glyph {
        int width = 0;
        int height = 0;
        int x_offset = 0;
        int y_offset = 0;
        float advance_x = 0.0f;
        float advance_y = 0.0f;
        std::shared_ptr<ui_texture> texture = nullptr;
        // 图集UV坐标（非零时表示使用图集纹理的子区域）
        float uv_u0 = 0.0f, uv_v0 = 0.0f;
        float uv_u1 = 1.0f, uv_v1 = 1.0f;
        bool use_atlas_uv = false;
    };

    // 字体抽象接口
    class ui_font {
    public:
        virtual ~ui_font() = default;

        // 获取字形数据
        virtual bool get_glyph(char32_t codepoint, ui_glyph& glyph) = 0;

        // 测量文本尺寸
        virtual size measure_text(const std::string& text) = 0;

        // 获取字体大小
        virtual int get_font_size() const = 0;

        // 获取字体路径
        virtual const std::string& get_font_path() const = 0;

        // 获取行高
        virtual int get_line_height() const = 0;

        // 获取基线距离
        virtual int get_ascent() const = 0;

        // 获取下降距离
        virtual int get_descent() const = 0;

        // 获取原生句柄（平台相关）
        virtual void* get_native_handle() const = 0;
    };

    // 纹理抽象接口
    class ui_texture {
    public:
        virtual ~ui_texture() = default;

        // 获取纹理宽度
        virtual int get_width() const = 0;

        // 获取纹理高度
        virtual int get_height() const = 0;

        // 获取纹理格式
        virtual texture_format get_format() const = 0;

        // 更新纹理数据
        virtual bool update_data(const void* data, int width, int height, texture_format format) = 0;

        // 获取原生纹理句柄
        virtual void* get_native_handle() const = 0;
    };

    // 绘制命令结构（用于批处理）
    struct draw_command {
        primitive_type type = primitive_type::rect;
        rect bounds;
        color fill_color;
        color border_color;
        int border_width = 0;
        int border_radius = 0;          // 圆角半径（px）
        int elevation = 0;              // 阴影层级 (0-5)
        int shadow_offset_x = 1;        // 阴影X偏移
        int shadow_offset_y = 2;        // 阴影Y偏移
        color gradient_colors[4] = {};  // 渐变四角色（tl, tr, bl, br）
        ui_texture* texture = nullptr;
        ui_font* font = nullptr;
        std::string text;
        blend_mode blend = blend_mode::alpha;
    };

    // 渲染统计信息
    struct render_stats {
        size_t draw_calls = 0;
        size_t vertices = 0;
        size_t triangles = 0;
        size_t texture_binds = 0;
        size_t shader_binds = 0;
        float frame_time_ms = 0.0f;
    };

} // namespace ui
