#pragma once

#include "../device.h"
#include "../descriptor_set.h"
#include "../types.h"
#include "gl_context.h"
#include "gl_post.h"
#include "gl_resources.h"
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_command.h"
#include "gl_descriptor_set.h"
#include "gl_vram_monitor.h"   // NVX 不可用时经 monitor 取物理专用显存（绑定适配器口径）
#include "../../message/print.hpp"
#include <memory>
#include <string>

namespace rhi {
namespace opengl {

    // OpenGL同步对象实现
    class gl_fence : public fence {
    public:
        gl_fence([[maybe_unused]] bool signaled = false) : m_fence(nullptr) {
            // 投递执行线程创建 sync 对象；回填调用线程。
            gl_post([&] { m_fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0); });
            print(MES::_log, "<OpenGL_Fence> 创建栅栏");
        }

        ~gl_fence() override {
            if (m_fence) {
                gl_post([&] { glDeleteSync(m_fence); });
            }
        }

        void wait() override {
            if (m_fence) {
                gl_post([&] { glClientWaitSync(m_fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000); }); // 等待1秒
            }
        }

        void reset() override {
            gl_post([&] {
                if (m_fence) {
                    glDeleteSync(m_fence);
                }
                m_fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            });
        }

        bool is_signaled() override {
            if (!m_fence) return false;
            
            GLint result = GL_UNSIGNALED;
            gl_post([&] { glGetSynciv(m_fence, GL_SYNC_STATUS, sizeof(GLint), nullptr, &result); });
            return result == GL_SIGNALED;
        }

    private:
        GLsync m_fence;
    };

    class gl_semaphore : public semaphore {
    public:
        gl_semaphore() {
            print(MES::_log, "<OpenGL_Semaphore> 创建信号量");
        }

        ~gl_semaphore() override {
            print(MES::_log, "<OpenGL_Semaphore> 销毁信号量");
        }
    };

    // OpenGL渲染通道实现
    class gl_render_pass : public render_pass {
    public:
        gl_render_pass(const render_pass_create_info& create_info = render_pass_create_info())
            : m_create_info(create_info) {
            print(MES::_log, "<OpenGL_Render_Pass> 创建渲染通道");
        }

        ~gl_render_pass() override {
            print(MES::_log, "<OpenGL_Render_Pass> 销毁渲染通道");
        }

        const render_pass_create_info& get_create_info() const {
            return m_create_info;
        }

    private:
        render_pass_create_info m_create_info;
    };

