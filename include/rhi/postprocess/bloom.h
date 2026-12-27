#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "post_effect.h"
#include "fullscreen_quad.h"
#include "render_target.h"
#include "../opengl/gl_shader.h"
#include "../opengl/gl_post.h"
#include "../opengl/gl_utils.h"
#include "../../message/print.hpp"
#include "../opengl/glew_init.h"
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace postprocess {

    // 泛光（Bloom）后处理效果
    // 通过提取亮部、高斯模糊、合成三步实现泛光效果
    class bloom_effect : public post_effect {
    public:
        bloom_effect()
            : post_effect("bloom") {
            register_param(effect_param::make_float("threshold", 0.8f, 0.0f, 5.0f, "亮度提取阈值"));
            register_param(effect_param::make_float("intensity", 0.5f, 0.0f, 3.0f, "泛光强度"));
            register_param(effect_param::make_float("radius", 5.0f, 1.0f, 20.0f, "模糊半径"));
            register_param(effect_param::make_float("soft_knee", 0.5f, 0.0f, 1.0f, "软阈值过渡"));
        }

        bool initialize(fullscreen_quad* quad) override {
            post_effect::initialize(quad);
            return compile_shaders();
        }

        void apply(GLuint input_texture_id, GLuint output_fbo,
                  uint32_t width, uint32_t height) override {
            if (!enabled_ || extract_program_ == 0) return;

            // 确保中间渲染目标尺寸正确
            ensure_targets(width, height);

            // 第一步：提取亮部到bloom_target_
            extract_bright(input_texture_id);

            // 第二步：对亮部进行高斯模糊（水平+垂直两遍）
            blur_bright();

            // 第三步：将模糊后的亮部合成回原场景
            composite(input_texture_id, output_fbo, width, height);
        }

        void shutdown() override {
            extract_shader_.reset();
            blur_shader_.reset();
            composite_shader_.reset();
            extract_program_ = 0;
            blur_program_ = 0;
            composite_program_ = 0;
            bloom_target_.reset();
            blur_temp_.reset();
        }

        void on_resize(uint32_t width, uint32_t height) override {
            ensure_targets(width, height);
        }

    private:
        bool compile_shaders() {
            if (!compile_extract_shader()) return false;
            if (!compile_blur_shader()) return false;
            if (!compile_composite_shader()) return false;
            print(MES::_inf, "<PostProcess::Bloom> 所有着色器编译成功");
            return true;
        }

        bool compile_extract_shader() {
            const char* vs = fullscreen_quad::default_vertex_shader();
            const char* fs = R"GLSL(
in vec2 v_tex_coord;
out vec4 frag_color;
uniform sampler2D u_screen_texture;
uniform float u_threshold;
uniform float u_soft_knee;

void main() {
    vec3 color = texture(u_screen_texture, v_tex_coord).rgb;
    float brightness = dot(color, vec3(0.2126, 0.7152, 0.0722));

    float knee = u_threshold * u_soft_knee;
    float soft = brightness - u_threshold + knee;
    soft = clamp(soft, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 0.00001);
    float contribution = max(soft, brightness - u_threshold);
    contribution /= max(brightness, 0.00001);

    frag_color = vec4(color * contribution, 1.0);
}
)GLSL";
            std::string combined = std::string(vs) + "\n#pragma fragment\n" + fs;
            try {
                extract_shader_ = std::make_unique<opengl::gl_shader>(combined, "main");
                extract_program_ = extract_shader_->get_gl_program();
                return true;
            } catch (const std::exception& e) {
                print(MES::_err, "<PostProcess::Bloom> 提取着色器编译失败: " + std::string(e.what()));
                return false;
            }
        }

        bool compile_blur_shader() {
            const char* vs = fullscreen_quad::default_vertex_shader();
            const char* fs = R"GLSL(
in vec2 v_tex_coord;
out vec4 frag_color;
uniform sampler2D u_screen_texture;
uniform bool u_horizontal;
uniform float u_radius;
uniform vec2 u_texel_size;

const float GAUSSIAN_WEIGHTS[5] = float[](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);

void main() {
    vec2 offset = u_horizontal ? vec2(u_texel_size.x, 0.0) : vec2(0.0, u_texel_size.y);

    vec3 result = texture(u_screen_texture, v_tex_coord).rgb * GAUSSIAN_WEIGHTS[0];
    for (int i = 1; i < 5; ++i) {
        result += texture(u_screen_texture, v_tex_coord + offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i];
        result += texture(u_screen_texture, v_tex_coord - offset * float(i) * u_radius).rgb * GAUSSIAN_WEIGHTS[i];
    }

    frag_color = vec4(result, 1.0);
}
)GLSL";
            std::string combined = std::string(vs) + "\n#pragma fragment\n" + fs;
            try {
                blur_shader_ = std::make_unique<opengl::gl_shader>(combined, "main");
                blur_program_ = blur_shader_->get_gl_program();
                return true;
            } catch (const std::exception& e) {
                print(MES::_err, "<PostProcess::Bloom> 模糊着色器编译失败: " + std::string(e.what()));
                return false;
            }
        }

        bool compile_composite_shader() {
            const char* vs = fullscreen_quad::default_vertex_shader();
            const char* fs = R"GLSL(
in vec2 v_tex_coord;
out vec4 frag_color;
uniform sampler2D u_screen_texture;
uniform sampler2D u_bloom_texture;
uniform float u_intensity;

void main() {
    vec3 scene = texture(u_screen_texture, v_tex_coord).rgb;
    vec3 bloom = texture(u_bloom_texture, v_tex_coord).rgb;
    vec3 combined = scene + bloom * u_intensity;
    frag_color = vec4(combined, 1.0);
}
)GLSL";
            std::string combined = std::string(vs) + "\n#pragma fragment\n" + fs;
            try {
                composite_shader_ = std::make_unique<opengl::gl_shader>(combined, "main");
                composite_program_ = composite_shader_->get_gl_program();
                return true;
            } catch (const std::exception& e) {
                print(MES::_err, "<PostProcess::Bloom> 合成着色器编译失败: " + std::string(e.what()));
                return false;
            }
        }

        void ensure_targets(uint32_t width, uint32_t height) {
            if (!bloom_target_ || bloom_target_->get_width() != width ||
                bloom_target_->get_height() != height) {
                bloom_target_ = std::make_unique<render_target>();
                bloom_target_->create(width, height);
            }
            if (!blur_temp_ || blur_temp_->get_width() != width ||
                blur_temp_->get_height() != height) {
                blur_temp_ = std::make_unique<render_target>();
                blur_temp_->create(width, height);
            }
        }

        void extract_bright(GLuint input_texture) {
            // 参数先在本线程取好；整段发射投递。无 bs()；FBO/program/纹理绑定自洽。
            const float threshold = get_param("threshold")->as_float();
            const float soft_knee = get_param("soft_knee")->as_float();
            GLuint fbo = bloom_target_->get_fbo_id();
            GLuint vao = quad_->get_vao();
            const uint32_t tw = bloom_target_->get_width();
            const uint32_t th = bloom_target_->get_height();
            opengl::gl_post([&] {
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                glViewport(0, 0, tw, th);

                glDisable(GL_DEPTH_TEST);
                glDisable(GL_BLEND);

                glUseProgram(extract_program_);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, input_texture);
                glUniform1i(glGetUniformLocation(extract_program_, "u_screen_texture"), 0);
                glUniform1f(glGetUniformLocation(extract_program_, "u_threshold"), threshold);
                glUniform1f(glGetUniformLocation(extract_program_, "u_soft_knee"), soft_knee);

                glBindVertexArray(vao);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindVertexArray(0);

                glUseProgram(0);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
            });
        }

        void blur_bright() {
            // 参数与资源句柄先在本线程取好；整段发射投递。无 bs()；绑定自洽。
            float radius = get_param("radius")->as_float();
            uint32_t w = bloom_target_->get_width();
            uint32_t h = bloom_target_->get_height();
            GLuint bloom_tex = bloom_target_->get_color_texture_id();
            GLuint temp_tex = blur_temp_->get_color_texture_id();
            GLuint bloom_fbo = bloom_target_->get_fbo_id();
            GLuint temp_fbo = blur_temp_->get_fbo_id();
            GLuint vao = quad_->get_vao();
            opengl::gl_post([&] {
                glUseProgram(blur_program_);
                GLint loc_tex = glGetUniformLocation(blur_program_, "u_screen_texture");
                GLint loc_horiz = glGetUniformLocation(blur_program_, "u_horizontal");
                GLint loc_radius = glGetUniformLocation(blur_program_, "u_radius");
                GLint loc_texel = glGetUniformLocation(blur_program_, "u_texel_size");

                // 水平模糊（blur_temp_ FBO）
                glBindFramebuffer(GL_FRAMEBUFFER, temp_fbo);
                glViewport(0, 0, w, h);
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_BLEND);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, bloom_tex);
                if (loc_tex >= 0) glUniform1i(loc_tex, 0);
                if (loc_horiz >= 0) glUniform1i(loc_horiz, 1);
                if (loc_radius >= 0) glUniform1f(loc_radius, radius);
                if (loc_texel >= 0) glUniform2f(loc_texel, 1.0f / w, 1.0f / h);
                glBindVertexArray(vao);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindVertexArray(0);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);

                // 垂直模糊（bloom_target_ FBO）
                glBindFramebuffer(GL_FRAMEBUFFER, bloom_fbo);
                glViewport(0, 0, w, h);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, temp_tex);
                if (loc_tex >= 0) glUniform1i(loc_tex, 0);
                if (loc_horiz >= 0) glUniform1i(loc_horiz, 0);
                if (loc_radius >= 0) glUniform1f(loc_radius, radius);
                if (loc_texel >= 0) glUniform2f(loc_texel, 1.0f / w, 1.0f / h);
                glBindVertexArray(vao);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindVertexArray(0);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);

                glUseProgram(0);
            });
        }

        void composite(GLuint input_texture, GLuint output_fbo,
                      uint32_t width, uint32_t height) {
            // 参数与资源句柄先在本线程取好；整段发射投递。无 bs()；绑定自洽。
            const float intensity = get_param("intensity")->as_float();
            const GLuint bloom_tex = bloom_target_->get_color_texture_id();
            const GLuint vao = quad_->get_vao();
            opengl::gl_post([&] {
            glBindFramebuffer(GL_FRAMEBUFFER, output_fbo);
            glViewport(0, 0, width, height);

            glDisable(GL_DEPTH_TEST);
            glDisable(GL_BLEND);

            glUseProgram(composite_program_);

            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, input_texture);
            glUniform1i(glGetUniformLocation(composite_program_, "u_screen_texture"), 0);

            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, bloom_tex);
            glUniform1i(glGetUniformLocation(composite_program_, "u_bloom_texture"), 1);

            glUniform1f(glGetUniformLocation(composite_program_, "u_intensity"),
                       intensity);

            glBindVertexArray(vao);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glBindVertexArray(0);

            glUseProgram(0);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            });
        }

        GLuint extract_program_ = 0;
        GLuint blur_program_ = 0;
        GLuint composite_program_ = 0;
        std::unique_ptr<opengl::gl_shader> extract_shader_;
        std::unique_ptr<opengl::gl_shader> blur_shader_;
        std::unique_ptr<opengl::gl_shader> composite_shader_;
        std::unique_ptr<render_target> bloom_target_;
        std::unique_ptr<render_target> blur_temp_;
    };

} // namespace postprocess
} // namespace rhi
