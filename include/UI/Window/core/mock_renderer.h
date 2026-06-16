#pragma once

// P3-3: Mock 渲染器 — 无窗口控件单元测试
// 实现 ui_renderer 全部纯虚方法（空操作），用于：
// - 控件逻辑测试（无需创建 SDL 窗口）
// - 控件属性验证（bounds、enabled、visible 等）
// - 事件模拟测试（构造 ui_event 送入控件）
// - 快照回归测试（绘制命令录制 + 断言）

#include "../core/ui_renderer.h"
#include <vector>
#include <string>

namespace ui {

/**
 * @brief Mock 字体 — 返回固定度量值
 */
class mock_font : public ui_font {
public:
    explicit mock_font(int font_size = 16) : m_font_size(font_size) {}

    bool get_glyph(char32_t /*codepoint*/, ui_glyph& glyph) override {
        glyph.width = m_font_size;
        glyph.height = m_font_size;
        glyph.advance_x = static_cast<float>(m_font_size);
        glyph.advance_y = 0.0f;
        return true;
    }

    size measure_text(const std::string& text) override {
        // 等宽字体近似：每个字符 font_size * 0.6 像素宽
        int w = static_cast<int>(text.size() * m_font_size * 3 / 5);
        return {w, m_font_size};
    }

    int get_font_size() const override { return m_font_size; }
    const std::string& get_font_path() const override {
        static const std::string path = "mock://font.ttf";
        return path;
    }
    int get_line_height() const override { return m_font_size + 4; }
    int get_ascent() const override { return m_font_size - 2; }
    int get_descent() const override { return 2; }
    void* get_native_handle() const override { return nullptr; }

private:
    int m_font_size;
};

/**
 * @brief Mock 纹理 — 返回固定尺寸
 */
class mock_texture : public ui_texture {
public:
    mock_texture(int w = 0, int h = 0) : m_width(w), m_height(h) {}

    int get_width() const override { return m_width; }
    int get_height() const override { return m_height; }
    texture_format get_format() const override { return texture_format::rgba8; }
    bool update_data(const void*, int w, int h, texture_format) override {
        m_width = w; m_height = h;
        return true;
    }
    void* get_native_handle() const override { return nullptr; }

private:
    int m_width, m_height;
};

/**
 * @brief Mock 渲染器 — 无操作 + 绘制命令录制
 *
 * 所有绘制方法为空操作，但可选择录制 draw_command 到日志。
 * 用于在无 SDL 窗口环境下测试控件逻辑。
 *
 * 用法示例：
 * @code
 *   mock_renderer renderer;
 *   button btn;
 *   btn.set_bounds({10, 10, 100, 30});
 *   btn.set_text("Click Me");
 *   btn.render(&renderer);  // 不崩溃 = 通过
 *
 *   // 验证绘制命令
 *   ASSERT_EQ(renderer.draw_call_count(), 2);  // bg + text
 *   auto& cmds = renderer.get_commands();
 *   ASSERT_EQ(cmds[0].type, primitive_type::rounded_rect);
 * @endcode
 */
class mock_renderer : public ui_renderer {
public:
    // ===== 绘制命令录制 =====

    struct recorded_command {
        primitive_type type;
        rect bounds;
        std::string text;
        color fill;
        color border;
        int border_width = 0;
        int radius = 0;
    };

    const std::vector<recorded_command>& get_commands() const { return m_commands; }
    void clear_commands() { m_commands.clear(); }
    size_t draw_call_count() const { return m_commands.size(); }

    // ===== 调试控制 =====
    bool verbose = false;  // 设为 true 打印每个绘制调用

    // ===== ui_renderer 接口实现 =====

    void set_blend_mode(blend_mode) override {}

    void draw_rect(const rect& r, const color& fill, const color& border, int bw) override {
        record(primitive_type::rect, r, "", fill, border, bw);
    }

    void draw_text(const std::string& text, const point& p, ui_font*, const color& c) override {
        recorded_command cmd;
        cmd.type = primitive_type::text;
        cmd.bounds = {p.x, p.y, 0, 0};
        cmd.text = text;
        cmd.fill = c;
        m_commands.push_back(std::move(cmd));
    }

    void draw_texture(ui_texture*, const rect& dest, const rect*, const color&) override {
        record(primitive_type::rect, dest);
    }

    void draw_image(ui_texture*, const rect& dest, ui_scale_mode, float, const color&) override {
        record(primitive_type::rect, dest);
    }

    void draw_line(const point& p1, const point& p2, const color& c, int w) override {
        rect r(p1.x, p1.y, p2.x - p1.x, p2.y - p1.y);
        record(primitive_type::line, r, "", c, c, w);
    }

    void draw_circle(const point& center, int radius, const color& fill, const color& border) override {
        rect r(center.x - radius, center.y - radius, radius * 2, radius * 2);
        record(primitive_type::circle, r, "", fill, border);
    }

    void draw_path(const std::vector<point>& points, const color& c, int w) override {
        if (!points.empty()) {
            rect r(points[0].x, points[0].y, 0, 0);
            record(primitive_type::path, r, "", c, c, w);
        }
    }

    void draw_rounded_rect(const rect& r, int radius, const color& fill, const color& border, int bw) override {
        auto cmd = make_cmd(primitive_type::rounded_rect, r, "", fill, border, bw);
        cmd.radius = radius;
        m_commands.push_back(std::move(cmd));
    }

    void draw_shadow(const rect& r, int, const color&, int, int) override {
        record(primitive_type::rect, r);  // 简化：shadow 录制为普通 rect
    }

    void draw_gradient_rect(const rect& r, const color& tl, const color& tr, const color& bl, const color& br) override {
        recorded_command cmd;
        cmd.type = primitive_type::gradient_rect;
        cmd.bounds = r;
        cmd.fill = tl;  // 简化：只记录左上角颜色
        m_commands.push_back(std::move(cmd));
    }

    void begin_batch() override {}
    void end_batch() override {}
    void flush() override {}

    size_t get_draw_call_count() const override { return m_commands.size(); }
    size_t get_vertex_count() const override { return m_commands.size() * 4; }
    void reset_stats() override { m_commands.clear(); }

    void push_scissor(const rect&) override { m_scissor_depth++; }
    void pop_scissor() override { if (m_scissor_depth > 0) m_scissor_depth--; }
    rect get_current_scissor() const override { return m_scissor_stack.empty() ? rect{} : m_scissor_stack.back(); }

    int get_scissor_depth() const { return m_scissor_depth; }

private:
    void record(primitive_type type, const rect& r, const std::string& text = "",
                const color& fill = {}, const color& border = {}, int bw = 0) {
        m_commands.push_back(make_cmd(type, r, text, fill, border, bw));
    }

    recorded_command make_cmd(primitive_type type, const rect& r, const std::string& text,
                              const color& fill, const color& border, int bw = 0) {
        recorded_command cmd;
        cmd.type = type;
        cmd.bounds = r;
        cmd.text = text;
        cmd.fill = fill;
        cmd.border = border;
        cmd.border_width = bw;
        return cmd;
    }

    std::vector<recorded_command> m_commands;
    int m_scissor_depth = 0;
    std::vector<rect> m_scissor_stack;
};

} // namespace ui
