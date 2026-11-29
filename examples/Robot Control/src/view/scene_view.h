// ==============================================================================
// examples/Robot Control/src/view/scene_view.h —— T4 中央 3D 视图装配
//
// 职责（方案 §6 T4 改动意图）：
//   · 持有 engine 反哺的 orbit_camera 与 ui 反哺的 view_renderer/layer_state；
//   · 按 opengl_window_adapter 帧流程在 begin_3d_scene…end_3d_scene 段内绘制
//     九类图层（网格/地图/costmap/深度/路径/激光/点云/TF/机器人）；
//   · 提供 §4.8 取点：窗口像素 → engine unproject 射线 → z=0 平面求交 (x,y)，
//     同时回传数值误差供日志取证。
//
// 边界：本类只做「装配与换算」，鼠标事件与工具状态机在 ui
// （include/UI/Window/interaction/pick_tool.h），engine 只出纯数学 —— 无反向依赖。
// ==============================================================================
#pragma once

#include "UI/Window/render/layer_state.h"
#include "UI/Window/render/view_renderer.h"
#include "UI/Window/render/view_scene_data.h"
#include "engine/core/orbit_camera.h"
#include "engine/core/pick_math.h"

#include "view/view_data.h"

#include <GL/glew.h>

#include <string>

namespace robot_control {

/// 一次取点的完整结果（坐标 + 数值误差）
struct view_pick {
    bool hit = false;
    float x = 0.0f;
    float y = 0.0f;
    float plane_error = 0.0f;   // 米，§4.8 ≤ 1e-3
    float ray_t = 0.0f;
};

class scene_view {
public:
    scene_view() = default;
    scene_view(const scene_view&) = delete;
    scene_view& operator=(const scene_view&) = delete;
    ~scene_view() { destroy(); }

    // ===================== 生命周期 =====================
    /// 惰性初始化（首次进入 3D 段，GL 上下文已 current）
    bool init() {
        if (ready()) return true;
        if (!renderer_.init()) return false;
        if (mock_layers_) {
            // 图层数据（MOCK）：T5 真实订阅模式下由 data_bridge::pump() 每帧回填
            view_data::build_map(data_.map);
            view_data::build_costmap(data_.costmap);
            view_data::build_path(data_.path);
            view_data::build_laser(data_.laser, 0.0f, 0.0f, 0.6f);

            depth_ = view_data::build_depth(kDepthW, kDepthH, 4.5f);
            view_data::build_depth_raster(data_.depth, depth_, kDepthW, kDepthH);
            view_data::build_point_cloud(data_.cloud, depth_, kDepthW, kDepthH,
                                         0.0f, 0.0f, 0.45f, 0.6f);
        }

        std::string err;
        if (!view_data::build_robot_mesh(data_.robot_mesh, stl_path_, &err)) {
            stl_error_ = err;
        } else {
            stl_error_.clear();
        }
        return ready();
    }

    /**
     * @brief 数据来源模式（init() 之前调用一次）
     * @param mock true = 用 view_data 的 mock 图层（§4.9）；false = 图层由
     *             data_bridge 从话题回填（§4.4 真实订阅，T5）
     *
     * 机器人 STL 网格与网格地面两个图层与数据源无关，两种模式都装配。
     */
    void set_mock_layers(bool mock) { mock_layers_ = mock; }

    void destroy() {
        renderer_.destroy();
    }

    void abandon() { renderer_.abandon(); }

    bool ready() const { return renderer_.ready(); }

    /// STL 资产路径（exe 旁 assets/，构建时 POST_BUILD 复制）
    void set_stl_path(const std::string& p) { stl_path_ = p; }
    const std::string& stl_error() const { return stl_error_; }
    size_t robot_triangle_count() const { return data_.robot_mesh.indices.size() / 3; }

    // ===================== 绘制 =====================
    /// 每帧由五区布局刷新视口（窗口坐标：原点左上、+y 向下）
    /// @param win_h 当前窗口高度（换算 GL 视口的 y 翻转用）
    void set_view_rect(int x, int y, int w, int h, int win_h) {
        view_x_ = x;
        view_y_ = y;
        view_w_ = w;
        view_h_ = h;
        win_h_ = win_h;
    }

