#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../types.h"
#include "../opengl/gl_resources.h"
#include "../opengl/gl_post.h"
#include "../opengl/gl_device.h"
#include "../opengl/gl_utils.h"
#include "../opengl/glew_init.h"
#include "../../message/print.hpp"
#include <memory>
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

    // 渲染目标 - 管理离屏渲染的纹理和帧缓冲区
    // 每个渲染目标包含一个颜色纹理和一个对应的FBO
    class render_target {
    public:
        using ptr = std::shared_ptr<render_target>;

        render_target() = default;

        // 创建指定尺寸的渲染目标
        bool create(uint32_t width, uint32_t height,
                    texture_format format = texture_format::r8g8b8a8_unorm,
                    bool create_depth = false) {
            width_ = width;
            height_ = height;
            format_ = format;

            // 创建颜色纹理
            extents3d extents{width, height, 1};
            color_texture_ = std::make_unique<opengl::gl_texture>(
                texture_type::texture_2d, format, extents, 1, 1,
                texture_usage::color_attachment | texture_usage::sampled
            );

            // GL 唯一执行线程：纹理参数 + FBO 创建 + 完整性检查整段投递。
            // 无 bs()；FBO 绑定自洽（结尾解绑）；status 回填调用线程判错。
            // 注意：create_depth_attachment 改在闭包内直接展开，避免重复投递。
            const GLuint color_tex = color_texture_->get_gl_texture();
            GLenum status = GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
            opengl::gl_post([&] {
                // 设置纹理过滤参数
                glBindTexture(GL_TEXTURE_2D, color_tex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glBindTexture(GL_TEXTURE_2D, 0);

                // 创建帧缓冲区
                glGenFramebuffers(1, &fbo_id_);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo_id_);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                       GL_TEXTURE_2D, color_tex, 0);

                // 可选的深度附件（原 create_depth_attachment 内容，闭包内直接展开）
                if (create_depth) {
                    glGenRenderbuffers(1, &depth_rbo_id_);
                    glBindRenderbuffer(GL_RENDERBUFFER, depth_rbo_id_);
                    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8,
                                          width_, height_);
                    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                                              GL_RENDERBUFFER, depth_rbo_id_);
                    glBindRenderbuffer(GL_RENDERBUFFER, 0);
                }

                // 检查帧缓冲区完整性
                status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
            });

            if (status != GL_FRAMEBUFFER_COMPLETE) {
                print(MES::_err, "<PostProcess::RenderTarget> 帧缓冲区不完整: 0x" +
                      std::to_string(status));
                return false;
            }

            print(MES::_inf, "<PostProcess::RenderTarget> 创建渲染目标: " +
                  std::to_string(width) + "x" + std::to_string(height));
            return true;
        }

        // 销毁资源
        void destroy() {
            // GL 删除整段投递；句柄回填调用线程（color_texture_.reset 留在调用线程）。
            opengl::gl_post([&] {
                if (depth_rbo_id_ != 0) {
                    glDeleteRenderbuffers(1, &depth_rbo_id_);
                    depth_rbo_id_ = 0;
                }
                if (fbo_id_ != 0) {
                    glDeleteFramebuffers(1, &fbo_id_);
                    fbo_id_ = 0;
                }
            });
            color_texture_.reset();
        }

        ~render_target() {
            destroy();
        }

        // 绑定为渲染目标
        void bind() const {
            // 绑定态是 GL 上下文态（非 bs()），整段投递；调用线程不碰上下文。
            opengl::gl_post([&] {
                glBindFramebuffer(GL_FRAMEBUFFER, fbo_id_);
                glViewport(0, 0, width_, height_);
            });
        }

        // 解绑（恢复默认帧缓冲区）
        static void unbind() {
            opengl::gl_post([] {
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
            });
        }

        // 绑定颜色纹理到指定纹理单元
        void bind_texture(uint32_t unit = 0) const {
            color_texture_->bind(unit);
        }

        // 获取颜色纹理的OpenGL ID
        GLuint get_color_texture_id() const {
            return color_texture_ ? color_texture_->get_gl_texture() : 0;
        }

        // 获取帧缓冲区ID
        GLuint get_fbo_id() const {
            return fbo_id_;
        }

        // 获取尺寸
        uint32_t get_width() const { return width_; }
        uint32_t get_height() const { return height_; }

        // 调整大小（重新创建）
        bool resize(uint32_t width, uint32_t height) {
            destroy();
            return create(width, height, format_, depth_rbo_id_ != 0);
        }

    private:
        // 深度附件创建已内联到 create() 的投递闭包内（避免重复投递），本函数保留为
        // 兼容占位：若被调用则同样整段投递。
        void create_depth_attachment() {
            opengl::gl_post([&] {
                glGenRenderbuffers(1, &depth_rbo_id_);
                glBindRenderbuffer(GL_RENDERBUFFER, depth_rbo_id_);
                glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8,
                                      width_, height_);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                                          GL_RENDERBUFFER, depth_rbo_id_);
                glBindRenderbuffer(GL_RENDERBUFFER, 0);
            });
        }

        uint32_t width_ = 0;
        uint32_t height_ = 0;
        texture_format format_ = texture_format::r8g8b8a8_unorm;
        GLuint fbo_id_ = 0;
        GLuint depth_rbo_id_ = 0;
        std::unique_ptr<opengl::gl_texture> color_texture_;
    };

    // 渲染目标池 - 管理多个离屏渲染目标，支持双缓冲ping-pong
    class render_target_pool {
    public:
        // 获取或创建渲染目标
        render_target::ptr acquire(uint32_t width, uint32_t height) {
            // 先尝试复用已有目标
            for (auto& target : pool_) {
                if (target->get_width() == width && target->get_height() == height) {
                    return target;
                }
            }

            // 创建新目标
            auto target = std::make_shared<render_target>();
            if (target->create(width, height)) {
                pool_.push_back(target);
                return target;
            }
            return nullptr;
        }

        // 调整所有目标大小
        void resize_all(uint32_t width, uint32_t height) {
            for (auto& target : pool_) {
                target->resize(width, height);
            }
        }

        // 释放所有目标
        void release_all() {
            pool_.clear();
        }

    private:
        std::vector<render_target::ptr> pool_;
    };

} // namespace postprocess
} // namespace rhi