    // OpenGL帧缓冲区实现
    class gl_framebuffer : public framebuffer {
    public:
        gl_framebuffer([[maybe_unused]] render_pass* render_pass, extents2d extents)
            : m_extents(extents), m_fbo_id(0) {
            
            gl_post([&] { glGenFramebuffers(1, &m_fbo_id); });
            if (m_fbo_id == 0) {
                throw rhi_error("创建OpenGL帧缓冲区失败");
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

    // OpenGL交换链实现
    class gl_swapchain : public swapchain {
    public:
        gl_swapchain(void* window_handle, extents2d extents)
            : m_window_handle(window_handle), m_extents(extents), m_current_image(0) {
            print(MES::_log, "<OpenGL_Swapchain> 创建交换链: 大小=" + 
                            std::to_string(extents.width) + "x" + std::to_string(extents.height));
        }

        ~gl_swapchain() override {
            print(MES::_log, "<OpenGL_Swapchain> 销毁交换链");
        }

        uint32_t acquire_next_image() override {
            return m_current_image;
        }

        void present([[maybe_unused]] uint32_t image_index) override {
            // 用户裁定：present 归执行线程。GLFW 交换缓冲须在绑定上下文的执行线程上做。
#ifdef USE_GLFW
            gl_post([&] {
                GLFWwindow* window = static_cast<GLFWwindow*>(m_window_handle);
                glfwSwapBuffers(window);
            });
#endif
        }

        extents2d get_extents() const override {
            return m_extents;
        }

        uint32_t get_image_count() const override {
            return 1; // OpenGL默认双缓冲
        }

        std::unique_ptr<texture> get_image([[maybe_unused]] uint32_t index) override {
            class gl_swapchain_texture : public texture {
            public:
                gl_swapchain_texture(extents3d extents) 
                    : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm) {
                    print(MES::_log, "<OpenGL_Swapchain_Texture> 创建交换链纹理代理");
                }

                ~gl_swapchain_texture() override {
                    print(MES::_log, "<OpenGL_Swapchain_Texture> 销毁交换链纹理代理");
                }

                texture_type get_type() const override { return texture_type::texture_2d; }
                texture_format get_format() const override { return m_format; }
                extents3d get_extents() const override { return m_extents; }
                uint32_t get_mip_levels() const override { return 1; }
                uint32_t get_array_layers() const override { return 1; }

                // 交换链纹理代理不支持数据上传和原生句柄获取
                void upload_data(const void* /*data*/, uint32_t /*mip_level*/) override {}
                void* get_native_handle() const override { return nullptr; }

                // 交换链纹理 readback：通过 glReadPixels 从当前帧缓冲读回
                bool readback_pixels(
                    void* dst, texture_format fmt,
                    uint32_t x, uint32_t y,
                    uint32_t w, uint32_t h,
                    [[maybe_unused]] uint32_t mip_level = 0
                ) override {
                    if (!dst) return false;
                    // readback 归执行线程：glReadPixels 投递；dst 按引用捕获。
                    gl_post([&] {
                        GLenum gl_fmt = (fmt == texture_format::r8g8b8a8_unorm || fmt == texture_format::b8g8r8a8_unorm) 
                                        ? GL_RGBA : GL_RGBA;
                        GLenum gl_type = GL_UNSIGNED_BYTE;
                        glReadPixels(x, y, w, h, gl_fmt, gl_type, dst);
                    });
                    return true;
                }

                bool is_swapchain_texture() const { return true; }

            private:
                extents3d m_extents;
                texture_format m_format;
            };

            return std::make_unique<gl_swapchain_texture>(
                extents3d{m_extents.width, m_extents.height, 1}
            );
        }

    private:
        void* m_window_handle;
        extents2d m_extents;
        uint32_t m_current_image;
    };

    // OpenGL设备实现
    class gl_device : public device {
    public:
        gl_device(gl_context* context) : m_context(context) {
            print(MES::_log, "<OpenGL_Device> 创建设备");
        }

        ~gl_device() override {
            print(MES::_log, "<OpenGL_Device> 销毁设备");
        }

        std::unique_ptr<buffer> create_buffer(
            size_t size,
            buffer_type type,
            buffer_usage usage,
            memory_property properties
        ) override {
            return std::make_unique<gl_buffer>(size, type, usage, properties);
        }

        std::unique_ptr<texture> create_texture(
            texture_type type,
            texture_format format,
            extents3d extents,
            uint32_t mip_levels,
            uint32_t array_layers,
            texture_usage usage
        ) override {
            return std::make_unique<gl_texture>(type, format, extents, mip_levels, array_layers, usage);
        }

        std::unique_ptr<sampler> create_sampler(
            filter_mode mag_filter,
            filter_mode min_filter,
            address_mode address_u,
            address_mode address_v,
            address_mode address_w,
            compare_op compare_op = compare_op::never
        ) override {
            return std::make_unique<gl_sampler>(mag_filter, min_filter, address_u, address_v, address_w, compare_op);
        }

        std::unique_ptr<shader> create_shader(
            const std::string& shader_code,
            const std::string& entry_point
        ) override {
            return std::make_unique<gl_shader>(shader_code, entry_point);
        }

        std::unique_ptr<pipeline_layout> create_pipeline_layout() override {
            return std::make_unique<gl_pipeline_layout>();
        }

        std::unique_ptr<graphics_pipeline> create_graphics_pipeline(
            const graphics_pipeline_create_info& create_info,
            shader* vertex_shader,
            shader* fragment_shader,
            pipeline_layout* layout,
            render_pass* render_pass
        ) override {
            auto* gl_vert = dynamic_cast<gl_shader*>(vertex_shader);
            auto* gl_frag = dynamic_cast<gl_shader*>(fragment_shader);
            return std::make_unique<gl_graphics_pipeline>(layout, render_pass, create_info, gl_vert, gl_frag);
        }

        std::unique_ptr<compute_pipeline> create_compute_pipeline(
            shader* compute_shader,
            pipeline_layout* layout
        ) override {
            auto* gl_comp = dynamic_cast<gl_shader*>(compute_shader);
            return std::make_unique<gl_compute_pipeline>(layout, gl_comp);
        }

        std::unique_ptr<command_pool> create_command_pool() override {
            return std::make_unique<gl_command_pool>();
        }

        std::unique_ptr<descriptor_pool> create_descriptor_pool(
            const descriptor_pool_create_info& create_info
        ) override {
            return std::make_unique<gl_descriptor_pool>(create_info);
        }

        std::unique_ptr<fence> create_fence(bool signaled = false) override {
            return std::make_unique<gl_fence>(signaled);
        }

        std::unique_ptr<semaphore> create_semaphore() override {
            return std::make_unique<gl_semaphore>();
        }

        std::unique_ptr<swapchain> create_swapchain(
            void* window_handle,
            extents2d extents
        ) override {
            return std::make_unique<gl_swapchain>(window_handle, extents);
        }

        std::unique_ptr<render_pass> create_render_pass(
            const render_pass_create_info& create_info
        ) override {
            return std::make_unique<gl_render_pass>(create_info);
        }

        std::unique_ptr<framebuffer> create_framebuffer(
            render_pass* render_pass,
            extents2d extents
        ) override {
            return std::make_unique<gl_framebuffer>(render_pass, extents);
        }

        backend_type get_backend_type() const override {
            return backend_type::opengl;
        }

        // ===== GL 唯一执行线程（提交执行器）接入 =====
        // 资源创建/上传等设备调用同样受 GL 单线程约束：跨线程调用投递到执行线程。
        // 语义与 gl_command_buffer 的同名三件套一致（无执行线程时退回原地执行）。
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
            return ex.post(std::function<void()>(fn)) || !ex.has_owner();
        }

        bool supports_feature(const std::string& feature) const override {
            if (feature == "compute_shader") {
                return true;
            }
            if (feature == "tessellation") {
                return true;
            }
            if (feature == "geometry_shader") {
                return true;
            }
            if (feature == "raytracing") {
                return false;
            }
            if (feature == "mesh_shader") {
                return false;
            }
            if (feature == "variable_rate_shading") {
                return false;
            }
            if (feature == "sampler_feedback") {
                return false;
            }
            return false;
        }

        // ===== 新增：设备信息查询 =====
        device_info get_device_info() const override {
            device_info info;
            // 设备信息查询触达 GL：投递执行线程，结果回填调用线程。
            gl_post([&] {
            const GLubyte* renderer = glGetString(GL_RENDERER);
            if (renderer) {
                info.device_name = reinterpret_cast<const char*>(renderer);
            }
            
            GLint max_work_group_size[3];
            glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_SIZE, 0, &max_work_group_size[0]);
            info.max_compute_work_group_size = static_cast<uint32_t>(max_work_group_size[0]);

            // 计算调度组数上限（三维）；查询失败/为 0 时保留默认 0（调用方兜底）
            for (int i = 0; i < 3; ++i) {
                GLint count = 0;
                glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, i, &count);
                info.max_compute_work_group_count[i] = static_cast<uint32_t>(count);
            }

            // 单个 workgroup 共享内存上限（GL 4.3 核心常量 0x8262）；
            // 查询失败或为 0 时保留默认 0，调用方按保守值 32768 兜底。
            // 实测（2026-12-06，AMD Radeon 610M / 驱动 26.11.2）：65536 字节
            GLint max_shared_mem = 0;
            glGetIntegerv(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE, &max_shared_mem);
            if (max_shared_mem > 0) {
                info.max_compute_shared_memory_size = static_cast<uint32_t>(max_shared_mem);
            }

            // 单个 storage buffer 最大字节数（GL 4.3 核心）
            GLint max_ssbo = 0;
            glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &max_ssbo);
            if (max_ssbo > 0) {
                info.max_storage_buffer_size = static_cast<size_t>(max_ssbo);
            }

            // 专用显存物理容量：NVX DEDICATED_VIDMEM（本 GPU 专用容量，静态）。
            // 修复（2026-11-01）：此前误用 GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX
            // ——那是 ded+shared 的「当前可用量」，把「可用」当容量上报，口径全错。
            GLint dedicated_kb = 0;
            glGetIntegerv(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, &dedicated_kb);
            if (dedicated_kb > 0) {
                info.dedicated_video_memory = static_cast<size_t>(dedicated_kb) * 1024;
            } else {
                // NVX 不可用（非 NVIDIA 驱动 / 本线程无当前上下文）：走 monitor 的
                // 绑定口径（DXGI 适配器物理专用显存，已按 LUID 对齐 GL 上下文）
                gl_vram_monitor mon;
                size_t total = 0, used = 0;
                if (mon.query_usage(total, used) && total > 0) {
                    info.dedicated_video_memory = total;
                }
            }
            });
            
