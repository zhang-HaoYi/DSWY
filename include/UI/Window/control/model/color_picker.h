#pragma once

// 颜色选择器控件 - HSV 选色 v1.0
// 组成：色相环（外/内半径可配）+ SV 方块（饱和度/明度）+ 预览条 + 标签
// 来源：examples/大庚剑阵 的手绘调色盘提炼下沉为原生控件
//
// 设计要点：
//   * 纯 ui_renderer 图元绘制（draw_line 近似扇形环 + 渐变线叠 SV 方块），
//     与后端无关（SDL2 / GL / DX 均可用）
//   * 交互：色相环/SV 方块均支持按下拖动（拖动中允许指针移出控件范围）
//   * 回调 on_change(h, s, v)：拖动选色时实时触发；set_hsv 编程设值也触发
//   * 内部布局由 ring_outer/inner/sv_size 派生，set_bounds 后自动适配
//   * HSV ↔ RGB 转换内聚为静态工具，供外部复用

#include "../base.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include <cmath>
#include <functional>
#include <string>

namespace ui {
namespace control {

class color_picker : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::color_picker;
    }

    static control_base* create() { return new color_picker(); }

    color_picker() = default;

    control_type get_type() const override {
        return control_type::color_picker;
    }

    // ===== HSV ↔ RGB（静态工具，供外部复用） =====
    // h/s/v 均为 0~1；输出 r/g/b 为 0~255
    static void hsv_to_rgb(float h, float s, float v, uint8_t& r, uint8_t& g, uint8_t& b) {
        float c = v * s;
        float x = c * (1.0f - std::abs(std::fmod(h * 6.0f, 2.0f) - 1.0f));
        float m = v - c;
        float r1, g1, b1;
        int sector = static_cast<int>(std::floor(h * 6.0f)) % 6;
        switch (sector) {
            case 0: r1 = c; g1 = x; b1 = 0; break;
            case 1: r1 = x; g1 = c; b1 = 0; break;
            case 2: r1 = 0; g1 = c; b1 = x; break;
            case 3: r1 = 0; g1 = x; b1 = c; break;
            case 4: r1 = x; g1 = 0; b1 = c; break;
            default: r1 = c; g1 = 0; b1 = x; break;
        }
        r = static_cast<uint8_t>((r1 + m) * 255.0f);
        g = static_cast<uint8_t>((g1 + m) * 255.0f);
        b = static_cast<uint8_t>((b1 + m) * 255.0f);
    }

    // ===== 值管理 =====
    void set_hsv(float h, float s, float v) {
        h = wrap_hue(h);
        s = clamp01(s);
        v = clamp01(v);
        if (h == m_hue && s == m_sat && v == m_val) return;
        m_hue = h; m_sat = s; m_val = v;
        if (on_change_handler_) on_change_handler_(m_hue, m_sat, m_val);
    }

    float hue() const { return m_hue; }
    float saturation() const { return m_sat; }
    float value() const { return m_val; }

    /// 获取当前颜色的 RGB（0~255）
    void get_rgb(uint8_t& r, uint8_t& g, uint8_t& b) const {
        hsv_to_rgb(m_hue, m_sat, m_val, r, g, b);
    }

    // ===== 回调 =====
    // 拖动色相环/SV 方块或 set_hsv 时触发
    using change_handler = std::function<void(float h, float s, float v)>;
    void on_change(change_handler handler) { on_change_handler_ = std::move(handler); }

    // ===== 几何配置 =====
    // 色相环外/内半径与 SV 方块边长；推荐控件尺寸由 preferred_size() 派生
    void set_ring_radii(float outer, float inner) {
        m_ring_outer = outer;
        m_ring_inner = inner < outer ? inner : outer * 0.75f;
    }
    void set_sv_size(float sz) { m_sv_size = sz; }
    float ring_outer() const { return m_ring_outer; }
    float ring_inner() const { return m_ring_inner; }
    float sv_size() const { return m_sv_size; }

    /// 内边距（环心/SV 方块到控件边缘的留白，含指示器余量）
    static constexpr float k_pad = 10.0f;

