#pragma once

// 弹出式图片窗口控件 - v1.0
// 用途：把一张图片当作弹出窗口显示（如相机实时预览、截图查看）。
// 特性：
//   * 标题栏 + 关闭按钮（点击 X 隐藏并触发 on_close 回调）
//   * 图片区域自动等比缩放（fit 模式，保持宽高比居中）
//   * set_image_rgb / set_image_rgba 喂图：内部持有 ui_texture（rgba8），
//     尺寸变化时重建，否则仅 update_data 整块上传（实时帧场景每帧一次上传）
//   * 纯图元绘制，后端无关（SDL2 / GL / DX 均可用）
// 设计参照 canvas（设备获取：显式注入优先，缺省 font_manager）与
// color_picker（事件命中/拖拽语义）

#include "../base.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace ui {
namespace control {

class image_popup : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::image_popup;
    }

    static control_base* create() { return new image_popup(); }

    image_popup() = default;

    control_type get_type() const override {
        return control_type::image_popup;
    }

    // ===== 设备注入（缺省取 font_manager 的设备，同 canvas） =====
    void set_device(ui_device* dev) { m_device = dev; }

    // ===== 图片数据 =====
    // 喂入 RGB（3 通道）像素；内部转 RGBA 上传。宽高变化时自动重建纹理
    bool set_image_rgb(const uint8_t* rgb, int w, int h) {
        if (!rgb || w <= 0 || h <= 0) return false;
        m_rgba.resize(static_cast<size_t>(w) * h * 4);
        for (size_t i = 0, j = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
            m_rgba[j++] = rgb[i * 3 + 0];
            m_rgba[j++] = rgb[i * 3 + 1];
            m_rgba[j++] = rgb[i * 3 + 2];
            m_rgba[j++] = 255;
        }
        return commit_image(w, h);
    }

    // 喂入 RGBA（4 通道）像素
    bool set_image_rgba(const uint8_t* rgba, int w, int h) {
        if (!rgba || w <= 0 || h <= 0) return false;
        m_rgba.assign(rgba, rgba + static_cast<size_t>(w) * h * 4);
        return commit_image(w, h);
    }

    int image_width() const { return m_img_w; }
    int image_height() const { return m_img_h; }
    bool has_image() const { return m_texture != nullptr; }

    // ===== 关闭回调 =====
    // 用户点击 X 关闭时触发（控件仅隐藏，不销毁；再次 set_visible(true) 可复用）
    using close_handler = std::function<void()>;
    void on_close(close_handler handler) { m_on_close = std::move(handler); }

    // ===== 外观 =====
    void set_title(const std::string& t) { m_title = t; }
    const std::string& get_title() const { return m_title; }
    void set_background_color(const color& c) override { m_bg = c; }
    color get_background_color() const override { return m_bg; }
    void set_border_color(const color& c) override { m_border = c; }
    color get_border_color() const override { return m_border; }
    void set_titlebar_color(const color& c) { m_titlebar_bg = c; }
    void set_title_color(const color& c) { m_title_color = c; }
    void set_close_color(const color& c) { m_close_color = c; }
    /// 标题栏高度（默认 28）
    void set_titlebar_height(int h) { m_titlebar_h = h < 20 ? 20 : h; }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 面板背景 + 边框（边框 2px：GL 下 1px 图元中心落在整数坐标会渲染成
        // 半个像素而丢失，见 docs 开发手册「图元像素对齐」）
        renderer->draw_rect(bounds_, m_bg, m_border, 2);

        // ---- 标题栏 ----
        rect tb(bounds_.x, bounds_.y, bounds_.width, m_titlebar_h);
        renderer->draw_rect(tb, m_titlebar_bg);
        auto* font = font_manager::instance().get_font(m_font_family, m_font_size);
        if (font && !m_title.empty()) {
            renderer->draw_text(m_title,
                                point(bounds_.x + 10, bounds_.y + (m_titlebar_h - 16) / 2 - 2),
                                font, m_title_color);
        }
        // 关闭按钮 X（右侧，悬停高亮底色）
        rect cr = close_rect();
        if (m_hover_close) {
            renderer->draw_rect(cr, m_close_hover_bg);
        }
        {
            int cx = cr.x + cr.width / 2, cy = cr.y + cr.height / 2;
            int s = 6;
            renderer->draw_line(point(cx - s, cy - s), point(cx + s, cy + s), m_close_color, 3);
            renderer->draw_line(point(cx + s, cy - s), point(cx - s, cy + s), m_close_color, 3);
        }

        // ---- 图片区域：等比缩放居中（fit） ----
        if (m_texture) {
            // 尺寸/数据脏了先上传（实时帧每帧一次）
            if (m_dirty && m_texture) {
                if (m_texture->update_data(m_rgba.data(), m_img_w, m_img_h,
                                           texture_format::rgba8)) {
                    m_dirty = false;
                }
            }
            rect area(bounds_.x + 1, bounds_.y + m_titlebar_h,
                      bounds_.width - 2, bounds_.height - m_titlebar_h - 1);
            if (area.width > 0 && area.height > 0) {
                float sx = static_cast<float>(area.width) / m_img_w;
                float sy = static_cast<float>(area.height) / m_img_h;
                float s = sx < sy ? sx : sy;   // 取小者保持宽高比
                int dw = static_cast<int>(m_img_w * s);
                int dh = static_cast<int>(m_img_h * s);
                rect dst(area.x + (area.width - dw) / 2,
                         area.y + (area.height - dh) / 2, dw, dh);
                renderer->draw_texture(m_texture.get(), dst);
            }
        }
    }

    // ===== 事件：关闭按钮 =====
    bool on_mouse_down(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;
        if (m->button == 1 && close_rect().contains(m->x, m->y)) {
            set_visible(false);
            if (m_on_close) m_on_close();
            return true;
        }
        return true;   // 弹窗本身吞掉点击，避免穿透到底层控件
    }

    bool on_mouse_move(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;
        bool hov = close_rect().contains(m->x, m->y);
        if (hov != m_hover_close) {
            m_hover_close = hov;
            return true;
        }
        return hov;
    }

    bool on_mouse_up(ui_event& e) override {
        if (!visible_) return false;
        return true;   // 弹窗内抬起不穿透
    }

