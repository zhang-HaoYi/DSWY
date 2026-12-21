#pragma once

// ==============================================================================
// ui/render/view_renderer.h —— 3D 视图图层渲染件族（GL 绘制面）
//
// 定位（方案 §4.3「地图/激光/路径/TF/点云/深度图/costmap/机器人渲染件族 → ui」）：
//       本头是该族的**绘制实现**：按 layer_state 的开关，把 view_scene_data
//       里的图层画成 网格地面 / 地图伪彩 quad / costmap / 深度图 / 路径折线 /
//       激光点 / 点云 / TF 坐标轴 / 机器人网格。
//
// 依赖与边界：
//   · **需要 OpenGL 4.6 Core + GLEW**（header-only，只有链接了 OpenGL/GLEW 的
//     目标才应包含本头；ui_core 本体不引入本头，故不影响其它消费者链接面）。
//   · 必须在 opengl_window_adapter 的 begin_3d_scene() … end_3d_scene() 段内调用
//     （上下文已 make_current、深度测试已开）。
//   · 只吃 mvp（列主序 16 float）与纯数据；相机状态由调用方持有
//     （engine/core/orbit_camera.h），本头不依赖 engine，也不依赖任何控件。
//   · 本族不产生 UI 批顶点，与 uiCanvasBridge 模式 A 契约互不干扰。
// ==============================================================================

#include <GL/glew.h>
#include "../../../rhi/opengl/gl_submit_executor.h"

#include <cassert>

#include "layer_state.h"
#include "view_scene_data.h"

#include <cmath>
#include <cstddef>
#include <vector>

namespace ui {
namespace render {

// T4/F1 同线程自证（C8）：3D 视图渲染件族只在 opengl_window_adapter 的
// begin_3d_scene ... end_3d_scene 段内由窗口线程（GL context owner）调用；下列裸 GL
// 调用与 owner 同线程，调用结构保持不变。只在开启执行器且有 owner 时断言；关闭态
// （RHI_GL_SUBMIT_EXECUTOR=0）或无 owner 时不断言，保持旧路径逐位一致（C3）。
inline void assert_ui_gl_owner_thread() {
    auto& ex = rhi::opengl::gl_submit_executor::instance();
    if (ex.enabled() && ex.has_owner() && !ex.is_owner_thread()) {
        print(MES::_err, "<UI_RHI> F1 契约破坏：3D 视图渲染不在 GL owner 线程");
        assert(false && "UI GL 入口必须运行在 GL owner 线程");
    }
}

class view_renderer {
public:
    view_renderer() = default;
    view_renderer(const view_renderer&) = delete;
    view_renderer& operator=(const view_renderer&) = delete;
    ~view_renderer() { destroy(); }

    /// 惰性初始化（首次进入 3D 段时调用，此时 GL 上下文已 current）
    bool init() {
        assert_ui_gl_owner_thread();  // F1：着色器/VAO 初始化的裸 GL 调用与 owner 同线程
        if (ready_) return true;

        static const char* k_vs = R"(#version 460 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_col;
uniform mat4 u_mvp;
uniform float u_point;
out vec4 v_col;
void main() {
    gl_Position = u_mvp * vec4(a_pos, 1.0);
    gl_PointSize = u_point;
    v_col = a_col;
}
)";
        static const char* k_fs = R"(#version 460 core
in vec4 v_col;
out vec4 frag_color;
void main() { frag_color = v_col; }
)";

        const GLuint vs = compile(GL_VERTEX_SHADER, k_vs);
        const GLuint fs = compile(GL_FRAGMENT_SHADER, k_fs);
        if (!vs || !fs) return false;
        prog_ = glCreateProgram();
        glAttachShader(prog_, vs);
        glAttachShader(prog_, fs);
        glLinkProgram(prog_);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok = GL_FALSE;
        glGetProgramiv(prog_, GL_LINK_STATUS, &ok);
        if (ok != GL_TRUE) { prog_ = 0; return false; }
        u_mvp_ = glGetUniformLocation(prog_, "u_mvp");
        u_point_ = glGetUniformLocation(prog_, "u_point");

        glGenVertexArrays(1, &vao_);
        glGenBuffers(1, &vbo_);
        glBindVertexArray(vao_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(vtx), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(vtx),
                              reinterpret_cast<const void*>(3 * sizeof(float)));
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        ready_ = (prog_ != 0 && vao_ != 0 && vbo_ != 0);
        return ready_;
    }