            return info;
        }

        // ===== 新增：纹理格式支持查询 =====
        bool supports_texture_format(texture_format format) const override {
            switch (format) {
                case texture_format::r8g8b8a8_unorm:
                case texture_format::r8g8b8a8_srgb:
                case texture_format::b8g8r8a8_unorm:
                case texture_format::b8g8r8a8_srgb:
                case texture_format::r8_unorm:
                case texture_format::r8g8_unorm:
                case texture_format::r16g16b16a16_float:
                case texture_format::r32g32b32a32_float:
                case texture_format::r32_float:
                case texture_format::d16_unorm:
                case texture_format::d24_unorm_s8_uint:
                case texture_format::d32_float:
                // 整数纹理（GL 3.0 起核心支持 GL_R32UI/GL_RG32UI；采样须 NEAREST，
                // 见 gl_texture 构造里的过滤参数处理）
                case texture_format::r32_uint:
                case texture_format::r32g32_uint:
                    return true;
                default:
                    return false;
            }
        }

        // ===== 新增：暂存缓冲区创建 =====
        std::unique_ptr<buffer> create_staging_buffer(
            size_t size,
            buffer_type type = buffer_type::storage,
            staging_direction direction = staging_direction::bidirectional
        ) override {
            return std::make_unique<gl_buffer>(size, type, buffer_usage::storage_buffer, memory_property::host_visible);
        }

        // ===== 新增：上传数据到 GPU =====
        bool upload_buffer_to_gpu(
            buffer* staging,
            const void* data,
            size_t size
        ) override {
            if (!staging || !data) return false;
            
            auto* gl_buf = dynamic_cast<gl_buffer*>(staging);
            if (!gl_buf) return false;
            
            // 溢出缓冲可能处于「存储已释放」状态：先分配 VRAM 再上传
            if (!gl_buf->ensure_storage()) return false;
            
            void* mapped = gl_buf->map();
            if (!mapped) return false;
            
            std::memcpy(mapped, data, size);
            gl_buf->unmap();
            
            return true;
        }

        // ===== 新增：从 GPU 读回数据 =====
        bool download_buffer_from_gpu(
            buffer* staging,
            void* out_data,
            size_t size
        ) override {
            // 非法入参先于全卡等待拒绝（错误路径不付同步成本）
            if (!staging || !out_data) return false;
            // 用户裁定：download 路径与发射同线程。就绪等待（barrier+finish）
            // 投递执行线程；map/memcpy/unmap 由 gl_buffer 方法各自投递。
            gl_post([&] {
                glMemoryBarrier(GL_ALL_BARRIER_BITS);
                glFinish();
            });
            return download_one_mapped(staging, out_data, size);
        }

        // ===== T3-R0.5：多缓冲合并读回（对称 DX12 download_buffers_from_gpu）=====
        // 原先 GL 未覆写本接口 ⇒ 走 device 基类默认实现（逐条调
        // download_buffer_from_gpu），每条各一次 glMemoryBarrier+glFinish 全卡等待；
        // Epilogue 全网参数梯度读回（~百级缓冲/步）退化为 N 次串行全同步。
        // 修法：循环前一次 barrier+glFinish 即已保证此前全部 GPU 写（含本批全部
        // 目标缓冲）就绪——循环内只 map/memcpy/unmap、不发射写入/新依赖的 GPU 工作，
        // 单上下文同线程 + 调用方串行/已关批契约下无并发命令插入 ⇒ 后续每条映射
        // 读到的必然是已完成数据（同步正确性与旧逐条路径等价，仅去掉冗余等待）。
        // 失败语义与旧逐条一致：中途失败即 false，已成功者保持已下载状态。
        bool download_buffers_from_gpu(
            const std::vector<download_request>& reqs
        ) override {
            if (reqs.empty()) return true;
            if (reqs.size() == 1) {
                return download_buffer_from_gpu(reqs[0].staging, reqs[0].out_data,
                                               reqs[0].size);
            }
            // 非法入参先于全卡等待拒绝（错误路径不付同步成本）
            for (const auto& r : reqs) {
                if (!r.staging || !r.out_data) return false;
            }
            // 一次性就绪等待：覆盖本批全部目标缓冲（与单条路径同一屏障口径）
            // download 路径与发射同线程：投递执行线程。
            gl_post([&] {
                glMemoryBarrier(GL_ALL_BARRIER_BITS);
                glFinish();
            });
            for (const auto& r : reqs) {
                if (!download_one_mapped(r.staging, r.out_data, r.size)) return false;
            }
            return true;
        }

        void set_raytracing_state([[maybe_unused]] bool enable) {
            print(MES::_war, "<OpenGL_Device> 光线追踪不支持，忽略设置");
        }

        void set_mesh_shader_state([[maybe_unused]] bool enable) {
            print(MES::_war, "<OpenGL_Device> 网格着色器不支持，忽略设置");
        }

        void set_variable_rate_shading([[maybe_unused]] float rate) {
            print(MES::_war, "<OpenGL_Device> 可变速率着色不支持，忽略设置");
        }

        void begin_render_pass_dx12_style([[maybe_unused]] const std::string& name) {
        }

        void end_render_pass_dx12_style() {
        }

        void set_resource_barrier_dx12_style([[maybe_unused]] const std::string& resource_name,
                                             [[maybe_unused]] resource_state from,
                                             [[maybe_unused]] resource_state to) {
            gl_post([] { glMemoryBarrier(GL_ALL_BARRIER_BITS); });
        }

        void execute_indirect_dx12_style([[maybe_unused]] uint32_t max_command_count,
                                        [[maybe_unused]] const std::unique_ptr<buffer>& command_buffer) {
            print(MES::_war, "<OpenGL_Device> 间接绘制不支持，忽略调用");
        }

        void set_descriptor_heap_dx12_style([[maybe_unused]] const std::string& heap_name) {
        }

    private:
        // 单缓冲 map→memcpy→unmap（不含就绪同步；调用方须已保证该缓冲 GPU 写完成：
        // 单条路径在调用前已 barrier+glFinish，批量路径由循环前的一次同步覆盖）
        bool download_one_mapped(buffer* staging, void* out_data, size_t size) {
            if (!staging || !out_data) return false;

            auto* gl_buf = dynamic_cast<gl_buffer*>(staging);
            if (!gl_buf) return false;

            // 溢出缓冲可能处于「存储已释放」状态：先分配 VRAM 再读回
            if (!gl_buf->ensure_storage()) return false;

            const void* mapped = gl_buf->map();
            if (!mapped) return false;

            std::memcpy(out_data, mapped, size);
            gl_buf->unmap();

            return true;
        }

        gl_context* m_context;
    };

    // gl_context::get_device() 实现在此处定义（gl_device完整可见）
    inline std::unique_ptr<device> gl_context::get_device() {
        if (!m_initialized) {
            throw rhi_error("OpenGL上下文未初始化");
        }
        auto dev = std::make_unique<gl_device>(this);
        device* raw = dev.release();
        return std::unique_ptr<device>(raw);
    }

} // namespace opengl
} // namespace rhi
