#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "../types.h"
#include "../../debug/env.hpp"  // T3：统一 env 解析 dswy::debug::env_on
#include "gl_resources.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_utils.h"
#include "../../message/print.hpp"
#include "glew_init.h"
#include "gl_submit_executor.h"
#include <memory>
#include <vector>
#include <functional>
#include <cstdlib>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// 本地兼容读取（别名区）：历史无前缀旧键 RHI_GL_*
namespace rhi {
namespace compat {
inline bool gl_dispatch_debug_log_env() {
    return dswy::debug::env_on_compat(DSWY_RHI_GL_DISPATCH_DEBUG_LOG, RHI_GL_DISPATCH_DEBUG_LOG);
}
inline bool gl_dispatch_full_error_check_env() {
    return dswy::debug::env_on_compat(DSWY_RHI_GL_FULL_ERROR_CHECK, RHI_GL_FULL_ERROR_CHECK);
}
inline bool gl_uav_barrier_all_bits_env() {
    return dswy::debug::env_on_compat(DSWY_RHI_GL_LEGACY_ALL_BARRIERS, RHI_GL_LEGACY_ALL_BARRIERS);
}
} // namespace compat
} // namespace rhi

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    // ===== 运行时诊断/回退开关（V1/V2/V3，GL 后端内部） =====
    // 默认 = 优化路径：热路径零日志 / 批尾一次错误探测 / 窄化屏障。
    // 回退方式：设置对应环境变量=1（进程启动时读取），或运行时直接赋 true（诊断/A/B 反证用）。
    // 与 compute_shader_dispatcher::enable_debug_log（实例开关）配合：两者默认皆关。
    // 环境变量不带 MYLIB 前缀（RHI_* 旁路），全集登记见
    // docs/开发手册/rhi/debug/README.md 统一映射表。
    // V1：逐 dispatch 日志（创建/开始/结束/销毁命令缓冲区 + glDispatchCompute 日志）
    inline bool gl_dispatch_debug_log = ::rhi::compat::gl_dispatch_debug_log_env();
    // V2：逐 dispatch 前后全量 glGetError（诊断）；关 = 绑定段末/批尾统一一次探测
    inline bool gl_dispatch_full_error_check = ::rhi::compat::gl_dispatch_full_error_check_env();
    // V3：uav_barrier 回退 GL_ALL_BARRIER_BITS 旧行为（含关闭同段去重的掩码覆盖判定）
    inline bool gl_uav_barrier_all_bits = ::rhi::compat::gl_uav_barrier_all_bits_env();

    // OpenGL命令缓冲区实现
    class gl_command_buffer : public command_buffer {
    public:
        gl_command_buffer() : m_is_recording(false), m_current_pipeline(nullptr), m_current_shader(nullptr) {
            if (gl_dispatch_debug_log) {
                print(MES::_log, "<OpenGL_Command_Buffer> 创建命令缓冲区");
            }
        }

        ~gl_command_buffer() override {
            // 【P1 收口】超时/失败保留、未被成功 wait 消费的 sync（如 shutdown 兜底
            // 等待再次超时后本对象被销毁）——析构时删除，防句柄泄漏。glDeleteSync 对
            // 未完成的 fence 是标记删除，驱动待其信号完成后回收，不会打断 GPU 执行。
            if (m_pending_sync_) {
                // T2-A：先从执行器注册表撤销，确保探测回调不再访问本对象，
                // 再删 GLsync（回调内持有 this 指针）。
                gl_submit_executor::instance().unregister_fence(m_fence_token_);
                m_fence_token_ = 0;
                glDeleteSync(m_pending_sync_);
                m_pending_sync_ = nullptr;
            }
            if (gl_dispatch_debug_log) {
                print(MES::_log, "<OpenGL_Command_Buffer> 销毁命令缓冲区");
            }
        }

        void begin() override {
            if (m_is_recording) {
                throw rhi_error("命令缓冲区已经在记录中");
            }
            // 段首排空滞留错误：GL 错误队列是全局状态，管线初始化、着色器编译、
            // 纹理上传等本段之前的操作若遗留错误，会滞留到本段 end() 的统一探测点，
            // 被误归属为本段 dispatch 产生的错误，进而经 take_last_error 传到上层
            // 触发 CPU 回退。段首先排空一次，保证 end() 只报本段新产生的错误。
            while (glGetError() != GL_NO_ERROR) {}
            m_is_recording = true;
            m_commands.clear();
            if (gl_dispatch_debug_log) {
                print(MES::_log, "<OpenGL_Command_Buffer> 开始记录命令");
            }
        }

        void end() override {
            if (!m_is_recording) {
                throw rhi_error("命令缓冲区未在记录中");
            }
            m_is_recording = false;
            // T5 修复轮 P0：命令段结束归还 GL 帧级状态，防止跨段/跨视图泄漏。
            // set_scissor 会启用 GL_SCISSOR_TEST；段末不关闭时下一帧清屏与 3D 视图的
            // glClear(GL_DEPTH_BUFFER_BIT) 会被残留小矩形裁剪。UI 管线绑定会把
            // GL_DEPTH_WRITEMASK 置 GL_FALSE，不还原则深度清屏失效、3D 几何被旧深度拒绝。
            glDisable(GL_SCISSOR_TEST);
            glDepthMask(GL_TRUE);
            glDisable(GL_DEPTH_TEST);
            if (gl_dispatch_debug_log) {
                print(MES::_log, "<OpenGL_Command_Buffer> 结束记录命令");
            }
            // V2：绑定段末/批尾统一一次 GL 错误探测（默认路径）。
            // GL 错误滞留至下次 glGetError：本段内绑定/派发/屏障产生的错误在此一次性
            // 捕获并转译写入线程局部状态，经 take_last_error() 传递到上层。
            // gl_dispatch_full_error_check=true（诊断）时 dispatch 内已前后全查，此处不再重复。
            // 多错误时排空整个队列逐条转译（旧逐 dispatch 双查每段仅消费 2 个，防余错滞留误归属）。
            if (!gl_dispatch_full_error_check) {
                GLint max_groups[3] = {0, 0, 0};
                bool max_groups_queried = false;
                GLenum err;
                while ((err = glGetError()) != GL_NO_ERROR) {
                    if (!max_groups_queried) {
                        // 仅错误路径查询各维最大工作组数（辅助定位 0x0501 组数越界），只查一次
                        glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 0, &max_groups[0]);
                        glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 1, &max_groups[1]);
                        glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 2, &max_groups[2]);
                        max_groups_queried = true;
                    }
                    gl_record_error_text("命令段(绑定+派发)结束时检测到 GL 错误: " + gl_error_string(err) +
                                         "；各维工作组数上限: x=" + std::to_string(max_groups[0]) +
                                         " y=" + std::to_string(max_groups[1]) +
                                         " z=" + std::to_string(max_groups[2]));
                    print(MES::_war, "<GL_CmdBuf> 段末 GL error: 0x{:04X}", err);
                }
            }
        }

        void resource_barrier() override {
            issue_memory_barrier(GL_ALL_BARRIER_BITS);
        }

        void uav_barrier(buffer& /*buf*/) override {
            // V3：窄化屏障——计算热路径的可见性需求仅为 SSBO 写→SSBO/存储图像读。
            // 触发面论证：现有算子链的后续访问均为 SSBO（AI 训练）或存储图像（CV），
            // 不存在「纹理采样/拷贝读 SSBO 写入」的链路；若未来引入此类链路需扩
            // GL_TEXTURE_FETCH / GL_BUFFER_UPDATE 位（A/B 反证门可覆盖回归）。
            // gl_uav_barrier_all_bits=true 回退 GL_ALL_BARRIER_BITS 旧行为（反证/A/B）。
            const GLbitfield bits = gl_uav_barrier_all_bits
                ? GL_ALL_BARRIER_BITS
                : (GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
            issue_memory_barrier(bits);
        }

        // V3：统一屏障发射 + 同段去重合并。
        // 正确性：glMemoryBarrier 保证「此前全部着色器写」对其后访问可见；若自上次发射屏障
        // 以来无新的着色器写命令，且上次屏障掩码已覆盖本次所需位，则本次调用完全冗余，
        // 可安全跳过——该判定实现「同一 dispatch 内多 buffer 的 uav_barrier 合并为一次
        // glMemoryBarrier」与「resource_barrier 与批内屏障去重」。
        // 掩码覆盖关系：ALL ⊇ 任意位（ALL 后的窄屏障可跳）；窄 ⊉ ALL（窄后的 resource_barrier 不跳）。
        void issue_memory_barrier(GLbitfield bits) {
            if (gl_uav_barrier_all_bits) {
                // 回退开关：完全旧行为——每次调用都发射（uav_barrier=ALL 掩码在调用处取，
                // 不做同段去重跳过），供反证门 A/B 对照
                glMemoryBarrier(bits);
                m_last_barrier_mask_ = bits;
                m_write_since_barrier_ = false;
                return;
            }
            if (!m_write_since_barrier_ && (m_last_barrier_mask_ & bits) == bits) {
                return; // 无新写且既有屏障已覆盖所需掩码 → 冗余，去重跳过
            }
            glMemoryBarrier(bits);
            m_last_barrier_mask_ = bits;
            m_write_since_barrier_ = false;
        }

        void transition_resource(
            [[maybe_unused]] texture& tex,
            [[maybe_unused]] resource_state old_state,
            [[maybe_unused]] resource_state new_state
        ) override {
            GLbitfield barriers = 0;
            
            switch (new_state) {
                case resource_state::shader_resource:
                    barriers |= GL_TEXTURE_FETCH_BARRIER_BIT;
                    break;
                case resource_state::unordered_access:
                    barriers |= GL_SHADER_IMAGE_ACCESS_BARRIER_BIT;
                    break;
                case resource_state::render_target:
                    barriers |= GL_FRAMEBUFFER_BARRIER_BIT;
                    break;
                case resource_state::depth_write:
                case resource_state::depth_read:
                    barriers |= GL_FRAMEBUFFER_BARRIER_BIT;
                    break;
                case resource_state::copy_source:
                case resource_state::copy_destination:
                    barriers |= GL_TEXTURE_UPDATE_BARRIER_BIT;
                    break;
                default:
                    barriers = GL_ALL_BARRIER_BITS;
                    break;
            }
            
            glMemoryBarrier(barriers);
        }

        void transition_resource(
            [[maybe_unused]] buffer& buf,
            [[maybe_unused]] resource_state old_state,
            [[maybe_unused]] resource_state new_state
        ) override {
            GLbitfield barriers = 0;
            
            switch (new_state) {
                case resource_state::vertex_and_constant_buffer:
                    barriers |= GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT;
                    break;
                case resource_state::index_buffer:
                    barriers |= GL_ELEMENT_ARRAY_BARRIER_BIT;
                    break;
                case resource_state::uniform_buffer:
                    barriers |= GL_UNIFORM_BARRIER_BIT;
                    break;
                case resource_state::shader_resource:
                case resource_state::unordered_access:
                    barriers |= GL_SHADER_STORAGE_BARRIER_BIT;
                    break;
                case resource_state::copy_source:
                case resource_state::copy_destination:
                    barriers |= GL_BUFFER_UPDATE_BARRIER_BIT;
                    break;
                default:
                    barriers = GL_ALL_BARRIER_BITS;
                    break;
            }
            
            glMemoryBarrier(barriers);
        }

        void draw(uint32_t vertex_count, uint32_t instance_count = 1) override {
            if (!m_current_pipeline) {
                throw rhi_error("未绑定图形管线");
            }

            const primitive_topology topology = m_primitive_topology
                ? *m_primitive_topology
                : m_current_pipeline->get_create_info().input_assembly.topology;
            GLenum primitive = gl_utils::to_gl_primitive(topology);
            glDrawArraysInstanced(primitive, 0, vertex_count, instance_count);
            m_write_since_barrier_ = true; // V3：绘制写标记
        }

        void draw_indexed(uint32_t index_count, uint32_t instance_count = 1,
                         uint32_t first_index = 0, int32_t vertex_offset = 0,
                         uint32_t first_instance = 0) override {
            if (!m_current_pipeline) {
                throw rhi_error("未绑定图形管线");
            }

            const primitive_topology topology = m_primitive_topology
                ? *m_primitive_topology
                : m_current_pipeline->get_create_info().input_assembly.topology;
            GLenum primitive = gl_utils::to_gl_primitive(topology);
            size_t offset = first_index * sizeof(uint32_t);
            glDrawElementsInstancedBaseVertexBaseInstance(primitive, index_count, GL_UNSIGNED_INT,
                                                         reinterpret_cast<void*>(offset),
                                                         instance_count, vertex_offset, first_instance);
            m_write_since_barrier_ = true; // V3：绘制写标记
        }

        void dispatch(uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) override {
            // V1：逐 dispatch 日志（默认关；gl_dispatch_debug_log=true 恢复，字符串拼接随门控内联）
            if (gl_dispatch_debug_log) {
                print(MES::_log, "<GL_CmdBuf> glDispatchCompute({},{},{})", group_count_x, group_count_y, group_count_z);
            }
            // V2：默认路径不做逐 dispatch glGetError——错误由 end() 的段末统一探测一次
            // （GL 错误滞留至下次 glGetError，捕获不丢失，转译链路 take_last_error 不变）；
            // gl_dispatch_full_error_check=true（诊断）保留逐 dispatch 前后全查，dims_text 仅错误分支构造。
            if (gl_dispatch_full_error_check) {
                // dispatch 前检查 GL 状态——GL 错误会滞留到下一次 glGetError，
                // 此处消费掉绑定阶段等产生的遗留错误并转译记录（保留原有打印）
                GLenum err = glGetError();
                if (err != GL_NO_ERROR) {
                    const std::string dims_text = "(" + std::to_string(group_count_x) + "," +
                                                  std::to_string(group_count_y) + "," +
                                                  std::to_string(group_count_z) + ")";
                    gl_record_error_text("glDispatchCompute" + dims_text + " 前检测到遗留 GL 错误: " + gl_error_string(err));
                    print(MES::_war, "<GL_CmdBuf> dispatch前 GL error: 0x{:04X}", err);
                }
                glDispatchCompute(group_count_x, group_count_y, group_count_z);
                m_write_since_barrier_ = true;
                err = glGetError();
                if (err != GL_NO_ERROR) {
                    const std::string dims_text = "(" + std::to_string(group_count_x) + "," +
                                                  std::to_string(group_count_y) + "," +
                                                  std::to_string(group_count_z) + ")";
                    // 仅错误路径查询各维最大工作组数，辅助定位 0x0501（组数越界）类错误
                    GLint max_groups[3] = {0, 0, 0};
                    glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 0, &max_groups[0]);
                    glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 1, &max_groups[1]);
                    glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 2, &max_groups[2]);
                    // 错误码 + 组数 + 各维上限写入线程局部错误状态，
                    // 经 take_last_error 传递到 compute_shader_dispatcher 的 result.error_message
                    gl_record_error_text("glDispatchCompute" + dims_text + " 失败: " + gl_error_string(err) +
                                         "；各维工作组数上限: x=" + std::to_string(max_groups[0]) +
                                         " y=" + std::to_string(max_groups[1]) +
                                         " z=" + std::to_string(max_groups[2]));
                    print(MES::_err, "<GL_CmdBuf> dispatch后 GL error: 0x{:04X}", err);
                }
            } else {
                glDispatchCompute(group_count_x, group_count_y, group_count_z);
                m_write_since_barrier_ = true; // V3：记脏——后续首个 uav_barrier 必发
            }
        }

        void copy_buffer(const buffer& src, const buffer& dst, size_t size) override {
            auto* gl_src = dynamic_cast<const gl_buffer*>(&src);
            auto* gl_dst = dynamic_cast<const gl_buffer*>(&dst);

            if (!gl_src || !gl_dst) {
                throw rhi_error("无效的缓冲区对象");
            }

            glBindBuffer(GL_COPY_READ_BUFFER, gl_src->get_gl_buffer());
            glBindBuffer(GL_COPY_WRITE_BUFFER, gl_dst->get_gl_buffer());
            glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, size);
            glBindBuffer(GL_COPY_READ_BUFFER, 0);
            glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
            m_write_since_barrier_ = true; // V3：拷贝写标记
        }

        void copy_buffer_to_texture(const buffer& src, texture& dst) override {
            auto* gl_src = dynamic_cast<const gl_buffer*>(&src);
            auto* gl_dst = dynamic_cast<gl_texture*>(&dst);

            if (!gl_src || !gl_dst) {
                throw rhi_error("无效的缓冲区或纹理对象");
            }

            // 这里需要使用PBO（像素缓冲区对象）来上传纹理数据
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, gl_src->get_gl_buffer());
            glBindTexture(gl_dst->get_gl_target(), gl_dst->get_gl_texture());

            extents3d extents = gl_dst->get_extents();
            texture_format format = gl_dst->get_format();

            if (gl_dst->get_type() == texture_type::texture_2d) {
                glTexImage2D(gl_dst->get_gl_target(), 0, gl_utils::to_gl_internal_format(format),
                            extents.width, extents.height, 0,
                            gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr);
            } else if (gl_dst->get_type() == texture_type::texture_3d) {
                glTexImage3D(gl_dst->get_gl_target(), 0, gl_utils::to_gl_internal_format(format),
                            extents.width, extents.height, extents.depth, 0,
                            gl_utils::to_gl_format(format), gl_utils::to_gl_type(format), nullptr);
            }

            glBindTexture(gl_dst->get_gl_target(), 0);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            m_write_since_barrier_ = true; // V3：纹理上传写标记
        }

        void clear_color(texture& texture, const clear_value& value) override {
            auto* gl_tex = dynamic_cast<gl_texture*>(&texture);
            if (!gl_tex) {
                throw rhi_error("无效的纹理对象");
            }

            // 对于OpenGL，我们通常使用glClearBuffer来清除帧缓冲区
            // 这里我们使用纹理清除
            float color[4] = {value.value.color[0], value.value.color[1], 
                             value.value.color[2], value.value.color[3]};
            
            // 绑定纹理到帧缓冲区并清除
            GLuint fbo;
            glGenFramebuffers(1, &fbo);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, 
                                   gl_tex->get_gl_target(), gl_tex->get_gl_texture(), 0);
            glClearBufferfv(GL_COLOR, 0, color);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(1, &fbo);
            m_write_since_barrier_ = true; // V3：清除写标记
        }

        void clear_depth_stencil(texture& texture, float depth, uint32_t stencil) override {
            auto* gl_tex = dynamic_cast<gl_texture*>(&texture);
            if (!gl_tex) {
                throw rhi_error("无效的纹理对象");
            }

            GLuint fbo;
            glGenFramebuffers(1, &fbo);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                                   gl_tex->get_gl_target(), gl_tex->get_gl_texture(), 0);
            glClearBufferfi(GL_DEPTH_STENCIL, 0, depth, static_cast<GLint>(stencil));
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteFramebuffers(1, &fbo);
            m_write_since_barrier_ = true; // V3：清除写标记
        }

        void begin_render_pass([[maybe_unused]] const render_pass& render_pass,
                               const framebuffer& framebuffer) override {
            // T4 反哺：绑定附件化帧缓冲区（GL_FRAMEBUFFER）
            if (auto* gl_fb = dynamic_cast<const gl_framebuffer*>(&framebuffer)) {
                m_bound_fbo = gl_fb->get_fbo();
                glBindFramebuffer(GL_FRAMEBUFFER, m_bound_fbo);
            }
            print(MES::_log, "<OpenGL_Command_Buffer> 开始渲染通道");
        }

        void end_render_pass() override {
            if (m_bound_fbo != 0) {
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                m_bound_fbo = 0;
            }
            print(MES::_log, "<OpenGL_Command_Buffer> 结束渲染通道");
        }

        // 扩展功能：绑定图形管线
        void bind_graphics_pipeline(gl_graphics_pipeline* pipeline) {
            m_current_pipeline = pipeline;
            if (pipeline) {
                pipeline->bind();
            }
        }

        // 扩展功能：绑定着色器
        void bind_shader(gl_shader* shader) {
            m_current_shader = shader;
            if (shader) {
                shader->use();
            }
        }

        // 扩展功能：绑定顶点缓冲区
        void bind_vertex_buffer([[maybe_unused]] uint32_t binding, gl_buffer* buffer, [[maybe_unused]] size_t offset = 0) {
            if (m_current_pipeline) {
                glBindVertexArray(m_current_pipeline->get_vao());
                glBindBuffer(GL_ARRAY_BUFFER, buffer->get_gl_buffer());
                // VAO已经配置好了属性，这里只需要绑定缓冲区
            }
        }

        // 扩展功能：绑定索引缓冲区
        void bind_index_buffer(gl_buffer* buffer) {
            if (m_current_pipeline) {
                glBindVertexArray(m_current_pipeline->get_vao());
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer->get_gl_buffer());
            }
        }

        // 扩展功能：设置视口
        void set_viewport(const viewport& vp) {
            glViewport(static_cast<GLint>(vp.x), static_cast<GLint>(vp.y),
                      static_cast<GLsizei>(vp.width), static_cast<GLsizei>(vp.height));
            glDepthRangef(vp.min_depth, vp.max_depth);
        }

        // 扩展功能：设置视口（简化版本）
        void set_viewport(float x, float y, float width, float height) {
            glViewport(static_cast<GLint>(x), static_cast<GLint>(y),
                      static_cast<GLsizei>(width), static_cast<GLsizei>(height));
        }

        // 扩展功能：设置裁剪矩形
        void set_scissor(const scissor& sc) {
            glScissor(sc.x, sc.y, sc.width, sc.height);
        }

        // 扩展功能：设置裁剪矩形（简化版本）
        void set_scissor(int x, int y, int width, int height) {
            glScissor(x, y, width, height);
        }

        // 扩展功能：清除颜色缓冲区（简化版本）
        void clear_color(float r, float g, float b, float a) {
            glClearColor(r, g, b, a);
            glClear(GL_COLOR_BUFFER_BIT);
        }

        // 扩展功能：绑定图形管线（使用shared_ptr）
        void bind_pipeline(std::shared_ptr<graphics_pipeline> pipeline) {
            auto* gl_pipeline = dynamic_cast<gl_graphics_pipeline*>(pipeline.get());
            if (gl_pipeline) {
                bind_graphics_pipeline(gl_pipeline);
            }
        }

        // 扩展功能：绑定顶点缓冲区（使用shared_ptr）
        void bind_vertex_buffer(uint32_t binding, std::shared_ptr<buffer> buffer_ptr, size_t offset) {
            auto* gl_buf = dynamic_cast<gl_buffer*>(buffer_ptr.get());
            if (gl_buf) {
                bind_vertex_buffer(binding, gl_buf, offset);
            }
        }

        // 扩展功能：绑定索引缓冲区（使用shared_ptr）
        void bind_index_buffer(std::shared_ptr<buffer> buffer_ptr, [[maybe_unused]] size_t offset, [[maybe_unused]] index_type type) {
            auto* gl_buf = dynamic_cast<gl_buffer*>(buffer_ptr.get());
            if (gl_buf) {
                bind_index_buffer(gl_buf);
            }
        }

        // 扩展功能：绑定纹理
        void bind_texture(uint32_t unit, gl_texture* texture, gl_sampler* sampler = nullptr) {
            if (texture) {
                // 图形路径同样登记镜像，避免与计算路径的纹理单元状态不一致
                const uint64_t tex_index = (uint64_t(texture->get_gl_target()) << 32) | unit;
                if (!gl_bind_cached(gl_bind_kind_texture, tex_index, texture->get_gl_texture())) {
                    texture->bind(unit);
                }
                if (sampler) {
                    if (!gl_bind_cached(gl_bind_kind_sampler, unit, sampler->get_gl_sampler())) {
                        sampler->bind(unit);
                    }
                }
            }
        }

        // 扩展功能：绑定uniform缓冲区
        void bind_uniform_buffer(uint32_t binding, gl_buffer* buffer) {
            if (buffer) {
                if (!gl_bind_cached(gl_bind_kind_uniform_buffer, binding, buffer->get_gl_buffer())) {
                    glBindBufferBase(GL_UNIFORM_BUFFER, binding, buffer->get_gl_buffer());
                }
            }
        }

        // ===== 新增：图形管线 uniform 与混合状态方法 =====

        void set_graphics_uniform_matrix4f(
            uint32_t location, const float* matrix
        ) override {
            if (m_current_shader) {
                GLuint program = m_current_shader->get_gl_program();
                glProgramUniformMatrix4fv(program, static_cast<GLint>(location),
                                          1, GL_FALSE, matrix);
            }
        }

        void set_graphics_uniform_int(
            uint32_t location, int value
        ) override {
            if (m_current_shader) {
                GLuint program = m_current_shader->get_gl_program();
                glProgramUniform1i(program, static_cast<GLint>(location), value);
            }
        }

        void bind_graphics_texture(
            uint32_t slot, texture* tex
        ) override {
            auto* gl_tex = dynamic_cast<gl_texture*>(tex);
            if (gl_tex) {
                const uint64_t tex_index = (uint64_t(gl_tex->get_gl_target()) << 32) | slot;
                if (!gl_bind_cached(gl_bind_kind_texture, tex_index, gl_tex->get_gl_texture())) {
                    glActiveTexture(GL_TEXTURE0 + slot);
                    glBindTexture(gl_tex->get_gl_target(), gl_tex->get_gl_texture());
                }
            }
        }

        void set_blend_state(
            bool enabled,
            blend_factor src_color,
            blend_factor dst_color,
            blend_factor src_alpha,
            blend_factor dst_alpha
        ) override {
            if (enabled) {
                glEnable(GL_BLEND);
                glBlendFuncSeparate(
                    gl_utils::to_gl_blend_factor(src_color),
                    gl_utils::to_gl_blend_factor(dst_color),
                    gl_utils::to_gl_blend_factor(src_alpha),
                    gl_utils::to_gl_blend_factor(dst_alpha)
                );
            } else {
                glDisable(GL_BLEND);
            }
        }

        void set_blend_color(
            float r, float g, float b, float a
        ) override {
            glBlendColor(r, g, b, a);
        }

        // ===== T4 反哺：float/vec4 uniform、动态状态/拓扑、采样器、默认帧边界 =====

        void set_graphics_uniform_float(uint32_t location, float value) override {
            if (m_current_shader) {
                glProgramUniform1f(m_current_shader->get_gl_program(),
                                   static_cast<GLint>(location), value);
            }
        }

        void set_graphics_uniform_vec4(uint32_t location, const float* values) override {
            if (m_current_shader && values) {
                glProgramUniform4fv(m_current_shader->get_gl_program(),
                                    static_cast<GLint>(location), 1, values);
            }
        }

        void set_primitive_topology(primitive_topology topology) override {
            m_primitive_topology = topology;
        }

        void set_dynamic_graphics_state(const dynamic_graphics_state& state) override {
            if (state.depth_stencil) {
                const auto& ds = *state.depth_stencil;
                if (ds.depth_test_enable) {
                    glEnable(GL_DEPTH_TEST);
                    glDepthFunc(gl_utils::to_gl_compare_op(ds.depth_compare_op));
                } else {
                    glDisable(GL_DEPTH_TEST);
                }
                glDepthMask(ds.depth_write_enable ? GL_TRUE : GL_FALSE);
                if (ds.stencil_test_enable) {
                    glEnable(GL_STENCIL_TEST);
                    glStencilOpSeparate(GL_FRONT, gl_utils::to_gl_stencil_op(ds.front.fail_op),
                                        gl_utils::to_gl_stencil_op(ds.front.pass_op),
                                        gl_utils::to_gl_stencil_op(ds.front.depth_fail_op));
                    glStencilFuncSeparate(GL_FRONT, gl_utils::to_gl_compare_op(ds.front.compare_op_),
                                          static_cast<GLint>(ds.front.reference),
                                          ds.front.compare_mask);
                    glStencilMaskSeparate(GL_FRONT, ds.front.write_mask);
                    glStencilOpSeparate(GL_BACK, gl_utils::to_gl_stencil_op(ds.back.fail_op),
                                        gl_utils::to_gl_stencil_op(ds.back.pass_op),
                                        gl_utils::to_gl_stencil_op(ds.back.depth_fail_op));
                    glStencilFuncSeparate(GL_BACK, gl_utils::to_gl_compare_op(ds.back.compare_op_),
                                          static_cast<GLint>(ds.back.reference),
                                          ds.back.compare_mask);
                    glStencilMaskSeparate(GL_BACK, ds.back.write_mask);
                } else {
                    glDisable(GL_STENCIL_TEST);
                }
            }
            if (state.cull_mode_) {
                if (*state.cull_mode_ == cull_mode::none) {
                    glDisable(GL_CULL_FACE);
                } else {
                    glEnable(GL_CULL_FACE);
                    glCullFace(gl_utils::to_gl_cull_mode(*state.cull_mode_));
                }
            }
            if (state.front_face_) {
                glFrontFace(*state.front_face_ == front_face::clockwise ? GL_CW : GL_CCW);
            }
            if (state.polygon_mode_) {
                glPolygonMode(GL_FRONT_AND_BACK, gl_utils::to_gl_polygon_mode(*state.polygon_mode_));
            }
            if (state.line_width) {
                glLineWidth(*state.line_width);
            }
            if (state.point_size) {
                glPointSize(*state.point_size);
            }
        }

        void bind_graphics_sampler(uint32_t slot, sampler* samp) override {
            auto* gl_samp = dynamic_cast<gl_sampler*>(samp);
            if (!gl_bind_cached(gl_bind_kind_sampler, slot,
                                gl_samp ? gl_samp->get_gl_sampler() : 0)) {
                glBindSampler(slot, gl_samp ? gl_samp->get_gl_sampler() : 0);
            }
        }

        bool begin_default_render_pass(const float* clear_color, bool clear,
                                       bool use_depth) override {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            // 清屏前归还 scissor 与深度写掩码：保证颜色/深度清屏覆盖整个默认帧缓冲
            // （外部裸 GL 或上一段残留的裁剪区不得裁到下一帧清屏，T5 修复轮 P0）。
            glDisable(GL_SCISSOR_TEST);
            glDepthMask(GL_TRUE);
            if (use_depth) {
                glEnable(GL_DEPTH_TEST);
                if (clear) glClear(GL_DEPTH_BUFFER_BIT);
            } else {
                glDisable(GL_DEPTH_TEST);
            }
            if (clear && clear_color) {
                glClearColor(clear_color[0], clear_color[1], clear_color[2], clear_color[3]);
                glClear(GL_COLOR_BUFFER_BIT);
            }
            return true;
        }

        bool end_default_render_pass() override {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDisable(GL_SCISSOR_TEST);
            return true;
        }

        void clear_framebuffer_attachment(const framebuffer& fb, uint32_t attachment,
                                          const clear_value& value) override {
            auto* gl_fb = dynamic_cast<const gl_framebuffer*>(&fb);
            if (!gl_fb) return;
            glBindFramebuffer(GL_FRAMEBUFFER, gl_fb->get_fbo());
            glClearBufferfv(GL_COLOR, static_cast<GLint>(attachment), value.value.color);
        }

        // ===== Phase 4c/d: 图形管线与缓冲区绑定抽象接口实现 =====

        void bind_graphics_pipeline(
            graphics_pipeline* pipeline,
            pipeline_layout* layout
        ) override {
            auto* gl_pipeline = dynamic_cast<gl_graphics_pipeline*>(pipeline);
            auto* gl_layout = dynamic_cast<gl_pipeline_layout*>(layout);
            m_current_pipeline = gl_pipeline;
            if (gl_pipeline) {
                gl_pipeline->bind();
                // 激活着色器程序
                auto* vert_shader = gl_pipeline->get_vertex_shader();
                if (vert_shader) {
                    m_current_shader = vert_shader;
                    vert_shader->use();
                }
            }
        }

        void bind_vertex_buffer(uint32_t binding, buffer& buf, size_t offset, size_t stride) override {
            auto* gl_buf = dynamic_cast<gl_buffer*>(&buf);
            if (gl_buf) {
                if (m_current_pipeline) {
                    glBindVertexArray(m_current_pipeline->get_vao());
                    glBindBuffer(GL_ARRAY_BUFFER, gl_buf->get_gl_buffer());
                    // T4 反哺：按管线 create_info.vertex_input 配属性指针，
                    // 绑定当前 VBO；UI 侧不再需要 dynamic_cast 到 gl_graphics_pipeline。
                    m_current_pipeline->apply_vertex_attributes(stride);
                }
            }
        }

        void bind_index_buffer(buffer& buf, size_t offset, index_type type) override {
            auto* gl_buf = dynamic_cast<gl_buffer*>(&buf);
            if (gl_buf) {
                if (m_current_pipeline) {
                    glBindVertexArray(m_current_pipeline->get_vao());
                    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_buf->get_gl_buffer());
                }
            }
        }

        void set_viewport(float x, float y, float width, float height, float min_depth, float max_depth) override {
            glViewport(static_cast<GLint>(x), static_cast<GLint>(y),
                      static_cast<GLsizei>(width), static_cast<GLsizei>(height));
            glDepthRangef(min_depth, max_depth);
        }

        // RHI 统一约定：set_scissor 使用左上角原点（与 DX12 一致）；
        // GL 的 glScissor 原点在左下，故按当前视口高度翻转 Y。
        void set_scissor(int32_t x, int32_t y, uint32_t width, uint32_t height) override {
            GLint vp[4] = {0, 0, 0, 0};
            glGetIntegerv(GL_VIEWPORT, vp);
            const GLint gl_y = vp[3] - y - static_cast<GLint>(height);
            glEnable(GL_SCISSOR_TEST);
            glScissor(static_cast<GLint>(x), gl_y,
                      static_cast<GLsizei>(width), static_cast<GLsizei>(height));
        }

        // ===== 新增：计算管线绑定接口实现 =====

        void bind_compute_pipeline(
            compute_pipeline* pipeline,
            pipeline_layout* layout
        ) override {
            m_compute_pipeline = dynamic_cast<gl_compute_pipeline*>(pipeline);
            m_compute_layout = dynamic_cast<gl_pipeline_layout*>(layout);
            
            if (m_compute_pipeline && m_compute_pipeline->get_compute_shader()) {
                m_compute_pipeline->get_compute_shader()->use();
                m_current_shader = m_compute_pipeline->get_compute_shader();
            }
        }

        void bind_compute_descriptor_set(
            descriptor_set* set,
            uint32_t set_index = 0
        ) override {
            auto* gl_set = dynamic_cast<gl_descriptor_set*>(set);
            if (!gl_set || !m_current_shader) return;
            
            gl_set->bind(m_current_shader->get_gl_program(), m_current_shader->get_uniform_locations());
        }

        void set_compute_root_constants(
            uint32_t binding_index,
            uint32_t count,
            const void* data
        ) override {
            if (!m_current_shader || !data) return;

            const uint32_t* int_data = static_cast<const uint32_t*>(data);
            GLuint program = m_current_shader->get_gl_program();

            for (uint32_t i = 0; i < count; ++i) {
                // uniform location 由 gl_shader 跨 dispatch 持久缓存（shader 对象生命周期贯穿 dispatcher 着色器缓存），
                // 避免每 dispatch 调用 glGetUniformLocation；无效名每次仍查询驱动（get_uniform_location 仅缓存 >=0）
                GLint location = m_current_shader->get_uniform_location(
                    "push_constant_" + std::to_string(binding_index) + "_" + std::to_string(i));
                if (location >= 0) {
                    glProgramUniform1i(program, location, static_cast<GLint>(int_data[i]));
                }
            }
        }

        // ===== GL 唯一执行线程（提交执行器）接入 =====
        // 跨线程提交时把发射段投递到执行线程（上下文绑在那里），调用线程不碰上下文。
        bool has_submit_executor() const override {
            return gl_submit_executor::instance().enabled();
        }
        bool is_executor_thread() const override {
            auto& ex = gl_submit_executor::instance();
            return !ex.enabled() || ex.is_owner_thread();
        }
        bool run_on_submit_executor(const std::function<void()>& fn) override {
            if (!fn) return true;
            auto& ex = gl_submit_executor::instance();
            if (!ex.enabled() || ex.is_owner_thread()) {
                fn();
                return true;
            }
            // 无执行线程登记（上下文未初始化/已关闭）：退回原地执行，与旧行为一致
            return ex.post(std::function<void()>(fn)) || !ex.has_owner();
        }

        bool submit_and_wait() override {
            // N3 观测：与 DX12 wait_for_queue 对称记一次 fence/同步等待
            // T1：DSWY_PERF_FENCE_STATS=0 时本段整段消失（见 rhi/types.h）
            // T2-A B2：跨线程时执行线程只发射 + 登记 fence，调用方等完成信号；
            // 执行线程空闲轮询推进，队列不再被 glFinish 节拍化。
            auto& ex = gl_submit_executor::instance();
            if (ex.enabled() && ex.has_owner() && !ex.is_owner_thread()) {
#if DSWY_PERF_FENCE_STATS
                note_fence_wait();
                fence_wait_elapsed waited;
#endif
                // 跨线程：fence 登记（glFenceSync）必须在执行线程上做；投递闭包
                // 只做发射段登记、立即返回；等待提升到投递方线程。
                uint64_t token = k_deferred_invalid_token;
                const bool posted = ex.post([this, &token] { issue_fence(token); });
                if (!posted) return false;
                return ex.wait_fence(token);
            }
            // 执行线程（或无执行线程的旧行为）：原地 glFinish；等待前后各泵一次，
            // 推进其它线程排队的投递，避免本线程长等待时队列饿死。执行线程是唯一
            // 执行者，没有别的线程可代等，故此处保留同步等待（关闭态逐位一致）。
#if DSWY_PERF_FENCE_STATS
            note_fence_wait();
            fence_wait_elapsed waited;
#endif
            if (ex.enabled()) ex.pump(0);
            glFinish();
            if (ex.enabled()) ex.pump(0);
            return true;
        }

        // ===== T2-A B2：发射 + 登记 fence（不等待），等待提升到投递方 =====
        bool submit_and_register_fence(uint64_t& out_token) override {
            out_token = k_deferred_invalid_token;
            auto& ex = gl_submit_executor::instance();
            if (ex.enabled() && ex.has_owner() && ex.is_owner_thread()) {
                // 执行线程只做 glFenceSync + 登记，立即返回；0 超时探测由注册回调承担
                return issue_fence(out_token);
            }
            // 无执行线程 / 非执行线程：退回原地同步（旧行为）
            return submit_and_wait();
        }

        bool wait_fence_token(uint64_t token) override {
            auto& ex = gl_submit_executor::instance();
            if (ex.enabled() && ex.has_owner()) return ex.wait_fence(token);
            return true;
        }

        // ===== T2-A：延迟提交（提交不等待）—— 真异步（glFenceSync）=====
        // 批命令在 consume 时（本调用前）已按立即模式发射进驱动，fence 只登记完成点：
        // 与单上下文/批模型不冲突——同上下文命令序由驱动串行保证，后续批次天然排在
        // 本批之后；CPU 侧不在此阻塞，实际等待在 wait_deferred（glClientWaitSync）。
        // 兜底：glFenceSync 失败（极端）→ 立即 glFinish 并返回 completed 哨兵（同步兜底，
        // 语义退化为 submit_and_wait，但调用方 API 不变）。
        bool submit_deferred(uint64_t& out_token) override {
            out_token = k_deferred_invalid_token;
            if (m_is_recording) {
                print(MES::_err, "<OpenGL_Command_Buffer> 延迟提交失败: 命令仍在记录中");
                return false;
            }
            auto& ex = gl_submit_executor::instance();
            if (ex.enabled() && ex.has_owner() && !ex.is_owner_thread()) {
                // 跨线程：fence 登记必须在执行线程上做（glFenceSync 需当前上下文）
                bool ok = ex.post([this, &out_token] { issue_fence(out_token); });
                return ok && out_token != k_deferred_invalid_token;
            }
            if (ex.enabled()) ex.pump(0);
            return issue_fence(out_token);
        }

        // fence 登记发行段（必须在绑定上下文的执行线程上调用）
        bool issue_fence(uint64_t& out_token) {
            GLsync sync = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            if (!sync) {
                // 【P2-1】该 glFinish 是延迟提交的同步兜底等待（位于 consume 的
                // submit_deferred 分支内，该分支无外层 guard）——套与 wait 路径一致的
                // batch_tail 计数 guard，防止本次等待被错记 other 桶
                fence_wait_kind_guard fg(fence_wait_kind::batch_tail);
                // T1：DSWY_PERF_FENCE_STATS=0 时埋点整段消失（guard 保留：只是
                // 线程局部 kind 标记，不影响控制流）
#if DSWY_PERF_FENCE_STATS
                note_fence_wait();
                fence_wait_elapsed waited;  // T5-R0：耗时入桶（析构早于 fg，kind 正确）
#endif
                glFinish();
                out_token = k_deferred_completed_token;
                return true;
            }
            m_pending_sync_ = sync;  // 在册保活：超时/失败后随本对象存活，供原 token 重试
            out_token = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(sync));
            // T2-A B1/B2：登记到执行器的 fence 注册表。探测回调只做 0 超时
            // glClientWaitSync，绝不长阻塞；成功完成时才删 sync（必须执行线程调用）。
            auto& ex = gl_submit_executor::instance();
            if (ex.enabled() && ex.has_owner() && ex.is_owner_thread()) {
                m_fence_token_ = out_token;
                ex.register_fence(out_token, [this](uint64_t token) {
                    GLsync s = reinterpret_cast<GLsync>(static_cast<uintptr_t>(token));
                    if (s != m_pending_sync_) return false;  // 已消费/非本缓冲句柄
                    GLenum st = glClientWaitSync(s, GL_SYNC_FLUSH_COMMANDS_BIT, 0);
                    if (st == GL_ALREADY_SIGNALED || st == GL_CONDITION_SATISFIED) {
                        glDeleteSync(s);
                        m_pending_sync_ = nullptr;
                        m_fence_token_ = 0;
                        return true;
                    }
                    return false;  // 未完成/失败保留 sync，供原 token 重试
                });
            }
            return true;
        }

        // 两后端重试契约一致（与 compute_shader.h wait_deferred_internal 注释同步表述）：
        // 成功才消费句柄（一次性）；超时/失败保留待等句柄不删除，调用方可原 token 重试
        // （GL=sync 对象保留在册、DX12=fence 值重复等待天然有效）。
        bool wait_deferred(uint64_t token) override {
            if (token == k_deferred_invalid_token || token == k_deferred_completed_token) {
                return true;  // 无待等（0/哨兵由 dispatcher 层先行过滤，此处防御性放行）
            }
            GLsync sync = reinterpret_cast<GLsync>(static_cast<uintptr_t>(token));
            auto& ex = gl_submit_executor::instance();
            const bool cross_thread = ex.enabled() && ex.has_owner() && !ex.is_owner_thread();
            if (!cross_thread && sync != m_pending_sync_) {
                // 句柄已成功消费（sync 已删）或非本缓冲在册句柄——明确失败，
                // 绝不把 glClientWaitSync 打在已删除的句柄上（返回值未定义）
                // 跨线程路径由执行器的 fence 注册表担保唯一性，sync 可能已被轮询
                // 回调删除，故只在本线程原地路径做指针比对。
                print(MES::_err, "<OpenGL_Command_Buffer> 延迟等待失败: token 不是本缓冲在册的待等 sync");
                return false;
            }
            // T1：DSWY_PERF_FENCE_STATS=0 时埋点整段消失（见 rhi/types.h）
#if DSWY_PERF_FENCE_STATS
            note_fence_wait();
#endif
            GLenum st = GL_WAIT_FAILED;
            bool ok = false;
            if (cross_thread) {
                // T2-A B3：跨线程等待提升到投递方——执行线程只登记 0 超时探测
                // 回调（issue_fence 已登记），投递方在 wait_fence 上阻塞；不再
                // 把 glClientWaitSync 长阻塞投递到执行线程。
                ok = ex.wait_fence(token);
            } else {
                // 执行线程（或无执行线程的旧行为）：原地 glClientWaitSync（旧路径一致）
                if (ex.enabled()) ex.pump(0);
                ok = wait_fence_blocking(sync, st);
            }
            if (!ok) {
                // 超时/失败：保留 sync 不删（compute_shader.h:1131 契约「失败不退役、
                // 可原 token 重试」）——句柄由 m_pending_sync_ 随本对象保活，析构兜底释放
                print(MES::_err, "<OpenGL_Command_Buffer> 延迟等待GPU完成失败, status=0x{}, sync 保留可原 token 重试",
                      static_cast<unsigned>(st));
                return false;
            }
            return true;
        }

        // fence 等待发行段（必须在绑定上下文的执行线程上调用）：
        // 成功才一次性消费句柄；超时/失败保留 sync 供原 token 重试
        bool wait_fence_blocking(GLsync sync, GLenum& st) {
            {
                // T5-R0：耗时只圈住 glClientWaitSync 阻塞段（后续错误打印/删句柄不入桶）
#if DSWY_PERF_FENCE_STATS
                fence_wait_elapsed waited;
#endif
                // FLUSH_COMMANDS：确保本上下文未刷新命令进入驱动，fence 才可能被推进
                // （不依赖调用方先行 flush）；超时 5s 与 DX12 submit_and_wait 对齐
                st = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 5ull * 1000 * 1000 * 1000);
            }
            if (st == GL_TIMEOUT_EXPIRED || st == GL_WAIT_FAILED) {
                return false;  // 保留 sync（调用方打印明细并按契约不消费句柄）
            }
            // 成功：一次性消费，交还即删（二次 wait 由 m_pending_sync_ 不匹配拦下）
            glDeleteSync(sync);
            m_pending_sync_ = nullptr;
            if (m_fence_token_) {
                gl_submit_executor::instance().unregister_fence(m_fence_token_);
                m_fence_token_ = 0;
            }
            return true;
        }

        // 取走并清空本线程 GL 后端记录的错误细节（dispatch 组数/绑定失败等，详见 gl_utils.h）
        std::string take_last_error() override {
            return gl_take_error_text();
        }

    private:
        bool m_is_recording;
        gl_graphics_pipeline* m_current_pipeline;
        gl_shader* m_current_shader;
        std::optional<primitive_topology> m_primitive_topology;
        GLuint m_bound_fbo = 0;
        gl_compute_pipeline* m_compute_pipeline = nullptr;
        gl_pipeline_layout* m_compute_layout = nullptr;
        std::vector<std::function<void()>> m_commands;

        // V3：屏障去重状态（仅本命令缓冲区生命周期内有效）。
        // m_last_barrier_mask_ 记录本段最近一次发射的屏障掩码；m_write_since_barrier_
        // 记录其后是否出现新的资源写命令（dispatch/draw/copy/clear）。
        // 新实例从 {mask=0, 无写} 起步 ⇒ 首个屏障因掩码不覆盖必发（跨实例保守失效，安全）。
        GLbitfield m_last_barrier_mask_ = 0;
        bool m_write_since_barrier_ = false;

        // 【P1】延迟提交在册的 GLsync（与 token 位值相同）：成功 wait 时删除并清空；
        // 超时/失败保留（供原 token 重试）；析构兜底删除（覆盖 shutdown 兜底等待
        // 失败后命令缓冲被销毁的路径，防未删 sync 句柄泄漏）。
        GLsync m_pending_sync_ = nullptr;
        // T2-A：登记到执行器 fence 表的 token（析构/成功消费时用于撤销注册，
        // 避免探测回调在对象销毁后仍持有 this）
        uint64_t m_fence_token_ = 0;
    };

    // OpenGL命令池实现
    class gl_command_pool : public command_pool {
    public:
        gl_command_pool() {
            print(MES::_log, "<OpenGL_Command_Pool> 创建命令池");
        }

        ~gl_command_pool() override {
            print(MES::_log, "<OpenGL_Command_Pool> 销毁命令池");
        }

        std::unique_ptr<command_buffer> create_command_buffer() override {
            return std::make_unique<gl_command_buffer>();
        }
    };

} // namespace opengl
} // namespace rhi
