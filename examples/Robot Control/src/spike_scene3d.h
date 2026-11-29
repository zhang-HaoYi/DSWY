// ==============================================================================
// examples/Robot Control/src/spike_scene3d.h
// T1 混排 spike：最小 3D 场景（网格地面 + 旋转三角形），走 OpenGL 4.6 Core
//
// 用途（方案 §6 T1 质量门第 3 条）：验证 opengl_window_adapter 的
//   begin_frame → begin_3d_scene → 【本类 draw】 → end_3d_scene
//   → render_ui_overlay → finish_ui_overlay → render_ui
// 帧流程里 3D 与 UI 覆盖层同帧显示、无清屏覆盖/闪烁。
//
// 约束：
//   · GL 4.6 Core Profile（rhi/sdl2/window.h 建窗时的 SDL_GL 属性），无固定管线，
//     必须 VAO + 着色器程序；
//   · draw() 必须在 begin_3d_scene() 之后调用（上下文已 make_current）；
//   · 本类只用裸 GL，不触碰 ui 批处理，保证 UI 批次不被 3D 状态污染。
// ==============================================================================
#pragma once

#include <GL/glew.h>

#include <cmath>
#include <cstddef>
#include <vector>

namespace robot_control {

class spike_scene3d {
public:
    spike_scene3d() = default;
    spike_scene3d(const spike_scene3d&) = delete;
    spike_scene3d& operator=(const spike_scene3d&) = delete;
    ~spike_scene3d() { destroy(); }

    /// 惰性初始化（首次进入 3D 段时调用，此时 GL 上下文已 current）
    bool init() {
        if (ready_) return true;

        static const char* k_vs = R"(#version 460 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_col;
uniform mat3 u_xform;
out vec3 v_col;
void main() {
    gl_Position = vec4(u_xform * a_pos, 1.0);
    v_col = a_col;
}
)";
        static const char* k_fs = R"(#version 460 core
in vec3 v_col;
out vec4 frag_color;
void main() { frag_color = vec4(v_col, 1.0); }
)";

        const GLuint vs = compile_shader(GL_VERTEX_SHADER, k_vs);
        const GLuint fs = compile_shader(GL_FRAGMENT_SHADER, k_fs);
        if (!vs || !fs) return false;

        prog_ = glCreateProgram();
        glAttachShader(prog_, vs);
        glAttachShader(prog_, fs);
        glLinkProgram(prog_);
        glDeleteShader(vs);
        glDeleteShader(fs);

        GLint linked = GL_FALSE;
        glGetProgramiv(prog_, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            prog_ = 0;
            return false;
        }
        u_xform_ = glGetUniformLocation(prog_, "u_xform");

        build_geometry();
        return ready_;
    }

    /// 画一帧 3D（网格 z=-0.5 作地面，三角形在其上方旋转，深度测试区分前后）
    void draw(float elapsed_seconds, int width, int height) {
        if (!ready_ || width <= 0 || height <= 0) return;

        glViewport(0, 0, width, height);
        glClear(GL_DEPTH_BUFFER_BIT);      // begin_frame 只清颜色，深度由本段自清

        glUseProgram(prog_);
        glBindVertexArray(vao_);

        // 地面网格：恒等变换
        static const float k_ident[9] = { 1,0,0, 0,1,0, 0,0,1 };
        glUniformMatrix3fv(u_xform_, 1, GL_FALSE, k_ident);
        glDrawArrays(GL_LINES, 0, grid_vertices_);

        // 三角形：绕原点缓慢旋转（证明是每帧在画，而非静态贴图）
        const float a = elapsed_seconds * 0.8f;
        const float c = std::cos(a);
        const float s = std::sin(a);
        const float rot[9] = { c,s,0, -s,c,0, 0,0,1 };
        glUniformMatrix3fv(u_xform_, 1, GL_FALSE, rot);
        glDrawArrays(GL_TRIANGLES, grid_vertices_, 3);

        glBindVertexArray(0);
        glUseProgram(0);
    }

    /// 释放 GL 对象（必须在上下文仍 current 时调用；上下文已毁则跳过由 OS 回收）
    void destroy() {
        if (vbo_) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
        if (vao_) { glDeleteVertexArrays(1, &vao_); vao_ = 0; }
        if (prog_) { glDeleteProgram(prog_); prog_ = 0; }
        ready_ = false;
    }

    /// 上下文已随窗口销毁：只丢弃句柄、不再触碰 GL（析构时避免无上下文调 GL）
    void abandon() {
        vbo_ = 0; vao_ = 0; prog_ = 0; u_xform_ = -1; ready_ = false;
    }

    bool ready() const { return ready_; }

private:
    static GLuint compile_shader(GLenum type, const char* src) {
        const GLuint sh = glCreateShader(type);
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = GL_FALSE;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (ok != GL_TRUE) {
            glDeleteShader(sh);
            return 0;
        }
        return sh;
    }

    static void push_vertex(std::vector<float>& v, float x, float y, float z,
                            float r, float g, float b) {
        v.push_back(x); v.push_back(y); v.push_back(z);
        v.push_back(r); v.push_back(g); v.push_back(b);
    }

    void build_geometry() {
        std::vector<float> data;
        data.reserve(6 * (12 * 2 + 3));

        // ── 地面网格：11×11 线框铺满 NDC，z=-0.5（在三角形之后）──
        const float grid_z = -0.5f;
        const float gr = 0.24f, gg = 0.30f, gb = 0.36f;
        constexpr int k_n = 10;
        for (int i = 0; i <= k_n; ++i) {
            const float t = -1.0f + 2.0f * static_cast<float>(i) / k_n;
            push_vertex(data, -1.0f, t, grid_z, gr, gg, gb);   // 横线
            push_vertex(data,  1.0f, t, grid_z, gr, gg, gb);
            push_vertex(data, t, -1.0f, grid_z, gr, gg, gb);   // 竖线
            push_vertex(data, t,  1.0f, grid_z, gr, gg, gb);
        }
        grid_vertices_ = static_cast<int>(data.size() / 6);

        // ── 三角形：三顶点 z 各不相同（-0.2 / 0.0 / 0.2），CCW 正面朝向相机 ──
        push_vertex(data, -0.38f, -0.32f, -0.2f, 0.91f, 0.33f, 0.24f);
        push_vertex(data,  0.38f, -0.32f, -0.2f, 0.33f, 0.71f, 0.24f);
        push_vertex(data,  0.00f,  0.42f, -0.2f, 0.24f, 0.51f, 0.91f);

        glGenVertexArrays(1, &vao_);
        glGenBuffers(1, &vbo_);
        glBindVertexArray(vao_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(data.size() * sizeof(float)),
                     data.data(), GL_STATIC_DRAW);

        constexpr GLsizei k_stride = 6 * static_cast<GLsizei>(sizeof(float));
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, k_stride, nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, k_stride,
                              reinterpret_cast<const void*>(3 * sizeof(float)));
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        ready_ = (vao_ != 0 && vbo_ != 0 && prog_ != 0);
    }

    GLuint prog_ = 0;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;
    GLint u_xform_ = -1;
    int grid_vertices_ = 0;
    bool ready_ = false;
};

} // namespace robot_control
