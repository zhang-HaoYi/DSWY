#pragma once

// canvas 控件 - 调用者自行绘制的空白画布 v1.0
// 设计原则（详见 docs/开发手册/ui/window_ui）：
//   * 纯回调，无虚基类：业务逻辑留在调用者自己的类里，canvas 只收 std::function
//   * 两种绘制模式，同实例互斥：
//       模式 A（renderer 直通）：set_paint(fn)，零纹理开销
//       模式 B（软件帧缓冲）  ：enable_software_buffer() + set_software_paint(fn)，
//                               canvas 内部持有 ui_texture，脏了才 update_data
//     同实例同时设置两个 paint → _war 告警，software 优先（模式 A 回调被忽略）
//   * rect 语义：全部为逻辑像素，与 ui_renderer 坐标系一致；
//     模式 B 的 framebuffer 尺寸 = content rect 尺寸（逻辑像素 1:1）
//   * 上屏混合：framebuffer 的 alpha 直接走 draw_texture 的标准 alpha 混合
//     （clear 成不透明色则等效整块覆盖；想要半透明画布就写 alpha < 255）
//   * 布局行为：建议显式 set_size 或 stretch（fill 父容器）；
//     无 size 且父容器 shrink-to-fit 时会塌缩为 0，此为预期行为
//   * 所有权：canvas 不持有回调捕获对象的所有权（lambda 悬垂由调用者负责）
//   * on_attach 语义：首次 render 时触发一次（挂到 scene 后自然发生）

#include "base.h"
#include "sw_framebuffer.h"
#include "../core/font_manager.h"
#include "../../../message/print.hpp"

#include <functional>
#include <memory>

namespace ui {
namespace control {

class canvas : public control_base {
public:
    // ===== 回调签名 =====
    // 模式 A：每帧调用，直接用 renderer 画（rect 为 content 区域，逻辑像素）
    using paint_fn         = std::function<void(ui_renderer*, const rect& content, float dt)>;
    // 模式 B：每帧调用，写 framebuffer（canvas 负责上屏与纹理生命周期）
    using software_paint_fn = std::function<void(sw_framebuffer& fb, const rect& content, float dt)>;
    // 事件直通：返回 true 表示消费（阻止冒泡到默认处理）
    using event_fn         = std::function<bool(canvas*, ui_event& e)>;
    // 挂载钩子：首次 render 时触发一次，可在此拿 content rect / 缓存字体等
    using attach_fn        = std::function<void(canvas*, const rect& content)>;
    // 尺寸钩子：content rect 变化时触发（含首帧；软件模式下 framebuffer 已按新尺寸重建）
    using resize_fn        = std::function<void(canvas*, const rect& old_content, const rect& new_content)>;

    canvas() = default;
    ~canvas() override = default;

    static control_type get_static_type() { return control_type::canvas; }
    control_type get_type() const override { return get_static_type(); }

    // ===== 模式 A：renderer 直通 =====
    void set_paint(paint_fn fn) {
        if (m_software_paint && fn) {
            print(MES::_war, "<UI_Canvas> 已设置 software_paint，renderer 直通 paint 被忽略（两模式互斥，software 优先）");
            return;
        }
        m_paint = std::move(fn);
    }

    // ===== 模式 B：软件帧缓冲 =====
    // 启用后 canvas 持有 sw_framebuffer 与 ui_texture；纹理仅随尺寸变化重建
    void enable_software_buffer() { m_software = true; }
    sw_framebuffer& framebuffer() { return m_fb; }

    void set_software_paint(software_paint_fn fn) {
        if (m_paint && fn) {
            print(MES::_war, "<UI_Canvas> 已设置 renderer 直通 paint，将被 software_paint 覆盖（两模式互斥，software 优先）");
            m_paint = nullptr;
        }
        m_software_paint = std::move(fn);
        mark_dirty();
    }

    // 是否每帧自动置脏（软件模式动画画布默认开）。
    // 静态内容可关掉：之后只在调 mark_dirty() 时重传纹理。
    void set_continuous(bool on) { m_continuous = on; }

    /// 手动置脏：下一次 render 时把 framebuffer 重新 upload 上屏
    void mark_dirty() { m_dirty = true; }

    // ===== 生命周期 / 事件钩子 =====
    void set_on_event(event_fn fn)  { m_on_event = std::move(fn); }
    void set_on_attach(attach_fn fn){ m_on_attach = std::move(fn); }
    void set_on_resize(resize_fn fn){ m_on_resize = std::move(fn); }

    // ===== 设备注入（模式 B 创建纹理用；缺省从 font_manager 取）=====
    void set_device(ui_device* device) { m_device = device; }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!renderer || !visible_) return;

