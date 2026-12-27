#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../opengl/gl_shader.h"
#include "../opengl/gl_post.h"
#include "../opengl/gl_utils.h"
#include "../../message/print.hpp"
#include "../opengl/glew_init.h"
#include <string>
#include <array>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace postprocess {

    // 全屏四边形 - 用于后处理通道的屏幕空间四边形
    // 提供VAO/VBO设置以及各种默认着色器
    class fullscreen_quad {
    public:
        fullscreen_quad() = default;

        // 初始化VAO和VBO
        bool initialize() {
            if (initialized_) return true;

            // 全屏四边形顶点数据：位置(xy) + 纹理坐标(uv)
            // 使用两个三角形覆盖整个NDC空间 [-1,1]
            // 注意：使用大三角形方案，只需3个顶点覆盖整个屏幕
            float vertices[] = {
                // 位置(x, y)    纹理坐标(u, v)
                -1.0f, -1.0f,     0.0f, 0.0f,
                 3.0f, -1.0f,     2.0f, 0.0f,
                -1.0f,  3.0f,     0.0f, 2.0f,
            };

            // GL 唯一执行线程：整段 VAO/VBO 初始化投递。无 bs() 参与；
            // 保存/恢复绑定自洽（结尾解绑），闭包按引用捕获、调用线程阻塞等待。
            opengl::gl_post([&] {
                glGenVertexArrays(1, &vao_id_);
                glGenBuffers(1, &vbo_id_);

                glBindVertexArray(vao_id_);
                glBindBuffer(GL_ARRAY_BUFFER, vbo_id_);
                glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

                // 位置属性 (location = 0)
                glEnableVertexAttribArray(0);
                glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE,
                                      4 * sizeof(float), reinterpret_cast<void*>(0));

                // 纹理坐标属性 (location = 1)
                glEnableVertexAttribArray(1);
                glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE,
                                      4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));

                glBindVertexArray(0);
                glBindBuffer(GL_ARRAY_BUFFER, 0);
            });

            initialized_ = true;
            print(MES::_inf, "<PostProcess::FullscreenQuad> 初始化完成");
            return true;
        }

        // 销毁资源
        void destroy() {
            // GL 删除整段投递；句柄回填调用线程（shader_.reset 留在调用线程）。
            opengl::gl_post([&] {
                if (vbo_id_ != 0) {
                    glDeleteBuffers(1, &vbo_id_);
                    vbo_id_ = 0;
                }
                if (vao_id_ != 0) {
                    glDeleteVertexArrays(1, &vao_id_);
                    vao_id_ = 0;
                }
            });
            shader_.reset();
            initialized_ = false;
        }

        ~fullscreen_quad() {
            destroy();
        }

        // 直接渲染全屏四边形（使用当前绑定的着色器）
        void render() const {
            if (!initialized_) return;
            // 发射段整段投递；VAO 绑定自洽，无 bs()。
            opengl::gl_post([&] {
                glBindVertexArray(vao_id_);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindVertexArray(0);
            });
        }

        // 使用指定的着色器程序渲染
        void render_with_shader(GLuint program_id) const {
            if (!initialized_ || program_id == 0) return;
            // 整段投递（含 render 的 VAO 段）；program 绑定自洽，无 bs()。
            opengl::gl_post([&] {
                glUseProgram(program_id);
                glBindVertexArray(vao_id_);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindVertexArray(0);
                glUseProgram(0);
            });
        }

        // 渲染，并在渲染前绑定纹理
        void render_with_texture(GLuint program_id, GLuint texture_id,
                                uint32_t texture_unit = 0,
                                const std::string& uniform_name = "u_screen_texture") const {
            if (!initialized_ || program_id == 0 || texture_id == 0) return;

            // 整段投递（含 render 的 VAO 段）；program/纹理单元绑定自洽，无 bs()。
            opengl::gl_post([&] {
                glUseProgram(program_id);

                // 绑定纹理
                glActiveTexture(GL_TEXTURE0 + texture_unit);
                glBindTexture(GL_TEXTURE_2D, texture_id);
                GLint loc = glGetUniformLocation(program_id, uniform_name.c_str());
                if (loc >= 0) {
                    glUniform1i(loc, static_cast<GLint>(texture_unit));
                }

                glBindVertexArray(vao_id_);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindVertexArray(0);

                glActiveTexture(GL_TEXTURE0 + texture_unit);
                glBindTexture(GL_TEXTURE_2D, 0);
                glUseProgram(0);
            });
        }

        // 编译并缓存着色器
        bool compile_shader(const std::string& vertex_src, const std::string& fragment_src) {
            try {
                // 组合顶点和片段着色器代码
                std::string combined = vertex_src + "\n#pragma fragment\n" + fragment_src;
                shader_ = std::make_unique<opengl::gl_shader>(combined, "main");
                return shader_->is_linked();
            } catch (const std::exception& e) {
                print(MES::_err, "<PostProcess::FullscreenQuad> 着色器编译失败: " +
                      std::string(e.what()));
                return false;
            }
        }

        // 获取缓存的着色器
        opengl::gl_shader* get_shader() const {
            return shader_.get();
        }

        // 获取缓存的着色器程序ID
        GLuint get_shader_program() const {
            return shader_ ? shader_->get_gl_program() : 0;
        }

        // 获取VAO
        GLuint get_vao() const { return vao_id_; }

        // 是否已初始化
        bool is_initialized() const { return initialized_; }

        // 获取默认顶点着色器源码
        static const char* default_vertex_shader() {
            return R"GLSL(
#version 460 core

layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_tex_coord;

out vec2 v_tex_coord;

void main() {
    v_tex_coord = a_tex_coord;
    gl_Position = vec4(a_position, 0.0, 1.0);
}
)GLSL";
        }

    private:
        GLuint vao_id_ = 0;
        GLuint vbo_id_ = 0;
        bool initialized_ = false;
        std::unique_ptr<opengl::gl_shader> shader_;
    };

} // namespace postprocess
} // namespace rhi
