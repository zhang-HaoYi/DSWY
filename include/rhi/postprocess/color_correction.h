#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "post_effect.h"
#include "fullscreen_quad.h"
#include "../opengl/gl_shader.h"
#include "../opengl/gl_post.h"
#include "../opengl/gl_utils.h"
#include "../../message/print.hpp"
#include "../opengl/glew_init.h"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace postprocess {

    // 色彩校正后处理效果
    // 包含伽马校正、亮度、对比度、饱和度、色调、LUT等调整
    class color_correction_effect : public post_effect {
    public:
        color_correction_effect()
            : post_effect("color_correction") {
            register_param(effect_param::make_float("brightness", 0.0f, -1.0f, 1.0f, "亮度偏移"));
            register_param(effect_param::make_float("contrast", 1.0f, 0.0f, 3.0f, "对比度系数"));
            register_param(effect_param::make_float("saturation", 1.0f, 0.0f, 3.0f, "饱和度系数"));
            register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值"));
            register_param(effect_param::make_float("hue_shift", 0.0f, -1.0f, 1.0f, "色调偏移"));
            register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正"));
            register_param(effect_param::make_bool("enable_hue", false, "启用色调偏移"));
        }

        bool initialize(fullscreen_quad* quad) override {
            post_effect::initialize(quad);
            return compile_shader();
        }

        void apply(GLuint input_texture_id, GLuint output_fbo,
                  uint32_t width, uint32_t height) override {
            if (!enabled_ || program_id_ == 0) return;

            // 参数先在本线程取好（get_param 非 GL 调用），整段发射投递执行线程。
            // 无 bs()；FBO/program/纹理绑定自洽；quad_->render 改为闭包内直接展开。
            const float brightness = get_param("brightness")->as_float();
            const float contrast = get_param("contrast")->as_float();
            const float saturation = get_param("saturation")->as_float();
            const float gamma = get_param("gamma")->as_float();
            const float hue_shift = get_param("hue_shift")->as_float();
            const int enable_gamma = get_param("enable_gamma")->as_bool() ? 1 : 0;
            const int enable_hue = get_param("enable_hue")->as_bool() ? 1 : 0;
            opengl::gl_post([&] {
                glBindFramebuffer(GL_FRAMEBUFFER, output_fbo);
                glViewport(0, 0, width, height);

                glDisable(GL_DEPTH_TEST);
                glDisable(GL_CULL_FACE);
                glDisable(GL_BLEND);

                glUseProgram(program_id_);

                set_uniform_1f("u_brightness", brightness);
                set_uniform_1f("u_contrast", contrast);
                set_uniform_1f("u_saturation", saturation);
                set_uniform_1f("u_gamma", gamma);
                set_uniform_1f("u_hue_shift", hue_shift);
                set_uniform_1i("u_enable_gamma", enable_gamma);
                set_uniform_1i("u_enable_hue", enable_hue);

                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, input_texture_id);
                set_uniform_1i("u_screen_texture", 0);

                // quad_->render() 内联：VAO 绑定自洽
                glBindVertexArray(quad_->get_vao());
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glBindVertexArray(0);

                glBindTexture(GL_TEXTURE_2D, 0);
                glUseProgram(0);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
            });
        }

        void shutdown() override {
            compiled_shader_.reset();
            program_id_ = 0;
        }

    private:
        bool compile_shader() {
            const char* vertex_src = fullscreen_quad::default_vertex_shader();

            const char* fragment_src = R"GLSL(
#version 460 core

in vec2 v_tex_coord;
out vec4 frag_color;

uniform sampler2D u_screen_texture;
uniform float u_brightness;
uniform float u_contrast;
uniform float u_saturation;
uniform float u_gamma;
uniform float u_hue_shift;
uniform bool u_enable_gamma;
uniform bool u_enable_hue;

// RGB转HSV色调偏移
vec3 rgb_to_hsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));

    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

vec3 hsv_to_rgb(vec3 c) {
    vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

void main() {
    vec3 color = texture(u_screen_texture, v_tex_coord).rgb;

    // 亮度调整（加法偏移）
    color += u_brightness;

    // 对比度调整（以0.5为中心缩放）
    color = (color - 0.5) * u_contrast + 0.5;
    color = clamp(color, 0.0, 1.0);

    // 饱和度调整
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = mix(vec3(luminance), color, u_saturation);

    // 色调偏移
    if (u_enable_hue) {
        vec3 hsv = rgb_to_hsv(color);
        hsv.x = fract(hsv.x + u_hue_shift);
        color = hsv_to_rgb(hsv);
    }

    // 伽马校正
    if (u_enable_gamma && u_gamma > 0.0) {
        color = pow(color, vec3(1.0 / u_gamma));
    }

    frag_color = vec4(color, 1.0);
}
)GLSL";

            std::string combined = std::string(vertex_src) + "\n#pragma fragment\n" + fragment_src;

            try {
                compiled_shader_ = std::make_unique<opengl::gl_shader>(combined, "main");
                if (compiled_shader_ && compiled_shader_->is_linked()) {
                    program_id_ = compiled_shader_->get_gl_program();
                    print(MES::_inf, "<PostProcess::ColorCorrection> 着色器编译成功");
                    return true;
                }
            } catch (const std::exception& e) {
                print(MES::_err, "<PostProcess::ColorCorrection> 着色器编译失败: " +
                      std::string(e.what()));
            }
            compiled_shader_.reset();
            return false;
        }

        // 仅在 apply() 的投递闭包内被调用（执行线程），无需在此重复投递。
        void set_uniform_1f(const char* name, float val) {
            GLint loc = glGetUniformLocation(program_id_, name);
            if (loc >= 0) glUniform1f(loc, val);
        }

        void set_uniform_1i(const char* name, int val) {
            GLint loc = glGetUniformLocation(program_id_, name);
            if (loc >= 0) glUniform1i(loc, val);
        }

        GLuint program_id_ = 0;
        std::unique_ptr<opengl::gl_shader> compiled_shader_;
    };

} // namespace postprocess
} // namespace rhi
