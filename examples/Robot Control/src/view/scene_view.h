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
// T5（方案 §6 T5，用户 2026-11-29 人工验收反馈）：
//   · 默认机位改为「高于地面的小角度俯视」（构造函数处的 yaw/pitch 初值）；
//   · 地面网格改透明灰色（init() 处 grid_color），衬托三轴高亮；
//   · 地面 Z 轴正半轴在示例侧自带最小 GL_LINES 管线补画（库 view_renderer
//     只画网格 X/Y 中线，C2 零库改动 → 无数据通路，只能示例侧补）。
//
// 边界：本类只做「装配与换算」，鼠标事件与工具状态机在 ui
// （include/UI/Window/interaction/pick_tool.h），engine 只出纯数学 —— 无反向依赖。
// ==============================================================================
#pragma once

#include "UI/Window/render/layer_state.h"
#include "UI/Window/render/view_renderer.h"
#include "UI/Window/render/view_scene_data.h"
#include "engine/asset/model/model_dispatcher.h"
#include "engine/core/orbit_camera.h"
#include "engine/core/pick_math.h"

#include "view/camera_pose.h"
#include "view/view_data.h"

#include <GL/glew.h>

#include <string>
#include <utility>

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
    // ---- T3 默认机位（弧度/米）：水平摆正，17° 俯角不变，见构造函数注释 ----
    static constexpr float kDefaultYaw = camera_pose_defaults::kYaw;
    static constexpr float kDefaultPitch = camera_pose_defaults::kPitch;
    static constexpr float kDefaultDistance = camera_pose_defaults::kDistance;

    // ===================== T3 默认机位与地面约束（用户裁定）=====================
    // orbit_camera 语义（include/engine/core/orbit_camera.h）：
    //   eye = target + distance·(cos(pitch)·sin(yaw), sin(pitch), cos(pitch)·cos(yaw))，
    //   世界上方向 kUpAxis = +Y；而本示例场景地面为 z=0（ROS 口径：网格/地图/
    //   TF 都在 z=0 平面上、Z 轴竖直向上）。两者轴向不一致，故「俯/仰」必须按
    //   本场景的实际投影判定，不能望文生义：
    //     · pitch > 0 → eye.y > 0（相机站到 +Y 侧）→ 地面读作「天花板」= 仰视；
    //     · pitch < 0 → eye.y < 0（相机站到 -Y 侧）→ 地面向上退远、Z 轴立起
    //       = 俯视；yaw = 0 时屏幕右轴 = +X、上轴 ≈ +Z，画面水平无滚转。
    // 初值取 yaw 0 / pitch -1.26 / distance 12：视线对地面俯角 ≈17.8°
    // （17° 俯角不变）、相机高度 ≈3.67 m，位于 -Y 侧且无横向倾斜（roll = 0）。
    // 用户裁定「相机初始不水平」即旧 yaw=0.20 引起的横向滚转，改为 0 摆正。
    // 同时启用 orbit_camera 地面约束（camera_pose_defaults::apply）：
    //   · 以水平为基准，仰角最多向上反转 90°，绕地面竖直轴 +Z 左右不限；
    //   · target.z >= 0 且 eye.z >= 0，修正旧 yaw 绕绿轴 (+Y) 旋转可将相机
    //     带入地面以下的问题；pan 下压同样夹紧在地面之上。
    scene_view() {
        camera_pose_defaults::apply(camera_);
    }
    scene_view(const scene_view&) = delete;
    scene_view& operator=(const scene_view&) = delete;
    ~scene_view() {
        destroy();
        // 双保险：destroy 之外任何路径（含 abandon 未配对）都在此还清借出，
        // 避免分发器析构时打出「析构仍在借出」告警（T4 质量门 5）
        release_model_borrow();
    }

    // ===================== 生命周期 =====================
    /// 惰性初始化（首次进入 3D 段，GL 上下文已 current）
    bool init() {
        if (ready()) return true;
        if (!renderer_.init()) return false;

        // T5：地面网格改透明灰色（alpha 混合由 view_renderer 的 render 段统一开），
        // 衬托 X/Y/Z 三轴高亮；grid_axis_x/grid_axis_y 高亮色与图层数据通路不动。
        // （grid_* 字段全工程仅此处写入，data_bridge/mock 装配均不覆盖）
        data_.grid_color = ui::render::rgba{0.55f, 0.55f, 0.55f, 0.40f};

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

        // 2 期 T4：模型经 modelDispatcher 统一加载（stl/obj/gltf/glb/pmx，
        // format=unknown 交给扩展名推断），合并为单一单色 mesh_layer。
        // 借出契约：acquire 成功后 borrow>0，指针在 release 前有效 ——
        // 借出覆盖 scene 生命周期，release 放在 destroy()（配对）。
        if (model_borrowed_) {
            model_error_ = "acquire 前 borrow 未释放（内部状态错）";
        } else {
            const view_data::mesh_build_result r =
                view_data::build_mesh_from_model(model_dispatcher_,
                                                 data_.robot_mesh, model_path_);
            if (!r.ok) {
                model_error_ = r.error;
            } else {
                model_error_.clear();
            }
            model_format_ = r.format_name;
            model_borrowed_ = r.ok;          // acquire 成功才持借出
            model_borrow_ptr_ = r.ok ? r.borrowed : nullptr;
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
        // 2 期 T4：先还模型借出（acquire/release 配对，§5.3 契约），再拆 GL 资产
        release_model_borrow();
        renderer_.destroy();
        // T5：Z 轴管线随类销毁（与 view_renderer 同款句柄生命周期）
        if (z_vbo_) { glDeleteBuffers(1, &z_vbo_); z_vbo_ = 0; }
        if (z_vao_) { glDeleteVertexArrays(1, &z_vao_); z_vao_ = 0; }
        if (z_prog_) { glDeleteProgram(z_prog_); z_prog_ = 0; }
        z_u_mvp_ = -1;
    }

    void abandon() {
        // 上下文已亡：GL 句柄只置 0 不碰 GL；模型借出同样在此处配对归还
        //（dispatcher 与 GL 无关，release 不需要 GL 上下文），不留 borrow 过夜
        release_model_borrow();
        renderer_.abandon();
        z_prog_ = z_vao_ = z_vbo_ = 0;
        z_u_mvp_ = -1;
    }

    bool ready() const { return renderer_.ready(); }

    /// 模型资产路径（根包声明或 exe 旁默认；2 期 T4 语义见 main.cpp 模型选择段）
    void set_model_path(const std::string& p) { model_path_ = p; }
    const std::string& model_error() const { return model_error_; }
    const std::string& model_format_name() const { return model_format_; }
    const std::string& model_source() const { return model_source_; }
    void set_model_source(std::string s) { model_source_ = std::move(s); }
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

        // T5：地面 Z 轴正半轴 —— 与网格 X/Y 中线同款突出（同粗细 1px、同长度
        // 口径 = 网格正半程、无箭头、高饱和不透明色）；随 Grid 图层开关显隐
        // （只读 layer_state，开关逻辑零改动）
        if (layers_.is(ui::render::view_layer::grid)) draw_zaxis(mvp_f);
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
    /// 归还模型借出（幂等）：acquire/release 配对契约的收口点
    ///（destroy() / abandon() / 析构三处调用；borrow 覆盖 scene 生命周期）
    void release_model_borrow() {
        if (model_borrowed_ && model_borrow_ptr_ != nullptr) {
            (void)model_dispatcher_.release(model_borrow_ptr_);
        }
        model_borrowed_ = false;
        model_borrow_ptr_ = nullptr;
    }

    ui::render::view_renderer renderer_;
    ui::render::layer_state layers_;
    ui::render::view_scene_data data_;
    engine::core::orbit_camera camera_;
    std::vector<float> depth_;

    // ---- 2 期 T4：模型加载（dispatcher 借出覆盖 scene 生命周期）----
    engine::asset::modelDispatcher model_dispatcher_;   ///< 模型缓存唯一 owner
    std::string model_path_ = "assets/robot.stl";
    std::string model_error_;
    std::string model_format_ = "unknown";
    std::string model_source_ = "回退默认";
    bool model_borrowed_ = false;                        ///< 是否持未归还借出
    engine::asset::model* model_borrow_ptr_ = nullptr;   ///< 借出指针（release 用）
    bool mock_layers_ = true;   ///< true = view_data mock 图层；false = 话题回填（T5）

    int view_x_ = 0, view_y_ = 0, view_w_ = 0, view_h_ = 0;
    int win_h_ = 0;

    // ===================== T5：地面 Z 轴正半轴绘制 =====================
    // 库 view_renderer（C2 禁改）只画网格的 X/Y 中线与 TF 三轴，地面原点处的
    // Z 正半轴没有数据通路 → 示例侧自带一套最小 GL_LINES 着色管线（着色器与
    // view_renderer 同款：u_mvp + 顶点色，1px 线、无箭头，与 X/Y 轴风格一致）。
    // 只在 draw() 段内、Grid 图层开启时调用；不参与任何交互路径。
    bool init_zaxis() {
        if (z_prog_ && z_vao_ && z_vbo_) return true;
        static const char* k_z_vs = R"(#version 460 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_col;
uniform mat4 u_mvp;
out vec4 v_col;
void main() {
    gl_Position = u_mvp * vec4(a_pos, 1.0);
    v_col = a_col;
}
)";
        static const char* k_z_fs = R"(#version 460 core
in vec4 v_col;
out vec4 frag_color;
void main() { frag_color = v_col; }
)";
        const GLuint vs = compile_zshader(GL_VERTEX_SHADER, k_z_vs);
        const GLuint fs = compile_zshader(GL_FRAGMENT_SHADER, k_z_fs);
        if (!vs || !fs) return false;
        z_prog_ = glCreateProgram();
        glAttachShader(z_prog_, vs);
        glAttachShader(z_prog_, fs);
        glLinkProgram(z_prog_);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok = GL_FALSE;
        glGetProgramiv(z_prog_, GL_LINK_STATUS, &ok);
        if (ok != GL_TRUE) { glDeleteProgram(z_prog_); z_prog_ = 0; return false; }
        z_u_mvp_ = glGetUniformLocation(z_prog_, "u_mvp");

        glGenVertexArrays(1, &z_vao_);
        glGenBuffers(1, &z_vbo_);
        glBindVertexArray(z_vao_);
        glBindBuffer(GL_ARRAY_BUFFER, z_vbo_);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 7 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 7 * sizeof(float),
                              reinterpret_cast<const void*>(3 * sizeof(float)));
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        return z_vao_ != 0 && z_vbo_ != 0;
    }

    static GLuint compile_zshader(GLenum type, const char* src) {
        const GLuint sh = glCreateShader(type);
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = GL_FALSE;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (ok != GL_TRUE) { glDeleteShader(sh); return 0; }
        return sh;
    }

    /// 画地面 Z 轴正半轴：(0,0,0.025) → (0,0,+grid_extent)
    /// · z0=0.025 与网格线同层（view_renderer::build_grid 的抬升口径）；
    /// · 长度取 grid_extent = 网格正半程，与 X/Y 轴的正半段等长；
    /// · 颜色与 grid_axis_x/y 同款「高饱和 + 完全不透明」（Z 轴惯例用蓝）；
    /// · 负半轴不画（用户只要求正半轴突出）。
    void draw_zaxis(const float mvp[16]) {
        if (!mvp || !init_zaxis()) return;
        const float z0 = 0.025f;
        const float z1 = data_.grid_extent > 0.0f ? data_.grid_extent : 10.0f;
        const ui::render::rgba c{0.30f, 0.50f, 0.95f, 1.0f};
        const float verts[14] = {
            0.0f, 0.0f, z0, c.r, c.g, c.b, c.a,
            0.0f, 0.0f, z1, c.r, c.g, c.b, c.a,
        };
        const bool blend_was = glIsEnabled(GL_BLEND);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(z_prog_);
        glUniformMatrix4fv(z_u_mvp_, 1, GL_FALSE, mvp);
        glBindVertexArray(z_vao_);
        glBindBuffer(GL_ARRAY_BUFFER, z_vbo_);
        glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STREAM_DRAW);
        glDrawArrays(GL_LINES, 0, 2);
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glUseProgram(0);
        if (!blend_was) glDisable(GL_BLEND);
    }

    GLuint z_prog_ = 0;
    GLuint z_vao_ = 0;
    GLuint z_vbo_ = 0;
    GLint z_u_mvp_ = -1;
};

} // namespace robot_control