    /// 推荐内容尺寸（含上下预览条与标签）
    float preferred_width() const {
        return k_pad * 2 + m_ring_outer * 2 + 15 + m_sv_size;
    }
    float preferred_height() const {
        float sv_column = m_sv_size + 8 + 16 + 8 + 18;  // SV 方块 + 预览条 + 标签
        return k_pad * 2 + std::max(m_ring_outer * 2, sv_column);
    }

    // ===== 样式 =====
    void set_background_color(const color& c) override { m_bg = c; }
    color get_background_color() const override { return m_bg; }
    void set_border_color(const color& c) override { m_border = c; }
    color get_border_color() const override { return m_border; }
    void set_label_color(const color& c) { m_label_color = c; }
    const color& get_label_color() const { return m_label_color; }
    void set_label_text(const std::string& t) { m_label_text = t; }
    const std::string& get_label_text() const { return m_label_text; }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 面板背景与边框（2px：GL 下 1px 图元会因半像素对齐丢失）
        if (m_bg.a > 0 || m_border.a > 0) {
            renderer->draw_rect(bounds_, m_bg, m_border, 2);
        }

        // ---- 1. 色相环（每度一条径向线近似扇形环） ----
        point c = hue_ring_center();
        int cx = c.x, cy = c.y;
        int outer = static_cast<int>(m_ring_outer);
        int inner = static_cast<int>(m_ring_inner);
        for (int deg = 0; deg < 360; ++deg) {
            float h = deg / 360.0f;
            uint8_t hr, hg, hb;
            hsv_to_rgb(h, 1.0f, 1.0f, hr, hg, hb);
            float rad = deg * k_pi / 180.0f;
            float rad_next = (deg + 1) * k_pi / 180.0f;
            renderer->draw_line(
                point(cx + static_cast<int>(std::cos(rad) * inner),
                      cy + static_cast<int>(std::sin(rad) * inner)),
                point(cx + static_cast<int>(std::cos(rad_next) * outer),
                      cy + static_cast<int>(std::sin(rad_next) * outer)),
                color::from_rgba(hr, hg, hb, 255), 2);
        }
        // 色相指示器：当前色相角的小圆
        {
            float rad = m_hue * 2.0f * k_pi;
            float mid = (m_ring_inner + m_ring_outer) * 0.5f;
            uint8_t hr, hg, hb;
            hsv_to_rgb(m_hue, 1.0f, 1.0f, hr, hg, hb);
            renderer->draw_circle(
                point(cx + static_cast<int>(std::cos(rad) * mid),
                      cy + static_cast<int>(std::sin(rad) * mid)),
                6, color::from_rgba(hr, hg, hb, 255), color::from_hex(0xFFFFFF));
        }

        // ---- 2. SV 方块：色相纯色底 + 白/黑双向渐变叠加 ----
        point so = sv_square_origin();
        int sv = static_cast<int>(m_sv_size);
        {
            uint8_t br, bg_, bb;
            hsv_to_rgb(m_hue, 1.0f, 1.0f, br, bg_, bb);
            renderer->draw_rect(rect(so.x, so.y, sv, sv),
                                color::from_rgba(br, bg_, bb, 255));
        }
        // 白→透明渐变（左→右）：白在左，纯色在右
        for (int x = 0; x < sv; ++x) {
            float t = static_cast<float>(x) / sv;
            uint8_t a = static_cast<uint8_t>(255 * (1.0f - t));
            renderer->draw_line(point(so.x + x, so.y), point(so.x + x, so.y + sv),
                                color::from_rgba(255, 255, 255, a));
        }
        // 黑→透明渐变（下→上）：黑在下，纯色在上
        for (int y = 0; y < sv; ++y) {
            float t = static_cast<float>(y) / sv;
            uint8_t a = static_cast<uint8_t>(255 * t);
            renderer->draw_line(point(so.x, so.y + y), point(so.x + sv, so.y + y),
                                color::from_rgba(0, 0, 0, a));
        }
        // SV 指示器
        {
            int sx = so.x + static_cast<int>(m_sat * m_sv_size);
            int sy = so.y + static_cast<int>((1.0f - m_val) * m_sv_size);
            uint8_t sr, sg, sb;
            get_rgb(sr, sg, sb);
            renderer->draw_circle(point(sx, sy), 5,
                                  color::from_rgba(sr, sg, sb, 255),
                                  color::from_hex(0xFFFFFF));
        }

