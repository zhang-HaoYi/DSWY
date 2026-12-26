#pragma once

// ==============================================================================
// examples/Robot Control/src/view/camera_input.h —— 相机输入模式（T3）
//
// 用户裁定：左键拖动 = 上下左右平移，滚轮 = 缩放，Ctrl+左键 = 转动相机；
// 右键不参与任何相机操作（留出后续绑定其他功能）。
// 纯事件逻辑 + engine 纯数学，不依赖 GL / 窗口后端，可直接单测。
// ==============================================================================

#include "UI/Window/core/ui_event.h"
#include "engine/core/coordinate.h"
#include "engine/core/orbit_camera.h"

namespace robot_control {

class camera_input {
public:
    static constexpr float kPixelsPerRadian = 300.0f;

    explicit camera_input(engine::core::orbit_camera& camera) : camera_(camera) {}

    /// 是否允许按钮拖拽（取点工具激活时关闭；滚轮缩放始终允许）
    void set_enabled(bool on) {
        enabled_ = on;
        if (!on) {
            panning_ = false;
            orbiting_ = false;
        }
    }
    bool enabled() const { return enabled_; }
    bool panning() const { return panning_; }
    bool orbiting() const { return orbiting_; }
    bool ctrl_down() const { return ctrl_down_; }

    void set_viewport(int x, int y, int w, int h) {
        view_x_ = x;
        view_y_ = y;
        view_w_ = w;
        view_h_ = h;
    }
    bool contains(int x, int y) const {
        return view_w_ > 0 && view_h_ > 0 &&
               x >= view_x_ && x < view_x_ + view_w_ &&
               y >= view_y_ && y < view_y_ + view_h_;
    }

    /// 供主程序同步鼠标位置（无事件帧亦保持一致）
    void set_mouse(int x, int y) { mouse_x_ = x; mouse_y_ = y; }

    /// 处理 UI 事件，返回 true 表示本次事件触发了相机操作
    bool on_event(const ui::ui_event& e) {
        switch (e.type) {
        case ui::ui_event_type::key_down:
        case ui::ui_event_type::key_up: {
            const bool down = (e.type == ui::ui_event_type::key_down);
            if (const auto* k = e.key()) {
                if (is_ctrl_key(k->key_code)) {
                    ctrl_down_ = down;
                } else if ((k->modifiers & static_cast<int>(ui::ui_key_mod::ctrl)) != 0) {
                    ctrl_down_ = true;
                }
            }
            return false;
        }
        case ui::ui_event_type::focus_loss:
            ctrl_down_ = false;
            panning_ = false;
            orbiting_ = false;
            return false;
        case ui::ui_event_type::mouse_button_down: {
            if (const auto* m = e.mouse()) {
                mouse_x_ = m->x;
                mouse_y_ = m->y;
                if (m->button != 1 || !enabled_ || !contains(m->x, m->y)) {
                    return false;    // 右键与中键不参与任何相机操作
                }
                if (ctrl_down_) {
                    orbiting_ = true;
                    panning_ = false;
                } else {
                    panning_ = true;
                    orbiting_ = false;
                }
                return true;
            }
            return false;
        }
        case ui::ui_event_type::mouse_motion: {
            int nx = mouse_x_;
            int ny = mouse_y_;
            if (const auto* m = e.mouse()) {
                nx = m->x;
                ny = m->y;
            }
            const int dx = nx - mouse_x_;
            const int dy = ny - mouse_y_;
            mouse_x_ = nx;
            mouse_y_ = ny;
            if (dx == 0 && dy == 0) return false;
            if (orbiting_) {
                camera_.orbit(static_cast<float>(dx), static_cast<float>(dy),
                              kPixelsPerRadian);
                return true;
            }
            if (panning_) {
                camera_.pan(static_cast<float>(dx), static_cast<float>(dy),
                            view_w_, view_h_);
                return true;
            }
            return false;
        }
        case ui::ui_event_type::mouse_button_up: {
            if (const auto* m = e.mouse()) {
                mouse_x_ = m->x;
                mouse_y_ = m->y;
                if (m->button == 1) {
                    panning_ = false;
                    orbiting_ = false;
                }
                // 右键抬起只同步坐标，不触碰相机
            }
            return false;
        }
        case ui::ui_event_type::mouse_wheel: {
            if (const auto* m = e.mouse()) {
                if (m->wheel_y != 0 && contains(m->x, m->y)) {
                    zoom_at(m->x, m->y, m->wheel_y);
                    return true;
                }
            }
            return false;
        }
        default:
            return false;
        }
    }

    /// 朝向光标缩放（与 scene_view::zoom_at 同口径）
    bool zoom_at(int win_x, int win_y, int steps) {
        if (view_w_ <= 0 || view_h_ <= 0 || steps == 0) return false;
        const float aspect = static_cast<float>(view_w_) / static_cast<float>(view_h_);
        const glm::mat4 inv = glm::inverse(camera_.view_proj(aspect));
        const glm::vec2 local(static_cast<float>(win_x - view_x_),
                              static_cast<float>(win_y - view_y_));
        const glm::vec4 viewport(0.0f, 0.0f, static_cast<float>(view_w_),
                                 static_cast<float>(view_h_));
        const engine::core::worldRay ray = engine::core::screen_to_ray(
            local, viewport, inv, engine::core::clip_space::opengl);
        camera_.zoom_toward(static_cast<float>(steps), ray.direction);
        return true;
    }

private:
    static bool is_ctrl_key(int key_code) {
        return key_code == static_cast<int>(ui::ui_key_code::left_control) ||
               key_code == static_cast<int>(ui::ui_key_code::right_control) ||
               key_code == 305 || key_code == 306;   // SDLK_RCTRL / SDLK_LCTRL
    }

    engine::core::orbit_camera& camera_;
    bool enabled_ = true;
    bool ctrl_down_ = false;
    bool panning_ = false;
    bool orbiting_ = false;
    int mouse_x_ = 0;
    int mouse_y_ = 0;
    int view_x_ = 0, view_y_ = 0, view_w_ = 0, view_h_ = 0;
};

} // namespace robot_control