    /// 画一帧 3D（必须在 begin_3d_scene…end_3d_scene 段内）
    void draw() {
        if (view_w_ <= 0 || view_h_ <= 0) return;
        if (!ready() && !init()) return;

        // 视口裁到中央区：GL 原点左下 → y 翻转
        glViewport(view_x_, win_h_ - (view_y_ + view_h_), view_w_, view_h_);
        // begin_frame 只清颜色，深度由本段自清（否则第二帧起深度残留，
        // 所有图层被深度测试剔除 —— T1 spike_scene3d 同款坑）
        glClear(GL_DEPTH_BUFFER_BIT);

        const float aspect = static_cast<float>(view_w_) / static_cast<float>(view_h_);
        const glm::mat4 mvp = camera_.view_proj(aspect);
        float mvp_f[16];
        for (int i = 0; i < 16; ++i) mvp_f[i] = (&mvp[0][0])[i];

        renderer_.render(data_, layers_, mvp_f);
    }

    // ===================== 取点（§4.8）=====================
    /// 窗口像素（左上原点）→ z=0 平面 (x, y)。engine 纯数学，误差随结果回传
    view_pick pick(int win_x, int win_y) const {
        view_pick out;
        if (view_w_ <= 0 || view_h_ <= 0) return out;
        const float aspect = static_cast<float>(view_w_) / static_cast<float>(view_h_);
        const glm::mat4 vp = camera_.view_proj(aspect);
        const glm::mat4 inv = glm::inverse(vp);

        // 视口内局部像素（coordinate.h 口径：左上原点、+y 向下）
        const glm::vec2 local(static_cast<float>(win_x - view_x_),
                              static_cast<float>(win_y - view_y_));
        const glm::vec4 viewport(0.0f, 0.0f, static_cast<float>(view_w_),
                                 static_cast<float>(view_h_));
        const engine::core::plane_hit hit = engine::core::pick_on_plane(
            local, viewport, inv, engine::core::clip_space::opengl, 0.0f);
        if (!hit.hit) return out;
        out.hit = true;
        out.x = hit.point.x;
        out.y = hit.point.y;
        out.plane_error = hit.plane_error;
        out.ray_t = hit.t;
        return out;
    }

    /// 滚轮缩放朝向光标（修复轮 2 · ③）：窗口像素 → 世界射线 → engine 纯数学
    /// zoom_toward，缩放前后光标下的世界点保持不动（旋转中心跟随所看区域）
    bool zoom_at(int win_x, int win_y, int steps) {
        if (view_w_ <= 0 || view_h_ <= 0 || steps == 0) return false;
        const float aspect = static_cast<float>(view_w_) / static_cast<float>(view_h_);
        const glm::mat4 vp = camera_.view_proj(aspect);
        const glm::mat4 inv = glm::inverse(vp);
        const glm::vec2 local(static_cast<float>(win_x - view_x_),
                              static_cast<float>(win_y - view_y_));
        const glm::vec4 viewport(0.0f, 0.0f, static_cast<float>(view_w_),
                                 static_cast<float>(view_h_));
        const engine::core::worldRay ray = engine::core::screen_to_ray(
            local, viewport, inv, engine::core::clip_space::opengl);
        camera_.zoom_toward(static_cast<float>(steps), ray.direction);
        return true;
    }

    /// 是否落在视口内
    bool contains(int win_x, int win_y) const {
        return view_w_ > 0 && win_x >= view_x_ && win_x < view_x_ + view_w_ &&
               win_y >= view_y_ && win_y < view_y_ + view_h_;
    }

    int view_x() const { return view_x_; }
    int view_y() const { return view_y_; }
    int view_w() const { return view_w_; }
    int view_h() const { return view_h_; }

    // ===================== 访问器 =====================
    engine::core::orbit_camera& camera() { return camera_; }
    const engine::core::orbit_camera& camera() const { return camera_; }
    ui::render::layer_state& layers() { return layers_; }
    const ui::render::layer_state& layers() const { return layers_; }
    ui::render::view_scene_data& data() { return data_; }

    static constexpr int kDepthW = 64;
    static constexpr int kDepthH = 48;

private:
    ui::render::view_renderer renderer_;
    ui::render::layer_state layers_;
    ui::render::view_scene_data data_;
    engine::core::orbit_camera camera_;
    std::vector<float> depth_;

    std::string stl_path_ = "assets/robot.stl";
    std::string stl_error_;
    bool mock_layers_ = true;   ///< true = view_data mock 图层；false = 话题回填（T5）

    int view_x_ = 0, view_y_ = 0, view_w_ = 0, view_h_ = 0;
    int win_h_ = 0;
};

} // namespace robot_control