    /// 画一帧（mvp = 列主序 proj · view；调用方负责 glViewport 与深度测试）
    void render(const view_scene_data& d, const layer_state& ls, const float mvp[16]) {
        assert_ui_gl_owner_thread();  // F1：本函数及其 draw() 内裸 GL 调用与 owner 同线程
        if (!ready_ || !mvp) return;

        std::vector<vtx> lines;
        std::vector<vtx> tris;
        std::vector<vtx> pts_laser;
        std::vector<vtx> pts_cloud;

        if (ls.is(view_layer::grid))      build_grid(d, lines);
        if (ls.is(view_layer::map))       build_raster(d.map, 0.00f, 1.0f, tris);
        if (ls.is(view_layer::costmap))   build_raster(d.costmap, 0.02f, d.costmap.alpha, tris);
        if (ls.is(view_layer::depth))     build_raster(d.depth, 0.04f, d.depth.alpha, tris);
        if (ls.is(view_layer::path))      build_path(d.path, lines);
        if (ls.is(view_layer::laser))     build_points(d.laser, pts_laser);
        if (ls.is(view_layer::pointcloud))build_points(d.cloud, pts_cloud);
        if (ls.is(view_layer::tf))        build_tf(d, lines);
        if (ls.is(view_layer::robot))     build_robot(d, tris);
        const bool blend_was = glIsEnabled(GL_BLEND);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        glUseProgram(prog_);
        glUniformMatrix4fv(u_mvp_, 1, GL_FALSE, mvp);

        draw(tris, GL_TRIANGLES, 1.0f);
        draw(lines, GL_LINES, 1.0f);
        if (!pts_laser.empty()) draw(pts_laser, GL_POINTS, d.laser.size);
        if (!pts_cloud.empty()) draw(pts_cloud, GL_POINTS, d.cloud.size);

        glUseProgram(0);
        if (!blend_was) glDisable(GL_BLEND);
    }

    void destroy() {
        assert_ui_gl_owner_thread();  // F1：GL 对象删除与 owner 同线程
        if (vbo_) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
        if (vao_) { glDeleteVertexArrays(1, &vao_); vao_ = 0; }
        if (prog_) { glDeleteProgram(prog_); prog_ = 0; }
        ready_ = false;
    }

    /// 上下文已随窗口销毁：只丢句柄、不碰 GL
    void abandon() { vbo_ = vao_ = prog_ = 0; u_mvp_ = u_point_ = -1; ready_ = false; }

    bool ready() const { return ready_; }

private:
    struct vtx {
        float x, y, z;
        float r, g, b, a;
    };

    static GLuint compile(GLenum type, const char* src) {
        const GLuint sh = glCreateShader(type);
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = GL_FALSE;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (ok != GL_TRUE) { glDeleteShader(sh); return 0; }
        return sh;
    }

    static void push(std::vector<vtx>& v, float x, float y, float z, const rgba& c) {
        v.push_back(vtx{x, y, z, c.r, c.g, c.b, c.a});
    }

    static void push_line(std::vector<vtx>& v, const vec3& a, const vec3& b, const rgba& c) {
        push(v, a.x, a.y, a.z, c);
        push(v, b.x, b.y, b.z, c);
    }

    // ---------------- 图层构建 ----------------

    /// 网格地面：z=0 平面上的线框，+X/+Y 轴分别高亮
    /// P4（T4 质量轮）：网格线抬到 z=0.025 —— 地图栅格(0.0)与 costmap(0.0) 同处
    /// z=0 平面，GL_LESS 下同深度后画者被剔除，网格在地图四边形内整片不可见；
    /// 0.025 高于 map(0.0)/costmap(0.02)、低于 path(0.03)/depth(0.04)，
    /// 保持既有分层顺序不变（z 越大越靠近相机侧，与既有 raster 分层同一口径）。
    static void build_grid(const view_scene_data& d, std::vector<vtx>& out) {
        const float e = d.grid_extent;
        const float s = d.grid_step > 0.0f ? d.grid_step : 1.0f;
        const int n = static_cast<int>(e / s);
        const float z = 0.025f;
        for (int i = -n; i <= n; ++i) {
            const float t = static_cast<float>(i) * s;
            const rgba& cx = (i == 0) ? d.grid_axis_x : d.grid_color;
            const rgba& cy = (i == 0) ? d.grid_axis_y : d.grid_color;
            push_line(out, vec3{-e, t, z}, vec3{e, t, z}, cx);
            push_line(out, vec3{t, -e, z}, vec3{t, e, z}, cy);
        }
    }

