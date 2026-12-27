#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "post_effect.h"
#include "render_target.h"
#include "../opengl/gl_post.h"
#include "fullscreen_quad.h"
#include "../../message/print.hpp"
#include <vector>
#include <memory>
#include <string>
#include <algorithm>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace postprocess {

    // 后处理效果链管理器
    // 管理多个后处理效果的顺序应用，使用ping-pong缓冲优化
    class effect_chain {
    public:
        effect_chain() = default;

        ~effect_chain() {
            shutdown();
        }

        // 初始化效果链
        bool initialize(uint32_t width, uint32_t height) {
            width_ = width;
            height_ = height;

            if (!quad_.initialize()) {
                print(MES::_err, "<PostProcess::EffectChain> 全屏四边形初始化失败");
                return false;
            }

            // 创建两个ping-pong渲染目标
            ping_target_ = pool_.acquire(width, height);
            pong_target_ = pool_.acquire(width, height);

            if (!ping_target_ || !pong_target_) {
                print(MES::_err, "<PostProcess::EffectChain> 渲染目标创建失败");
                return false;
            }

            print(MES::_inf, "<PostProcess::EffectChain> 初始化完成: " +
                  std::to_string(width) + "x" + std::to_string(height));
            return true;
        }

        // 关闭效果链
        void shutdown() {
            for (auto& effect : effects_) {
                effect->shutdown();
            }
            effects_.clear();
            quad_.destroy();
            pool_.release_all();
        }

        // 添加效果到链末尾
        void add_effect(post_effect::ptr effect) {
            if (!effect) return;
            effect->initialize(&quad_);
            effects_.push_back(effect);
            print(MES::_inf, "<PostProcess::EffectChain> 添加效果: " + effect->get_name());
        }

        // 移除效果
        void remove_effect(const std::string& name) {
            auto it = std::find_if(effects_.begin(), effects_.end(),
                [&name](const post_effect::ptr& e) {
                    return e->get_name() == name;
                });
            if (it != effects_.end()) {
                (*it)->shutdown();
                effects_.erase(it);
                print(MES::_inf, "<PostProcess::EffectChain> 移除效果: " + name);
            }
        }

        // 清空所有效果
        void clear_effects() {
            for (auto& effect : effects_) {
                effect->shutdown();
            }
            effects_.clear();
            print(MES::_inf, "<PostProcess::EffectChain> 清空所有效果");
        }

        // 移动效果位置
        void move_effect(const std::string& name, size_t new_index) {
            auto it = std::find_if(effects_.begin(), effects_.end(),
                [&name](const post_effect::ptr& e) {
                    return e->get_name() == name;
                });
            if (it == effects_.end()) return;

            auto effect = *it;
            effects_.erase(it);
            if (new_index >= effects_.size()) {
                effects_.push_back(effect);
            } else {
                effects_.insert(effects_.begin() + new_index, effect);
            }
        }

        // 获取效果
        post_effect::ptr get_effect(const std::string& name) const {
            for (auto& e : effects_) {
                if (e->get_name() == name) return e;
            }
            return nullptr;
        }

        // 获取所有效果
        const std::vector<post_effect::ptr>& get_effects() const {
            return effects_;
        }

        // 获取效果数量
        size_t get_effect_count() const {
            return effects_.size();
        }

        // 计算启用的效果数
        size_t get_enabled_count() const {
            size_t count = 0;
            for (auto& e : effects_) {
                if (e->is_enabled()) count++;
            }
            return count;
        }

        // 处理渲染：将输入纹理经过所有效果处理后输出到output_fbo
        // input_texture_id: 场景渲染结果的OpenGL纹理ID
        // output_fbo: 最终输出帧缓冲区（0=默认帧缓冲区）
        void process(GLuint input_texture_id, GLuint output_fbo = 0) {
            if (effects_.empty()) {
                // 没有效果，直接复制到输出
                blit_to_output(input_texture_id, output_fbo);
                return;
            }

            // 收集启用的效果
            std::vector<post_effect*> enabled_effects;
            for (auto& e : effects_) {
                if (e->is_enabled()) {
                    enabled_effects.push_back(e.get());
                }
            }

            if (enabled_effects.empty()) {
                blit_to_output(input_texture_id, output_fbo);
                return;
            }

            // 使用ping-pong缓冲应用效果链
            bool use_ping = true;
            GLuint current_input = input_texture_id;

            for (size_t i = 0; i < enabled_effects.size(); ++i) {
                bool is_last = (i == enabled_effects.size() - 1);
                render_target::ptr target = use_ping ? ping_target_ : pong_target_;

                GLuint target_fbo = is_last ? output_fbo : target->get_fbo_id();

                enabled_effects[i]->apply(current_input, target_fbo, width_, height_);

                // 切换到另一个缓冲作为下次输入
                if (!is_last) {
                    current_input = target->get_color_texture_id();
                    use_ping = !use_ping;
                }
            }
        }

        // 窗口大小变化
        void on_resize(uint32_t width, uint32_t height) {
            width_ = width;
            height_ = height;
            pool_.resize_all(width, height);

            for (auto& effect : effects_) {
                effect->on_resize(width, height);
            }
        }

        // 禁用所有效果
        void disable_all() {
            for (auto& e : effects_) {
                e->set_enabled(false);
            }
        }

        // 启用所有效果
        void enable_all() {
            for (auto& e : effects_) {
                e->set_enabled(true);
            }
        }

    private:
        // 直接将输入纹理blit到输出
        void blit_to_output(GLuint input_texture_id, GLuint output_fbo) {
            // 保存/恢复 FBO 绑定态是 GL 上下文态（非 bs()），整段投递自洽。
            // 无 bs()；quad_.render_with_texture 改为闭包内直接发射，避免重复投递。
            const GLuint program = quad_.get_shader_program();
            const GLuint quad_vao = quad_.get_vao();
            const GLuint ping_fbo = ping_target_ ? ping_target_->get_fbo_id() : 0;
            const uint32_t w = width_, h = height_;
            opengl::gl_post([&] {
                if (output_fbo == 0) {
                    // 输出到默认帧缓冲区，使用全屏四边形（内联 render_with_texture）
                    if (program == 0 || input_texture_id == 0) return;
                    glUseProgram(program);
                    glActiveTexture(GL_TEXTURE0);
                    glBindTexture(GL_TEXTURE_2D, input_texture_id);
                    GLint loc = glGetUniformLocation(program, "u_screen_texture");
                    if (loc >= 0) glUniform1i(loc, 0);
                    glBindVertexArray(quad_vao);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    glBindVertexArray(0);
                    glBindTexture(GL_TEXTURE_2D, 0);
                    glUseProgram(0);
                } else {
                    // 输出到指定FBO，使用glBlitFramebuffer
                    GLint prev_read_fbo, prev_draw_fbo;
                    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_read_fbo);
                    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev_draw_fbo);

                    glBindFramebuffer(GL_READ_FRAMEBUFFER, ping_fbo);
                    // 先将输入纹理附加到ping FBO的color attachment
                    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                           GL_TEXTURE_2D, input_texture_id, 0);

                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, output_fbo);
                    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h,
                                      GL_COLOR_BUFFER_BIT, GL_NEAREST);

                    glBindFramebuffer(GL_READ_FRAMEBUFFER, prev_read_fbo);
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prev_draw_fbo);
                }
            });
        }

        uint32_t width_ = 0;
        uint32_t height_ = 0;
        fullscreen_quad quad_;
        render_target_pool pool_;
        render_target::ptr ping_target_;
        render_target::ptr pong_target_;
        std::vector<post_effect::ptr> effects_;
    };

} // namespace postprocess
} // namespace rhi