        // 首帧挂载钩子（render 由 scene 驱动，挂载后必然发生）
        if (!m_attached) {
            m_attached = true;
            m_last_content = get_bounds();
            if (m_on_attach) m_on_attach(this, m_last_content);
            // 挂载即算一次尺寸确定，软件模式在此重建缓冲
            if (m_software) rebuild_software(m_last_content);
        }

        // content 区域：canvas 无内边距概念，即控件 bounds
        rect content = get_bounds();

        // 尺寸变化兜底（on_parent_resize 之外的路径改了 bounds 也能对齐）
        if (content.width != m_last_content.width || content.height != m_last_content.height) {
            on_content_resized(m_last_content, content);
        }

        // 裁剪到自身区域，避免画布绘制溢出（父容器如另有裁剪会叠加）
        renderer->push_scissor(content);

        if (m_software) {
            render_software(renderer, content);
        } else if (m_paint) {
            m_paint(renderer, content, m_last_dt);
        } else {
            // 空画布：画背景色（默认透明，纯占位不遮挡）
            renderer->draw_rect(content, get_background_color());
        }

        renderer->pop_scissor();
    }

    // ===== 更新 =====
    void update(float delta_time) override {
        update_animation(delta_time);
        m_last_dt = delta_time;
        // 软件模式连续绘制：动画画布常态是每帧重写，默认置脏交由本帧 render 上传
        if (m_software && m_continuous) m_dirty = true;
    }

    // ===== 父容器适配 =====
    void on_parent_resize(const rect& available) override {
        rect old = get_bounds();
        control_base::on_parent_resize(available);
        rect now = get_bounds();
        if (old.width != now.width || old.height != now.height) {
            on_content_resized(old, now);
        }
    }

    // ===== 事件 =====
    // canvas 是被动绘制面：默认不消费任何鼠标事件（避免整块画布吞掉点击，
    // 遮挡同 scene 中其他控件）；需要交互时经 set_on_event 自行决定是否消费
    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        if (m_on_event && m_on_event(this, e)) return true;
        return false;   // 不再走 control_base::handle_event（其默认 on_mouse_down 命中即消费）
    }

    // ===== 软件模式缓冲/纹理重建（供尺寸钩子后外部强制刷新场景使用）=====
    void rebuild_now() {
        if (m_software && m_attached) rebuild_software(get_bounds());
    }

private:
    void on_content_resized(const rect& old_c, const rect& new_c) {
        m_last_content = new_c;
        if (m_software) rebuild_software(new_c);
        if (m_on_resize) m_on_resize(this, old_c, new_c);
    }

    // 重建软件缓冲与纹理（仅尺寸真正变化时分配，避免每帧 GC 压力）
    void rebuild_software(const rect& content) {
        int w = content.width, h = content.height;
        if (w <= 0 || h <= 0) return;

        bool need_texture = (!m_texture ||
                             m_texture->get_width() != w ||
                             m_texture->get_height() != h);
        if (need_texture) {
            ui_device* dev = m_device ? m_device : font_manager::instance().get_device();
            if (!dev) {
                print(MES::_err, "<UI_Canvas> 无可用 ui_device，软件模式无法创建纹理（请先 set_device 或初始化字体系统）");
                return;
            }
            m_texture = dev->create_texture(w, h, texture_format::rgba8);
            m_fb.resize(w, h);
        } else if (static_cast<int>(m_fb.width()) != w || static_cast<int>(m_fb.height()) != h) {
            m_fb.resize(w, h);
        }
        m_dirty = true;
    }

    // 软件模式渲染：脏才 upload，然后 blit
    void render_software(ui_renderer* renderer, const rect& content) {
        if (m_software_paint) {
            m_software_paint(m_fb, content, m_last_dt);
        }
        if (!m_texture) return; // 尺寸为 0 或设备缺失

        if (m_dirty) {
            if (m_texture->update_data(m_fb.data(), m_fb.width(), m_fb.height(), texture_format::rgba8)) {
                m_dirty = false;
            }
        }
        renderer->draw_texture(m_texture.get(), content);
    }

    // ===== 状态 =====
    paint_fn          m_paint;            // 模式 A
    software_paint_fn m_software_paint;   // 模式 B
    event_fn          m_on_event;
    attach_fn         m_on_attach;
    resize_fn         m_on_resize;

    sw_framebuffer            m_fb;       // 模式 B：CPU 像素缓冲
    std::unique_ptr<ui_texture> m_texture; // 模式 B：仅随尺寸变化重建
    ui_device*  m_device    = nullptr;     // 显式注入优先
    bool        m_software  = false;       // 模式开关
    bool        m_dirty     = true;
    bool        m_continuous= true;        // 软件模式每帧自动置脏
    bool        m_attached  = false;
    rect        m_last_content{0, 0, 0, 0};
    float       m_last_dt   = 0.0f;
};

} // namespace control
} // namespace ui
