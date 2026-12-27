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

    // 色调映射模式
    enum class tone_map_mode {
        reinhard,           // Reinhard 色调映射
        reinhard_extended,  // Reinhard 扩展版（可调节白点）
        aces,               // ACES 电影级色调映射
        uncharted2,         // Uncharted 2 电影色调映射（Filmic）
        aces_fitted         // ACES 近似拟合版（Narkowicz 2015）
    };

    // 色调映射后处理效果
    // 将HDR高动态范围颜色映射到LDR显示范围
    class tone_mapping_effect : public post_effect {
    public:
        tone_mapping_effect()
            : post_effect("tone_mapping") {
            register_param(effect_param::make_float("exposure", 1.0f, 0.01f, 10.0f, "曝光度"));
            register_param(effect_param::make_float("gamma", 2.2f, 0.5f, 4.0f, "伽马值"));
            register_param(effect_param::make_float("white_point", 1.0f, 0.1f, 10.0f, "白点（用于Reinhard扩展版）"));
            register_param(effect_param::make_bool("enable_gamma", true, "启用伽马校正"));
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
            const float exposure = get_param("exposure")->as_float();
            const float gamma = get_param("gamma")->as_float();
            const float white_point = get_param("white_point")->as_float();
            const int enable_gamma = get_param("enable_gamma")->as_bool() ? 1 : 0;
            const int mode = static_cast<int>(current_mode_);
            opengl::gl_post([&] {
                glBindFramebuffer(GL_FRAMEBUFFER, output_fbo);
                glViewport(0, 0, width, height);

                glDisable(GL_DEPTH_TEST);
                glDisable(GL_CULL_FACE);
                glDisable(GL_BLEND);

                glUseProgram(program_id_);

                set_uniform_1f("u_exposure", exposure);
                set_uniform_1f("u_gamma", gamma);
                set_uniform_1f("u_white_point", white_point);
                set_uniform_1i("u_enable_gamma", enable_gamma);

                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, input_texture_id);
                set_uniform_1i("u_screen_texture", 0);

                set_uniform_1i("u_tone_map_mode", mode);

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

        void set_mode(tone_map_mode mode) { current_mode_ = mode; }
        tone_map_mode get_mode() const { return current_mode_; }

    private:
        bool compile_shader() {
            const char* vertex_src = fullscreen_quad::default_vertex_shader();

            const char* fragment_src = R"GLSL(
in vec2 v_tex_coord;
out vec4 frag_color;
uniform sampler2D u_screen_texture;
uniform int u_tone_map_mode;
uniform float u_exposure;
uniform float u_gamma;
uniform float u_white_point;
uniform bool u_enable_gamma;

vec3 reinhard(vec3 c) { return c / (c + 1.0); }

vec3 reinhard_ext(vec3 c, float w) {
    vec3 n = c * (1.0 + c / (w * w));
    return n / (1.0 + c);
}

vec3 aces_fitted(vec3 c) {
    return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
}

vec3 uncharted2(vec3 c) {
    float A = 0.15, B = 0.50, C = 0.10, D = 0.20, E = 0.02, F = 0.30;
    vec3 f(vec3 x) { return ((x*(A*x+C*B)+D*E)/(x*(A*x+B)+D*F)) - E/F; }
    return f(c * 2.0) / f(vec3(11.2));
}

void main() {
    vec3 c = texture(u_screen_texture, v_tex_coord).rgb;
    c *= u_exposure;

    if (u_tone_map_mode == 0) c = reinhard(c);
    else if (u_tone_map_mode == 1) c = reinhard_ext(c, u_white_point);
    else if (u_tone_map_mode == 3) c = uncharted2(c);
    else c = aces_fitted(c);

    if (u_enable_gamma && u_gamma > 0.0)
        c = pow(c, vec3(1.0 / u_gamma));

    frag_color = vec4(c, 1.0);
}
)GLSL";

            std::string combined = std::string(vertex_src) + "\n#pragma fragment\n" + fragment_src;
            try {
                compiled_shader_ = std::make_unique<opengl::gl_shader>(combined, "main");
                if (compiled_shader_ && compiled_shader_->is_linked()) {
                    program_id_ = compiled_shader_->get_gl_program();
                    print(MES::_inf, "<PostProcess::ToneMapping> 着色器编译成功");
                    return true;
                }
            } catch (const std::exception& e) {
                print(MES::_err, "<PostProcess::ToneMapping> 着色器编译失败: " +
                      std::string(e.what()));
            }
            compiled_shader_.reset();
            return false;
        }

        // 下列 set_uniform_* 仅在 apply() 的投递闭包内被调用（执行线程），
        // 无需在此重复投递。参数求值已前移到调用线程，避免闭包读 get_param。
        void set_uniform_1f(const char* name, float val) {
            GLint loc = glGetUniformLocation(program_id_, name);
            if (loc >= 0) glUniform1f(loc, val);
        }

        void set_uniform_1i(const char* name, int val) {
            GLint loc = glGetUniformLocation(program_id_, name);
            if (loc >= 0) glUniform1i(loc, val);
        }

        GLuint program_id_ = 0;
        tone_map_mode current_mode_ = tone_map_mode::aces_fitted;
        std::unique_ptr<opengl::gl_shader> compiled_shader_;
    };

} // namespace postprocess
} // namespace rhi