    /// 栅格 → 伪彩 quad（z 平面偏移用于分层，避免 z-fighting）
    static void build_raster(const raster_layer& r, float z_off, float alpha,
                             std::vector<vtx>& out) {
        if (r.empty()) return;
        const float half = r.cell * 0.5f;
        for (int row = 0; row < r.height; ++row) {
            for (int col = 0; col < r.width; ++col) {
                const size_t idx = static_cast<size_t>(row) * r.width + col;
                if (idx >= r.values.size()) break;
                const float v = r.values[idx];
                rgba c = (v < 0.0f) ? r.unknown : pseudo_color(v);
                c.a = alpha * (v < 0.0f ? 0.6f : 1.0f);
                // 栅格口径：列向 +x、行向 -y（ROS map 车道）
                const float cx = r.origin_x + static_cast<float>(col) * r.cell;
                const float cy = r.origin_y - static_cast<float>(row) * r.cell;
                const float z = z_off;
                push(out, cx - half, cy + half, z, c);
                push(out, cx + half, cy + half, z, c);
                push(out, cx + half, cy - half, z, c);
                push(out, cx - half, cy + half, z, c);
                push(out, cx + half, cy - half, z, c);
                push(out, cx - half, cy - half, z, c);
            }
        }
    }

    static void build_path(const polyline_layer& p, std::vector<vtx>& out) {
        if (p.empty()) return;
        for (size_t i = 1; i < p.points.size(); ++i) {
            vec3 a = p.points[i - 1];
            vec3 b = p.points[i];
            a.z += 0.03f;
            b.z += 0.03f;
            push_line(out, a, b, p.color);
        }
    }

    static void build_points(const point_set_layer& p, std::vector<vtx>& out) {
        for (const auto& q : p.points) push(out, q.x, q.y, q.z, p.color);
    }

    /// TF：位置 + yaw 朝向的三色坐标轴（X 红 / Y 绿 / Z 蓝）
    /// P4：整组抬到 z=+0.05 —— TF X/Y 轴与地图/costmap 同处 z=0 平面时被深度测试
    /// 剔除（画面只剩 Z 轴）；0.05 高于 map(0)/costmap(0.02)/path(0.03)/depth(0.04)，
    /// 保证 X/Y 轴在地图与 costmap 覆盖区内可见，机器人网格(≤0.37)仍正常遮挡轴线。
    static void build_tf(const tf_layer& t, std::vector<vtx>& out, const rgba* override_c) {
        if (!t.visible) return;
        const float c = std::cos(t.yaw);
        const float s = std::sin(t.yaw);
        const float L = t.axis_len;
        const float zl = 0.05f;
        const vec3 o{t.position.x, t.position.y, t.position.z + zl};
        const vec3 ax{o.x + c * L, o.y + s * L, o.z};
        const vec3 ay{o.x - s * L, o.y + c * L, o.z};
        const vec3 az{o.x, o.y, o.z + L};
        const rgba rx{0.95f, 0.25f, 0.25f, 1.0f};
        const rgba ry{0.25f, 0.90f, 0.35f, 1.0f};
        const rgba rz{0.30f, 0.55f, 0.95f, 1.0f};
        push_line(out, o, ax, override_c ? *override_c : rx);
        push_line(out, o, ay, override_c ? *override_c : ry);
        push_line(out, o, az, override_c ? *override_c : rz);
    }

    static void build_tf(const view_scene_data& d, std::vector<vtx>& out) {
        build_tf(d.robot, out, nullptr);
        if (d.has_home) {
            const rgba white{1.0f, 1.0f, 1.0f, 1.0f};
            build_tf(d.home, out, &white);
        }
    }

    /// 机器人网格：先绕 Z 转 yaw、再平移到位姿
    static void build_robot(const view_scene_data& d, std::vector<vtx>& out) {
        if (d.robot_mesh.empty()) return;
        const float c = std::cos(d.robot.yaw);
        const float s = std::sin(d.robot.yaw);
        const auto& m = d.robot_mesh;
        for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
            for (int k = 0; k < 3; ++k) {
                const vec3& p = m.positions[m.indices[i + k]];
                const float x = p.x * c - p.y * s + d.robot.position.x;
                const float y = p.x * s + p.y * c + d.robot.position.y;
                push(out, x, y, p.z + d.robot.position.z, m.color);
            }
        }
    }

    // ---------------- 提交 ----------------
    void draw(const std::vector<vtx>& v, GLenum mode, float point_size) {
        if (v.empty()) return;
        glBindVertexArray(vao_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(v.size() * sizeof(vtx)),
                     v.data(), GL_STREAM_DRAW);
        glUniform1f(u_point_, point_size);
        glDrawArrays(mode, 0, static_cast<GLsizei>(v.size()));
        glBindVertexArray(0);
    }

    GLuint prog_ = 0;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;
    GLint u_mvp_ = -1;
    GLint u_point_ = -1;
    bool ready_ = false;
};

} // namespace render
} // namespace ui