private:
    rect close_rect() const {
        int s = m_titlebar_h;
        return rect(bounds_.x + bounds_.width - s, bounds_.y, s, s);
    }

    // 像素就绪后的公共路径：确保纹理存在/尺寸匹配，标记脏
    bool commit_image(int w, int h) {
        ui_device* dev = m_device ? m_device
                                  : font_manager::instance().get_device();
        if (!dev) {
            print(MES::_err, "<UI_ImagePopup> 无可用 ui_device，无法创建纹理");
            return false;
        }
        if (!m_texture || m_img_w != w || m_img_h != h) {
            m_texture = dev->create_texture(w, h, texture_format::rgba8);
            if (!m_texture) return false;
        }
        m_img_w = w;
        m_img_h = h;
        m_dirty = true;
        return true;
    }

    ui_device* m_device = nullptr;
    std::unique_ptr<ui_texture> m_texture;
    std::vector<uint8_t> m_rgba;
    int m_img_w = 0;
    int m_img_h = 0;
    bool m_dirty = false;

    std::string m_title = "图片";
    int m_titlebar_h = 28;
    bool m_hover_close = false;

    color m_bg = color::from_rgba(15, 18, 28, 245);
    color m_border = color::from_hex(0x334466);
    color m_titlebar_bg = color::from_rgba(30, 38, 60, 245);
    color m_title_color = color::from_hex(0xCCDDEE);
    color m_close_color = color::from_hex(0xAABBCC);
    color m_close_hover_bg = color::from_rgba(200, 60, 60, 200);
    std::string m_font_family = "default";
    int m_font_size = 14;

    close_handler m_on_close;
};

} // namespace control
} // namespace ui