        // ---- 3. 预览条与标签 ----
        {
            uint8_t pr, pg, pb;
            get_rgb(pr, pg, pb);
            renderer->draw_rect(rect(so.x, so.y + sv + 8, sv, 16),
                                color::from_rgba(pr, pg, pb, 255),
                                color::from_hex(0x444466), 2);
        }
        if (!m_label_text.empty()) {
            auto* font = font_manager::instance().get_font(m_font_family, m_font_size);
            renderer->draw_text(m_label_text,
                                point(so.x, so.y + sv + 28), font, m_label_color);
        }
    }

    // ===== 事件：色相环 / SV 方块按下与拖动 =====
    bool on_mouse_down(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;
        if (hue_ring_hit(m->x, m->y)) {
            m_drag_hue = true;
            update_hue_from_mouse(m->x, m->y);
            return true;
        }
        if (sv_square_hit(m->x, m->y)) {
            m_drag_sv = true;
            update_sv_from_mouse(m->x, m->y);
            return true;
        }
        return false;
    }

    bool on_mouse_move(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;
        if (m_drag_hue) { update_hue_from_mouse(m->x, m->y); return true; }
        if (m_drag_sv)   { update_sv_from_mouse(m->x, m->y);   return true; }
        return false;
    }

    bool on_mouse_up(ui_event& e) override {
        if (m_drag_hue || m_drag_sv) {
            m_drag_hue = false;
            m_drag_sv = false;
            return true;
        }
        return false;
    }

private:
    static constexpr float k_pi = 3.14159265358979f;

    static float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
    static float wrap_hue(float h) {
        h = std::fmod(h, 1.0f);
        return h < 0 ? h + 1.0f : h;
    }

    // 色相环中心（控件内绝对坐标）
    point hue_ring_center() const {
        return point(bounds_.x + static_cast<int>(k_pad + m_ring_outer),
                     bounds_.y + static_cast<int>(k_pad + m_ring_outer));
    }
    // SV 方块左上角（色相环右侧）
    point sv_square_origin() const {
        point c = hue_ring_center();
        return point(c.x + static_cast<int>(m_ring_outer + 15),
                     c.y - static_cast<int>(m_sv_size / 2));
    }

    bool hue_ring_hit(int x, int y) const {
        point c = hue_ring_center();
        float dx = static_cast<float>(x - c.x);
        float dy = static_cast<float>(y - c.y);
        float dist = std::sqrt(dx * dx + dy * dy);
        // 命中放宽 3px，方便点选细环
        return dist >= m_ring_inner - 3 && dist <= m_ring_outer + 3;
    }
    bool sv_square_hit(int x, int y) const {
        point o = sv_square_origin();
        return x >= o.x && x <= o.x + static_cast<int>(m_sv_size) &&
               y >= o.y && y <= o.y + static_cast<int>(m_sv_size);
    }

    void update_hue_from_mouse(int x, int y) {
        point c = hue_ring_center();
        float dx = static_cast<float>(x - c.x);
        float dy = static_cast<float>(y - c.y);
        // y 向下为正：右边=0°红，下方=90°绿，与绘制一致
        float angle = std::atan2(dy, dx);
        set_hsv(wrap_hue((angle + 2.0f * k_pi) / (2.0f * k_pi)), m_sat, m_val);
    }
    void update_sv_from_mouse(int x, int y) {
        point o = sv_square_origin();
        float fx = clamp01(static_cast<float>(x - o.x) / m_sv_size);
        float fy = clamp01(static_cast<float>(y - o.y) / m_sv_size);
        set_hsv(m_hue, fx, 1.0f - fy);   // 左→右饱和度 0→1，上→下明度 1→0
    }

    float m_hue = 0.33f;         // 默认绿色
    float m_sat = 1.0f;
    float m_val = 1.0f;
    float m_ring_outer = 60.0f;
    float m_ring_inner = 45.0f;
    float m_sv_size = 70.0f;
    bool m_drag_hue = false;
    bool m_drag_sv = false;

    color m_bg = color::from_rgba(10, 15, 30, 230);
    color m_border = color::from_hex(0x334466);
    color m_label_color = color::from_hex(0x8888AA);
    std::string m_label_text = "当前颜色";
    std::string m_font_family = "default";
    int m_font_size = 12;

    change_handler on_change_handler_;
};

} // namespace control
} // namespace ui
