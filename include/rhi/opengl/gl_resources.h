#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "../types.h"
#include "gl_utils.h"
#include "gl_post.h"        // GL 唯一执行线程（map/unmap/upload/readback 投递）
#include "gl_bind_state.h"  // gl_bind_state_erase_handle（对象销毁时按句柄失效绑定镜像）
#include "../../message/print.hpp"
#include "glew_init.h"
#include <memory>
#include <vector>
#include <cstring>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    // OpenGL缓冲区实现
    class gl_buffer : public buffer {
    public:
        gl_buffer(size_t size, buffer_type type, buffer_usage usage, memory_property properties)
            : m_size(size), m_type(type), m_usage(usage), m_properties(properties), m_buffer_id(0), m_gl_target(0), m_mapped_data(nullptr) {
            
            // 根据缓冲区类型确定OpenGL目标
            switch (m_type) {
                case buffer_type::vertex: m_gl_target = GL_ARRAY_BUFFER; break;
                case buffer_type::index: m_gl_target = GL_ELEMENT_ARRAY_BUFFER; break;
                case buffer_type::uniform: m_gl_target = GL_UNIFORM_BUFFER; break;
                case buffer_type::storage: m_gl_target = GL_SHADER_STORAGE_BUFFER; break;
                case buffer_type::staging: m_gl_target = GL_COPY_WRITE_BUFFER; break;
                default: throw rhi_error("未知的缓冲区类型");
            }
            
            // GL 创建整段投递；句柄回填调用线程。g_gl_bind_state 是全局镜像（非 bs()），
            // 绑定在闭包内执行、结尾解绑，自洽。错误取走与发射同线程。
            gl_post([&] {
                glGenBuffers(1, &m_buffer_id);
            });
            if (m_buffer_id == 0) {
                throw rhi_error("创建OpenGL缓冲区失败");
            }

            gl_post([&] {
                // 分配缓冲区存储
                glBindBuffer(m_gl_target, m_buffer_id);
                glBufferData(m_gl_target, size, nullptr, get_gl_usage());
                glBindBuffer(m_gl_target, 0);
            });

            print(MES::_log, "<OpenGL_Buffer> 创建缓冲区: 大小=" + std::to_string(size) + 
                            ", ID=" + std::to_string(m_buffer_id));
        }

        ~gl_buffer() override {
            if (m_mapped_data) {
                unmap();
            }
            if (m_buffer_id != 0) {
                // 镜像按句柄失效：glDeleteBuffers 会解除该缓冲在所有绑定点的绑定，
                // 而句柄会被后续 glGenBuffers 复用；不清镜像会让复用同名的新缓冲在同一
                // 绑定点上被 gl_bind_cached 误判为"已绑定"而跳过 bind ⇒ 静默错值。
                // 注：池化缓冲归还池（延迟退役）时不走析构、句柄仍有效，无需清除；
                // 仅真正 glDelete 的路径（池超限物理回收 / 池销毁 / 非池化析构）到达此处。
                gl_post([&] {
                    gl_bind_state_erase_handle(m_buffer_id);
                    glDeleteBuffers(1, &m_buffer_id);
                });
                print(MES::_log, "<OpenGL_Buffer> 销毁缓冲区: ID=" + std::to_string(m_buffer_id));
            }
        }

        void* map() override {
            if (m_mapped_data) {
                return m_mapped_data;
            }

            // 溢出缓冲可能处于「存储已释放」状态：先确保 VRAM 已分配再映射
            if (!ensure_storage()) {
                throw rhi_error("缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法映射: " +
                                std::to_string(m_buffer_id));
            }

            // 确保缓冲区ID有效
            if (m_buffer_id == 0) {
                throw rhi_error("缓冲区未创建或已销毁");
            }

            // GL 映射投递执行线程；错误取走与发射同线程（闭包内），
            // m_mapped_data 指针回填调用线程后返回。
            void* mapped = nullptr;
            GLenum error = GL_NO_ERROR;
            gl_post([&] {
                glBindBuffer(m_gl_target, m_buffer_id);
                while (glGetError() != GL_NO_ERROR) {}
                mapped = glMapBuffer(m_gl_target, GL_READ_WRITE);
                error = glGetError();
                if (!mapped || error != GL_NO_ERROR) {
                    glBindBuffer(m_gl_target, 0);
                }
            });
            if (!mapped || error != GL_NO_ERROR) {
                m_mapped_data = nullptr;
                throw rhi_error("映射OpenGL缓冲区失败，错误码: " + std::to_string(error) +
                              "，缓冲区ID: " + std::to_string(m_buffer_id));
            }
            m_mapped_data = mapped;
            return m_mapped_data;
        }

        void unmap() override {
            if (!m_mapped_data) {
                return;
            }

            gl_post([&] {
                glBindBuffer(m_gl_target, m_buffer_id);
                glUnmapBuffer(m_gl_target);
                glBindBuffer(m_gl_target, 0);
            });
            m_mapped_data = nullptr;
        }

        size_t get_size() const override {
            return m_size;
        }

        buffer_type get_type() const override {
            return m_type;
        }

        // GPU→CPU 读回缓冲区数据
        bool readback_data(void* dst, size_t size, size_t offset = 0) override {
            if (!dst || size == 0 || offset + size > m_size) return false;
            // 溢出缓冲可能处于「存储已释放」状态：先确保 VRAM 已分配再读回
            if (!ensure_storage()) return false;
            // readback 归执行线程：映射、memcpy、解映射整段投递；dst 按引用捕获，
            // 结果写入调用方缓冲区。g_gl_bind_state 是全局镜像（非 bs()），闭包内自洽。
            bool ok = false;
            gl_post([&] {
                glBindBuffer(m_gl_target, m_buffer_id);
                void* mapped = glMapBufferRange(m_gl_target, static_cast<GLintptr>(offset),
                                                static_cast<GLsizeiptr>(size), GL_MAP_READ_BIT);
                if (!mapped) {
                    glBindBuffer(m_gl_target, 0);
                    return;
                }
                memcpy(dst, mapped, size);
                glUnmapBuffer(m_gl_target);
                glBindBuffer(m_gl_target, 0);
                ok = true;
            });
            return ok;
        }

        // 上传数据到缓冲区
        void upload_data(const void* data, size_t size, size_t offset = 0) {
            // 溢出缓冲可能处于「存储已释放」状态：先确保 VRAM 已分配再上传
            if (!ensure_storage()) {
                throw rhi_error("缓冲区显存分配失败（GL_OUT_OF_MEMORY），无法上传: " +
                                std::to_string(m_buffer_id));
            }
            if (offset + size > m_size) {
                throw rhi_error("缓冲区数据上传超出范围");
            }

            // upload 归执行线程；不解绑（保持绑定状态）的语义原样保留。
            gl_post([&] {
                glBindBuffer(m_gl_target, m_buffer_id);
                glBufferSubData(m_gl_target, offset, size, data);
                // 不解绑，保持绑定状态以便后续操作
            });
        }

        // 获取OpenGL缓冲区ID
        GLuint get_gl_buffer() const {
            return m_buffer_id;
        }

        // 获取OpenGL目标
        GLenum get_gl_target() const {
            return m_gl_target;
        }

        // ===== 显存溢出模式支持（缓冲池 VRAM 卸载） =====
        // 溢出缓冲：数据驻留调用方主机镜像，VRAM 仅在「使用期」
        // （upload→dispatch→download）分配；回池确认（retire_until）后释放 VRAM。

        // 标记/查询溢出模式：溢出缓冲在回池（GPU 确认完成后）时释放 VRAM
        void set_overflow(bool v) override { m_overflow = v; }
        bool is_overflow() const override { return m_overflow; }

        // 确保 VRAM 已分配：若存储已被 release_storage 释放则重新 glBufferData
        // 分配（大小 = m_size，即桶大小）；未释放时为空操作。
        // 返回 false 表示 GL_OUT_OF_MEMORY 分配失败（调用方须处理，不得继续使用）
        bool ensure_storage() override {
            if (!m_storage_released) return true;
            if (m_buffer_id == 0) return false;

            // 错误取走与发射同线程（闭包内）；err 回填调用线程判错。
            GLenum err = GL_NO_ERROR;
            gl_post([&] {
                glBindBuffer(m_gl_target, m_buffer_id);
                while (glGetError() != GL_NO_ERROR) {}  // 清空历史错误队列
                glBufferData(m_gl_target, static_cast<GLsizeiptr>(m_size), nullptr, get_gl_usage());
                err = glGetError();
                glBindBuffer(m_gl_target, 0);
            });
            if (err == GL_OUT_OF_MEMORY) {
                print(MES::_err, "<OpenGL_Buffer> 显存重新分配失败: GL_OUT_OF_MEMORY (ID={}, 大小={} 字节)",
                      m_buffer_id, m_size);
                return false;
            }
            m_storage_released = false;
            return true;
        }

        // 释放 VRAM 但保留 GL 句柄：以零尺寸重新分配归还显存，
        // 对象句柄保留，后续 ensure_storage 可重新分配（构造后立即释放的稳妥方案）
        void release_storage() override {
            if (m_storage_released || m_buffer_id == 0) return;
            gl_post([&] {
                glBindBuffer(m_gl_target, m_buffer_id);
                glBufferData(m_gl_target, 0, nullptr, get_gl_usage());
                glBindBuffer(m_gl_target, 0);
            });
            m_storage_released = true;
        }

        // 查询存储是否已释放（VRAM 未分配）
        bool is_storage_released() const override { return m_storage_released; }

    private:
        GLenum get_gl_usage() const {
            // 根据内存属性选择合适的用法
            if (static_cast<int>(m_properties) & static_cast<int>(memory_property::host_visible)) {
                if (static_cast<int>(m_properties) & static_cast<int>(memory_property::host_coherent)) {
                    return GL_DYNAMIC_DRAW;
                }
                return GL_STREAM_DRAW;
            }
            return GL_STATIC_DRAW;
        }

        size_t m_size;
        buffer_type m_type;
        buffer_usage m_usage;
        memory_property m_properties;
        GLuint m_buffer_id;
        GLenum m_gl_target;
        void* m_mapped_data;
        // 显存溢出模式标志：溢出缓冲回池时释放 VRAM（数据驻留调用方主机镜像）
        bool m_overflow = false;
        // 显存存储是否已释放（GL 句柄保留，VRAM 未分配，待 ensure_storage 重建）
        bool m_storage_released = false;
    };

    // OpenGL纹理实现
    class gl_texture : public texture {
    public:
        gl_texture(texture_type type, texture_format format, extents3d extents,
                   uint32_t mip_levels, uint32_t array_layers, texture_usage usage)
            : m_type(type), m_format(format), m_extents(extents),
              m_mip_levels(mip_levels), m_array_layers(array_layers), m_usage(usage), m_texture_id(0) {
            
            gl_post([&] {
                glGenTextures(1, &m_texture_id);
            });
            if (m_texture_id == 0) {
                throw rhi_error("创建OpenGL纹理失败");
            }

            m_gl_target = gl_utils::to_gl_target(type);

            // 隐式绑定路径（不经 gl_bind_cached）：本路径在当前活跃纹理单元上裸绑
            // 本对象、随后裸解绑为 0，实际 GL 状态已变而不经镜像登记 ⇒ 若镜像中该单元
            // 仍记着旧句柄，后继 gl_bind_cached 会对该绑定点误判命中而跳过 bind（着色器
            // 读到空绑定点且全程 success —— 静默错值）。故在闭包内读取活跃单元，
            // 并在"绑"端擦除该键（旧值必然过期）、在"解绑"端登记 0（与解绑后的实际状态
            // 一致）。两端都做是为了覆盖两端之间的抛异常点（to_gl_internal_format
            // 会抛）；只修正单条目而非 reset_gl_bind_state()：后者令 T15 镜像缓存
            // 全量失效，而本路径在 UI 建纹理热路径上（见 gl_bind_state.h 规则③）。

            // 隐含前提（"解绑"端登记 0 之所以安全的依据，须保持）：闭包内读到的 bind_unit 必须
            // == 本区间内真正被改的单元（本区间内无 glActiveTexture、无重入）。
            // 若将来在此区间插入 glActiveTexture 或再次触发隐式绑定路径，则"解绑"端的 0 会落到
            // 过期键上、而真正被改单元的旧非零句柄残留 ⇒ 那才产生新误跳（后继
            // gl_bind_cached 误判命中而跳过 bind）。

            // GL 唯一执行线程：绑定/参数/存储分配整段投递。g_gl_bind_state 是全局镜像
            // （非 bs()），活跃单元须在闭包内读取才能与实际被改的单元一致。
            gl_post([&] {
            const uint32_t bind_unit = gl_current_texture_unit();
            const uint64_t bind_index = (uint64_t(m_gl_target) << 32) | bind_unit;

            // 绑定并分配纹理存储
            glBindTexture(m_gl_target, m_texture_id);
            gl_bind_state_erase_key(gl_bind_kind_texture, bind_index);

            // 设置纹理参数
            // 整数格式（r32_uint / r32g32_uint）必须强制 GL_NEAREST：GL 规范规定整数
            // 颜色缓冲区的线性过滤行为未定义，采样到的是垃圾值（GL 3.3 核心规范
            // 3.8.13 纹理放大/缩小：若内部格式为整数类型，仅 GL_NEAREST 合法）。
            // 故这里按格式分流，其余格式保持既有 GL_LINEAR 不变。WRAP 模式不受整数
            // 格式限制（规范只约束过滤），故仍保持 GL_REPEAT。
            const GLint default_filter = gl_utils::is_integer_format(format) ? GL_NEAREST : GL_LINEAR;
            glTexParameteri(m_gl_target, GL_TEXTURE_MIN_FILTER, default_filter);
            glTexParameteri(m_gl_target, GL_TEXTURE_MAG_FILTER, default_filter);
            glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_T, GL_REPEAT);
            glTexParameteri(m_gl_target, GL_TEXTURE_WRAP_R, GL_REPEAT);

            // 分配纹理存储
            GLenum internal_format = gl_utils::to_gl_internal_format(format);
            if (type == texture_type::texture_2d) {
                glTexImage2D(m_gl_target, 0, internal_format, extents.width, extents.height,
                            0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr);
            } else if (type == texture_type::texture_3d) {
                glTexImage3D(m_gl_target, 0, internal_format, extents.width, extents.height, extents.depth,
                            0, gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr);
            }

            glBindTexture(m_gl_target, 0);
            gl_bind_state_set(gl_bind_kind_texture, bind_index, 0);
            });

            print(MES::_log, "<OpenGL_Texture> 创建纹理: ID=" + std::to_string(m_texture_id) +
                            ", 大小=" + std::to_string(extents.width) + "x" + 
                            std::to_string(extents.height) + "x" + std::to_string(extents.depth));
        }

        ~gl_texture() override {
            if (m_texture_id != 0) {
                // 同 ~gl_buffer：glDeleteTextures 解除该纹理在所有纹理单元的绑定，
                // 句柄（名字空间独立于 buffer/sampler）可能被后续 glGenTextures 复用，
                // 故按句柄清除镜像全部条目，避免复用同名后误跳 bind。
                gl_post([&] {
                    gl_bind_state_erase_handle(m_texture_id);
                    glDeleteTextures(1, &m_texture_id);
                });
                print(MES::_log, "<OpenGL_Texture> 销毁纹理: ID=" + std::to_string(m_texture_id));
            }
        }

        texture_type get_type() const override {
            return m_type;
        }

        texture_format get_format() const override {
            return m_format;
        }

        extents3d get_extents() const override {
            return m_extents;
        }

        uint32_t get_mip_levels() const override {
            return m_mip_levels;
        }

        uint32_t get_array_layers() const override {
            return m_array_layers;
        }

        // 上传纹理数据
        void upload_data(const void* data, uint32_t mip_level = 0) override {
            // 同构造函数：本路径不经 gl_bind_cached，故须在两端修正镜像中
            // (texture, target, 当前活跃单元) 这一条目（绑端擦除 / 解绑端登记 0），
            // 否则活跃单元上的旧镜像条目会让后继 gl_bind_cached 误判命中而跳过 bind。
            // 本路径是活路径：调用点见 src/UI/rhi/glyph_atlas.cpp 与
            // src/UI/rhi/rhi_ui_renderer.cpp 的纹理创建后上传。

            // 隐含前提同构造函数（须保持）：本区间内无 glActiveTexture、无重入。
            // GL 唯一执行线程：上传整段投递；活跃单元在闭包内读取才与实际一致。
            gl_post([&] {
            const uint32_t bind_unit = gl_current_texture_unit();
            const uint64_t bind_index = (uint64_t(m_gl_target) << 32) | bind_unit;

            glBindTexture(m_gl_target, m_texture_id);
            gl_bind_state_erase_key(gl_bind_kind_texture, bind_index);

            if (m_type == texture_type::texture_2d) {
                glTexSubImage2D(m_gl_target, mip_level, 0, 0, m_extents.width, m_extents.height,
                               gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format), data);
            } else if (m_type == texture_type::texture_3d) {
                glTexSubImage3D(m_gl_target, mip_level, 0, 0, 0, m_extents.width, m_extents.height, m_extents.depth,
                               gl_utils::to_gl_format(m_format), gl_utils::to_gl_type(m_format), data);
            }

            glBindTexture(m_gl_target, 0);
            gl_bind_state_set(gl_bind_kind_texture, bind_index, 0);
            });
        }

        // GPU→CPU 纹理像素读回
        bool readback_pixels(
            void* dst, texture_format fmt,
            uint32_t x, uint32_t y,
            uint32_t w, uint32_t h,
            uint32_t mip_level = 0
        ) override {
            if (!dst) return false;
            // readback 归执行线程：绑定、读回、解绑整段投递；dst 按引用捕获。
            gl_post([&] {
                glBindTexture(m_gl_target, m_texture_id);
                GLenum gl_format = gl_utils::to_gl_format(fmt);
                GLenum gl_type = gl_utils::to_gl_type(fmt);
                // 使用兼容性更好的 glGetTexImage（通过绑定纹理操作）
                glGetTexImage(m_gl_target, static_cast<GLint>(mip_level),
                             gl_format, gl_type, dst);
                glBindTexture(m_gl_target, 0);
            });
            return true;
        }

        // 获取原生句柄（返回 OpenGL 纹理 ID）
        void* get_native_handle() const override {
            return reinterpret_cast<void*>(static_cast<uintptr_t>(m_texture_id));
        }

        // 生成Mipmap
        void generate_mipmaps() {
            gl_post([&] {
                glBindTexture(m_gl_target, m_texture_id);
                glGenerateMipmap(m_gl_target);
                glBindTexture(m_gl_target, 0);
            });
        }

        // 绑定到纹理单元（活路径：由 gl_command_buffer::bind_texture 等持有
        // gl_bind_cached 登记的上下文调用；该层已归执行线程，此处不重复投递）
        void bind(uint32_t unit) const {
            glActiveTexture(GL_TEXTURE0 + unit);
            glBindTexture(m_gl_target, m_texture_id);
        }

        // 解绑
        //  预防性登记（非缺陷修复）：本方法当前全仓零生产调用者 —— 此处的镜像
        // 登记是为满足 gl_bind_state.h 的不变式"所有经由本后端发出的绑定都登记到镜像"
        // （规则③），而不是修复一个已发生的事故；不得据此宣称曾发生错值。
        // bind() 的活调用点（符号式：gl_command_buffer::bind_texture 内的
        // texture->bind(unit) 与 sampler->bind(unit)、gl_descriptor_set::bind_texture
        // 内的 texture->bind(m_next_texture_unit) 与 sampler->bind(...)）均为
        // "先 gl_bind_cached 登记、后 bind"的既有顺序，结构上已然安全，故未改动 bind()。
        void unbind(uint32_t unit) const {
            gl_post([&] {
                glActiveTexture(GL_TEXTURE0 + unit);
                glBindTexture(m_gl_target, 0);
                gl_bind_state_set(gl_bind_kind_texture, (uint64_t(m_gl_target) << 32) | unit, 0);
            });
        }

        // 获取OpenGL纹理ID
        GLuint get_gl_texture() const {
            return m_texture_id;
        }

        // 获取OpenGL目标
        GLenum get_gl_target() const {
            return m_gl_target;
        }

    private:
        texture_type m_type;
        texture_format m_format;
        extents3d m_extents;
        uint32_t m_mip_levels;
        uint32_t m_array_layers;
        texture_usage m_usage;
        GLuint m_texture_id;
        GLenum m_gl_target;
    };

    // OpenGL帧缓冲区实现
    class gl_framebuffer : public framebuffer {
    public:
        gl_framebuffer([[maybe_unused]] render_pass* render_pass, extents2d extents,
                       const framebuffer_create_info& create_info = framebuffer_create_info())
            : m_extents(extents), m_fbo_id(0) {
            
            gl_post([&] { glGenFramebuffers(1, &m_fbo_id); });
            if (m_fbo_id == 0) {
                throw rhi_error("创建OpenGL帧缓冲区失败");
            }

            // T4 反哺：按抽象附件描述挂载颜色/深度模板附件（整段在 GL 执行线程）
            if (!create_info.color_attachments.empty() ||
                create_info.depth_stencil_attachment.tex != nullptr) {
                gl_post([&] {
                    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo_id);
                    for (size_t i = 0; i < create_info.color_attachments.size(); ++i) {
                        const auto& att = create_info.color_attachments[i];
                        auto* tex = dynamic_cast<gl_texture*>(att.tex);
                        if (tex) {
                            glFramebufferTexture2D(GL_FRAMEBUFFER,
                                                   GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i),
                                                   tex->get_gl_target(), tex->get_gl_texture(),
                                                   static_cast<GLint>(att.mip_level));
                        }
                    }
                    if (auto* ds_tex = dynamic_cast<gl_texture*>(create_info.depth_stencil_attachment.tex)) {
                        GLenum attach = (ds_tex->get_format() == texture_format::d32_float ||
                                         ds_tex->get_format() == texture_format::d16_unorm)
                                            ? GL_DEPTH_ATTACHMENT
                                            : GL_DEPTH_STENCIL_ATTACHMENT;
                        glFramebufferTexture2D(GL_FRAMEBUFFER, attach,
                                               ds_tex->get_gl_target(), ds_tex->get_gl_texture(),
                                               static_cast<GLint>(create_info.depth_stencil_attachment.mip_level));
                    }
                    glBindFramebuffer(GL_FRAMEBUFFER, 0);
                });
            }

            print(MES::_log, "<OpenGL_Framebuffer> 创建帧缓冲区: ID=" + std::to_string(m_fbo_id) +
                            ", 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height));
        }

        ~gl_framebuffer() override {
            if (m_fbo_id != 0) {
                gl_post([&] { glDeleteFramebuffers(1, &m_fbo_id); });
                print(MES::_log, "<OpenGL_Framebuffer> 销毁帧缓冲区: ID=" + std::to_string(m_fbo_id));
            }
        }

        extents2d get_extents() const override {
            return m_extents;
        }

        void bind() const {
            gl_post([&] { glBindFramebuffer(GL_FRAMEBUFFER, m_fbo_id); });
        }

        static void unbind() {
            gl_post([] { glBindFramebuffer(GL_FRAMEBUFFER, 0); });
        }

        void attach_texture(GLenum attachment, gl_texture* texture, uint32_t level = 0) {
            // 整段投递（含 bind/unbind），绑定自洽。
            gl_post([&] {
                glBindFramebuffer(GL_FRAMEBUFFER, m_fbo_id);
                glFramebufferTexture2D(GL_FRAMEBUFFER, attachment,
                                       texture->get_gl_target(), texture->get_gl_texture(), level);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
            });
        }

        GLuint get_fbo() const {
            return m_fbo_id;
        }

    private:
        extents2d m_extents;
        GLuint m_fbo_id;
    };

    // OpenGL采样器实现
    class gl_sampler : public sampler {
    public:
        gl_sampler(filter_mode mag_filter, filter_mode min_filter,
                   address_mode address_u, address_mode address_v, address_mode address_w,
                   compare_op compare_op)
            : m_mag_filter(mag_filter), m_min_filter(min_filter),
              m_address_u(address_u), m_address_v(address_v), m_address_w(address_w),
              m_compare_op(compare_op), m_sampler_id(0) {
            
            gl_post([&] {
                glGenSamplers(1, &m_sampler_id);
            });
            if (m_sampler_id == 0) {
                throw rhi_error("创建OpenGL采样器失败");
            }

            gl_post([&] {
                // 设置采样器参数
                glSamplerParameteri(m_sampler_id, GL_TEXTURE_MAG_FILTER, gl_utils::to_gl_filter(mag_filter));
                glSamplerParameteri(m_sampler_id, GL_TEXTURE_MIN_FILTER, gl_utils::to_gl_filter(min_filter));
                glSamplerParameteri(m_sampler_id, GL_TEXTURE_WRAP_S, gl_utils::to_gl_wrap(address_u));
                glSamplerParameteri(m_sampler_id, GL_TEXTURE_WRAP_T, gl_utils::to_gl_wrap(address_v));
                glSamplerParameteri(m_sampler_id, GL_TEXTURE_WRAP_R, gl_utils::to_gl_wrap(address_w));

                // 如果是比较采样
                if (compare_op != compare_op::never) {
                    glSamplerParameteri(m_sampler_id, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
                    glSamplerParameteri(m_sampler_id, GL_TEXTURE_COMPARE_FUNC, gl_utils::to_gl_compare_op(compare_op));
                }
            });

            print(MES::_log, "<OpenGL_Sampler> 创建采样器: ID=" + std::to_string(m_sampler_id));
        }

        ~gl_sampler() override {
            if (m_sampler_id != 0) {
                // 同 ~gl_buffer：glDeleteSamplers 解除该采样器在所有采样器单元的绑定，
                // 句柄可能被后续 glGenSamplers 复用，故按句柄清除镜像条目。
                gl_post([&] {
                    gl_bind_state_erase_handle(m_sampler_id);
                    glDeleteSamplers(1, &m_sampler_id);
                });
                print(MES::_log, "<OpenGL_Sampler> 销毁采样器: ID=" + std::to_string(m_sampler_id));
            }
        }

        // 绑定到纹理单元
        void bind(uint32_t unit) const {
            gl_post([&] {
                glBindSampler(unit, m_sampler_id);
            });
        }

        // 解绑
        //  预防性登记（非缺陷修复）：本方法当前全仓零生产调用者，理由同
        // gl_texture::unbind —— 只为满足"所有经由本后端发出的绑定都登记到镜像"。
        void unbind(uint32_t unit) const {
            gl_post([&] {
                glBindSampler(unit, 0);
                gl_bind_state_set(gl_bind_kind_sampler, unit, 0);
            });
        }

        // 获取OpenGL采样器ID
        GLuint get_gl_sampler() const {
            return m_sampler_id;
        }

    private:
        filter_mode m_mag_filter;
        filter_mode m_min_filter;
        address_mode m_address_u;
        address_mode m_address_v;
        address_mode m_address_w;
        compare_op m_compare_op;
        GLuint m_sampler_id;
    };

} // namespace opengl
} // namespace rhi
