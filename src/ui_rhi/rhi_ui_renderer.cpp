#include "../../include/UI/Window/backend/rhi/rhi_ui_renderer.h"
#include "ui_rhi_draw_state.h"   // 裁剪栈记录期语义 / 圆角几何（无 GL 依赖，可单测）
#include "../../include/UI/Window/backend/rhi/rhi_ui_font_impl.h"
#include "../../include/UI/Window/backend/rhi/shaders/ui_main_shader.h"
#include "../../include/UI/Window/backend/rhi/shaders/ui_sdf_shader.h"
#include "../../include/UI/Window/backend/rhi/shaders/ui_sdf_text_shader.h"
#include "../../include/rhi/device.h"
#include "../../include/rhi/resources.h"
#include "../../include/rhi/opengl/gl_pipeline.h"
#include "../../include/rhi/opengl/gl_shader.h"
#include "../../include/rhi/opengl/gl_resources.h"
#include "../../include/rhi/opengl/gl_submit_executor.h"
#include "../../include/message/print.hpp"

#include <cassert>

// DX12 后端（里程碑A：UI 出图链路）：header-only 实现，仅需 include 路径，
// d3d12/dxgi/d3dcompiler 符号经 mylib_rhi 传递依赖与 #pragma comment 在 exe 解析
#ifdef _WIN32
#include "../../include/rhi/directx12/dx12_device.h"
#include "../../include/rhi/directx12/dx12_command.h"
#include "../../include/rhi/directx12/dx12_resources.h"
#endif

#include <cmath>
#include <algorithm>
#include <cstring>

// PIMPL：OpenGL 渲染状态（避免公有头暴露 GL 类型）
struct ui::ui_renderer_opengl_state {
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ibo = 0;
    GLuint shader_program = 0;
    GLuint current_texture = 0;  // 当前绑定的纹理
    GLuint white_texture = 0;    // 1x1 白色纹理
};

namespace ui {

// T4/F1 同线程自证（C8）：UI 渲染链路由窗口线程（GL context owner）驱动，本文件
// 下列裸 GL 调用（初始化/帧边界/批处理提交/着色器与缓冲创建）与 owner 同线程，
// 调用结构保持不变。只在开启执行器且有 owner 时断言；关闭态（RHI_GL_SUBMIT_EXECUTOR=0）
// 或无 owner 时不断言，保持旧路径逐位一致（C3）。
static void assert_ui_gl_owner_thread() {
    auto& ex = rhi::opengl::gl_submit_executor::instance();
    if (ex.enabled() && ex.has_owner() && !ex.is_owner_thread()) {
        print(MES::_err, "<UI_RHI> F1 契约破坏：UI 渲染入口不在 GL owner 线程");
        assert(false && "UI GL 入口必须运行在 GL owner 线程");
    }
}

    // 从 ui_texture 提取底层 rhi::texture（RHI 路径创建的纹理才有；纯 GL 纹理返回 nullptr）。
    // 覆盖 rhi_ui_texture / rhi_backed_ui_texture / atlas_texture（字形图集）三种实现。
    static rhi::texture* rhi_texture_from_ui(ui_texture* tex) {
        if (!tex) return nullptr;
        if (auto* r = dynamic_cast<rhi_ui_texture*>(tex)) return r->get_rhi_texture();
        if (auto* b = dynamic_cast<rhi_backed_ui_texture*>(tex)) return b->get_rhi_texture();
        if (auto* a = dynamic_cast<atlas_texture*>(tex)) return a->get_rhi_texture();
        return nullptr;
    }

    // ============================================================
    // 构造/析构（必须在 .cpp 定义，PIMPL 需要完整类型）
    // ============================================================
    rhi_ui_renderer::rhi_ui_renderer()
        : m_current_width(0), m_current_height(0),
          m_draw_call_count(0), m_vertex_count(0),
          m_in_batch(false) {
        for (int i = 0; i < 16; ++i) m_projection[i] = 0.0f;
    }

    rhi_ui_renderer::~rhi_ui_renderer() {
        shutdown();
    }

    // ============================================================
    // 初始化与资源管理
    // ============================================================

    bool rhi_ui_renderer::initialize(int width, int height) {
        assert_ui_gl_owner_thread();  // F1：GL 初始化段与 owner 同线程
        // 创建 PIMPL OpenGL 状态
        m_gl_state = std::make_unique<ui_renderer_opengl_state>();

        m_current_width = width;
        m_current_height = height;

        if (!create_shader_program()) {
            return false;
        }

        create_buffers();

        m_projection[0] = 2.0f / width;
        m_projection[1] = 0.0f;
        m_projection[2] = 0.0f;
        m_projection[3] = 0.0f;

        m_projection[4] = 0.0f;
        m_projection[5] = -2.0f / height;
        m_projection[6] = 0.0f;
        m_projection[7] = 0.0f;

        m_projection[8] = 0.0f;
        m_projection[9] = 0.0f;
        m_projection[10] = -1.0f;
        m_projection[11] = 0.0f;

        m_projection[12] = -1.0f;
        m_projection[13] = 1.0f;
        m_projection[14] = 0.0f;
        m_projection[15] = 1.0f;

        glViewport(0, 0, width, height);

        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        // 初始化 SDF 着色器（可选，失败不影响基础渲染）
        create_sdf_shader();

        return true;
    }

    // Phase 4a: RHI 设备感知初始化（后端无关，逐步替代直接 GL 调用）
    bool rhi_ui_renderer::initialize(int width, int height, rhi::device* device) {
        assert_ui_gl_owner_thread();  // F1：GL 初始化段与 owner 同线程（RHI 感知入口）
        m_rhi_device = device;
        if (!device) {
            // 无 device：等价于传统直接 GL 路径（OpenGL 适配器使用）
            return initialize(width, height);
        }

        // 有 device：进入 RHI-only 模式。此后本渲染器不得触碰任何裸 GL 调用
        // （DX 窗口无当前 GL 上下文，触碰即访问违例）。
        m_rhi_only_mode = true;
        m_current_width = width;
        m_current_height = height;
        // 正交投影（屏幕像素 → NDC）
        // RHI-only 模式一定是 DX12（OpenGL 走 GL 路径，不进此函数）
        // DX12：Y 轴向下，不需要翻转（+2/height, -1 平移）
        m_projection[0] = 2.0f / width;
        m_projection[5] = 2.0f / height;
        m_projection[10] = -1.0f;
        m_projection[12] = -1.0f;
        m_projection[13] = -1.0f;

        // 仅初始化 RHI 资源（按后端选 GLSL/HLSL 源码编译）；失败即返回 false，
        // 由适配器干净回退，绝不 fallthrough 到 GL 初始化。
        if (!initialize_rhi_resources()) {
            m_rhi_only_mode = false;
            m_rhi_device = nullptr;
            return false;
        }
        print(MES::_inf, "<RHI_Renderer> RHI-only 模式初始化成功, "
              "proj[0,5,12,13]=" + std::to_string(m_projection[0]) + "," +
              std::to_string(m_projection[5]) + "," + std::to_string(m_projection[12]) + "," +
              std::to_string(m_projection[13]));
        return true;
    }

    // Phase 4c: 初始化 RHI 资源（着色器、管线、缓冲区、命令池）
    bool rhi_ui_renderer::initialize_rhi_resources() {
        if (!m_rhi_device) return false;

        // 按后端选择着色器源码与编译方式（ui_main_shader.h 单一真源）：
        //   - GL/RHI：组合源码，gl_shader::parse 按 #vertex/#fragment 标记切分阶段
        //   - DX12  ：原生 HLSL，VS/PS 分别编译（entry 固定 "main"），不经 GLSL→HLSL 翻译
        const bool is_dx = (m_rhi_device->get_backend_type() == rhi::backend_type::directx12);

        try {
            // 1. 创建着色器
            if (is_dx) {
                m_rhi_res.vertex_shader   = m_rhi_device->create_shader(rhi_shaders::k_ui_main_vs_hlsl, "main");
                m_rhi_res.fragment_shader = m_rhi_device->create_shader(rhi_shaders::k_ui_main_fs_hlsl, "main");
                if (!m_rhi_res.vertex_shader || !m_rhi_res.fragment_shader) {
                    print(MES::_err, "<RHI_Renderer> DX12 着色器编译失败");
                    return false;
                }
            } else {
                // gl_shader::parse_shader_code() 会从组合源码中检测各着色器阶段
                m_rhi_res.vertex_shader = m_rhi_device->create_shader(rhi_shaders::ui_main_combined_glsl(), "main");
                if (!m_rhi_res.vertex_shader) {
                    print(MES::_err, "<RHI_Renderer> GL 着色器编译失败");
                    return false;
                }
            }

            // 2. 创建渲染通道（UI 渲染输出为 RGBA8）
            rhi::render_pass_create_info rp_info;
            rp_info.attachments.push_back({});
            rp_info.attachments[0].format = rhi::texture_format::r8g8b8a8_unorm;
            rp_info.attachments[0].color_load_op = rhi::load_op::load;
            rp_info.attachments[0].color_store_op = rhi::store_op::store;
            m_rhi_res.render_pass = m_rhi_device->create_render_pass(rp_info);

            // 3. 创建管线布局
            m_rhi_res.pipeline_layout = m_rhi_device->create_pipeline_layout();

            // 4. 创建图形管线
            rhi::graphics_pipeline_create_info pipeline_info;
            pipeline_info.name = "ui_shader";

            // 顶点输入状态
            pipeline_info.vertex_input.bindings.push_back({0, sizeof(rhi_ui_vertex), false});
            pipeline_info.vertex_input.attributes.push_back({0, 0, rhi::vertex_format::float32x2, offsetof(rhi_ui_vertex, x)});
            pipeline_info.vertex_input.attributes.push_back({1, 0, rhi::vertex_format::float32x2, offsetof(rhi_ui_vertex, u)});
            // 顶点色为归一化 RGBA8（unorm8x4）：DX 输入布局据此生成 R8G8B8A8_UNORM；
            // GL 路径由手工 VAO 设置（add_vertex_attribute），不受此声明影响
            pipeline_info.vertex_input.attributes.push_back({2, 0, rhi::vertex_format::unorm8x4, offsetof(rhi_ui_vertex, r)});

            // 输入装配（三角形列表）
            pipeline_info.input_assembly.topology = rhi::primitive_topology::triangle_list;

            // 视口（在绘制时动态设置）
            pipeline_info.viewport_state = {0, 0, 800, 600, 0, 1};

            // 光栅化状态（无背面剔除、无深度测试）
            pipeline_info.rasterization.cull_mode_ = rhi::cull_mode::none;
            pipeline_info.rasterization.front_face_ = rhi::front_face::counter_clockwise;
            pipeline_info.rasterization.polygon_mode_ = rhi::polygon_mode::fill;
            pipeline_info.rasterization.line_width = 1.0f;

            // 多重采样（关闭）
            pipeline_info.multisample.rasterization_samples = 1;

            // 深度模板（深度测试和写入关闭）
            pipeline_info.depth_stencil.depth_test_enable = false;
            pipeline_info.depth_stencil.depth_write_enable = false;

            // 混合状态（alpha 混合）
            rhi::color_blend_attachment_state blend_attachment;
            blend_attachment.blend_enable = true;
            blend_attachment.src_color_blend_factor = rhi::blend_factor::src_alpha;
            blend_attachment.dst_color_blend_factor = rhi::blend_factor::one_minus_src_alpha;
            blend_attachment.color_blend_op = rhi::blend_op::add;
            blend_attachment.src_alpha_blend_factor = rhi::blend_factor::one;
            blend_attachment.dst_alpha_blend_factor = rhi::blend_factor::one_minus_src_alpha;
            blend_attachment.alpha_blend_op = rhi::blend_op::add;
            blend_attachment.color_write_mask = static_cast<uint8_t>(rhi::color_component_flag::r) |
                                               static_cast<uint8_t>(rhi::color_component_flag::g) |
                                               static_cast<uint8_t>(rhi::color_component_flag::b) |
                                               static_cast<uint8_t>(rhi::color_component_flag::a);
            pipeline_info.color_blend.attachments.push_back(blend_attachment);

            // 渲染目标格式
            pipeline_info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);

            m_rhi_res.pipeline = m_rhi_device->create_graphics_pipeline(
                pipeline_info,
                m_rhi_res.vertex_shader.get(),
                is_dx ? m_rhi_res.fragment_shader.get() : nullptr,  // GL：fragment 已含于组合源码；DX：独立 PS
                m_rhi_res.pipeline_layout.get(),
                m_rhi_res.render_pass.get()
            );

            if (!m_rhi_res.pipeline) {
                print(MES::_err, "<RHI_Renderer> 创建图形管线失败");
                return false;
            }

            // 配置 VAO 顶点属性（当前仅 OpenGL 后端支持，通过 concrete 类型操作）
            // 当 RHI 后端切换为非 OpenGL 时，vertex_input_state 会由 create_graphics_pipeline 处理
            auto* gl_pipe = dynamic_cast<rhi::opengl::gl_graphics_pipeline*>(m_rhi_res.pipeline.get());
            if (gl_pipe) {
                gl_pipe->create_internal_vao();
                const size_t stride = sizeof(rhi_ui_vertex);
                gl_pipe->add_vertex_attribute(0, 2, stride, offsetof(rhi_ui_vertex, x), GL_FLOAT);
                gl_pipe->add_vertex_attribute(1, 2, stride, offsetof(rhi_ui_vertex, u), GL_FLOAT);
                gl_pipe->add_vertex_attribute(2, 4, stride, offsetof(rhi_ui_vertex, r), GL_UNSIGNED_BYTE);
            }

            // 5. 创建顶点/索引缓冲区
            const size_t vertex_buf_size = 65536 * sizeof(rhi_ui_vertex);
            const size_t index_buf_size = 196608 * sizeof(uint32_t);

            m_rhi_res.vertex_buffer = m_rhi_device->create_buffer(
                vertex_buf_size,
                rhi::buffer_type::vertex,
                rhi::buffer_usage::vertex_buffer,
                rhi::memory_property::host_visible
            );

            m_rhi_res.index_buffer = m_rhi_device->create_buffer(
                index_buf_size,
                rhi::buffer_type::index,
                rhi::buffer_usage::index_buffer,
                rhi::memory_property::host_visible
            );

            if (!m_rhi_res.vertex_buffer || !m_rhi_res.index_buffer) {
                print(MES::_err, "<RHI_Renderer> 创建缓冲区失败");
                return false;
            }

            // 6. 创建命令池和命令缓冲区
            m_rhi_res.command_pool = m_rhi_device->create_command_pool();
            if (m_rhi_res.command_pool) {
                m_rhi_res.command_buffer = m_rhi_res.command_pool->create_command_buffer();
            }

            if (!m_rhi_res.command_buffer) {
                print(MES::_err, "<RHI_Renderer> 创建命令缓冲区失败");
                return false;
            }

            // 7. DX12：创建 1x1 白色纹理（无纹理模式矩形/渐变/圆角采样）并注册句柄
            if (is_dx) {
                rhi::extents3d white_ext = {1, 1, 1};
                m_dx_white_tex = m_rhi_device->create_texture(
                    rhi::texture_type::texture_2d,
                    rhi::texture_format::r8g8b8a8_unorm,
                    white_ext, 1, 1,
                    rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst);
                if (!m_dx_white_tex) {
                    print(MES::_err, "<RHI_Renderer> DX12 白色纹理创建失败");
                    return false;
                }
                static const uint8_t k_white_pixel[4] = {255, 255, 255, 255};
                m_dx_white_tex->upload_data(k_white_pixel);
                register_dx_texture(m_dx_white_tex.get());
                print(MES::_inf, "<RHI_Renderer> DX12 白色纹理就绪");
            }

            m_rhi_res.valid = true;
            print(MES::_inf, "<RHI_Renderer> RHI 资源初始化成功");
            return true;

        } catch (const std::exception& e) {
            print(MES::_err, std::string("<RHI_Renderer> RHI 资源初始化异常: ") + e.what());
            m_rhi_res = rhi_rendering_resources{};  // 重置
            return false;
        }
    }

    void rhi_ui_renderer::shutdown() {
        assert_ui_gl_owner_thread();  // F1：GL 资源删除与 owner 同线程
        // 清理 OpenGL 传统资源
        if (m_gl_state) {
            if (m_gl_state->vao != 0) {
                glDeleteVertexArrays(1, &m_gl_state->vao);
            }
            if (m_gl_state->vbo != 0) {
                glDeleteBuffers(1, &m_gl_state->vbo);
            }
            if (m_gl_state->ibo != 0) {
                glDeleteBuffers(1, &m_gl_state->ibo);
            }
            if (m_gl_state->shader_program != 0) {
                glDeleteProgram(m_gl_state->shader_program);
            }
            if (m_gl_state->white_texture != 0) {
                glDeleteTextures(1, &m_gl_state->white_texture);
            }
            m_gl_state.reset();
        }

        // Phase 4c: 清理 RHI 资源（按依赖顺序逆序清理）
        // DX 白纹理先于 command_buffer 释放会触发 SRV 堆析构顺序问题；
        // 白纹理由 device 的 dx12_context 支撑，随本渲染器析构早于 device，安全。
        m_dx_white_tex.reset();
        m_dx_tex_registry.clear();
        m_dx_current_tex = nullptr;
        m_rhi_res.command_buffer.reset();
        m_rhi_res.command_pool.reset();
        m_rhi_res.index_buffer.reset();
        m_rhi_res.vertex_buffer.reset();
        m_rhi_res.pipeline.reset();
        m_rhi_res.pipeline_layout.reset();
        m_rhi_res.render_pass.reset();
        m_rhi_res.fragment_shader.reset();
        m_rhi_res.vertex_shader.reset();
        m_rhi_res.valid = false;
        m_rhi_device = nullptr;

        // 清理 SDF 着色器（GL 专属程序对象；RHI-only 模式下从未创建，恒 0）
        if (!m_rhi_only_mode) {
            if (m_sdf_shader_program != 0) {
                glDeleteProgram(m_sdf_shader_program);
                m_sdf_shader_program = 0;
                m_sdf_shader_valid = false;
            }
            if (m_sdf_text_shader != 0) {
                glDeleteProgram(m_sdf_text_shader);
                m_sdf_text_shader = 0;
                m_sdf_text_shader_valid = false;
            }
        }
    }

    void rhi_ui_renderer::resize(int width, int height) {
        assert_ui_gl_owner_thread();  // F1：viewport 裸 GL 调用与 owner 同线程
        m_current_width = width;
        m_current_height = height;

        m_projection[0] = 2.0f / width;
        // DX12 Y 轴向下（正值），OpenGL Y 轴向上（负值）
        m_projection[5] = m_rhi_only_mode ? (2.0f / height) : (-2.0f / height);
        m_projection[13] = m_rhi_only_mode ? -1.0f : 1.0f;

        print(MES::_log, "<RHI_Renderer> resize: " + std::to_string(width) + "x" +
              std::to_string(height) + " rhi_only=" + std::to_string(static_cast<int>(m_rhi_only_mode)) +
              " proj5=" + std::to_string(m_projection[5]));

        if (!m_rhi_only_mode) {
            glViewport(0, 0, width, height);
        }
    }

    // ============================================================
    // 帧管理
    // ============================================================

    void rhi_ui_renderer::begin_frame() {
        assert_ui_gl_owner_thread();  // F1：帧起始 GL 状态设置与 owner 同线程
        m_draw_call_count = 0;
        m_vertex_count = 0;
        m_vertices.clear();
        m_indices.clear();
        if (m_gl_state) {
            m_gl_state->current_texture = 0;
        }

        if (m_rhi_only_mode) {
            // DX/RHI 无 GL 上下文：重置 DX 批次纹理跟踪与本帧清色标志
            m_dx_current_tex = nullptr;
            m_dx_frame_cleared = false;
            m_dx_cmd_recording = false;   // 统一提交模式：新帧重新开始
            return;  // 跳过所有 GL 状态设置
        }
        // 修复：GL 上下文已 make_current（opengl_window_adapter::begin_frame 在本方法前
        // make_current），在此按窗口最新尺寸设置视口。此前仅在 resize() 里设置，而 resize
        // 被调用时 GL 上下文往往非当前，glViewport 无效 ⇒ 窗口缩放/最大化后内容缩小并偏移
        // （投影 2/nw 已更新但视口停留在旧尺寸）。
        glViewport(0, 0, m_current_width, m_current_height);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }

    void rhi_ui_renderer::end_frame() {
        assert_ui_gl_owner_thread();  // F1：帧末 GL 错误取走与 owner 同线程
        if (m_rhi_only_mode) {
            /*print(MES::_inf, "<RHI_Renderer> end_frame: 总顶点=" +
                  std::to_string(m_vertex_count) + " drawCalls=" +
                  std::to_string(m_draw_call_count));*/
        }
        if (m_vertices.empty()) {
            return;
        }

        // 刷新最后一批
        flush_batch();

        if (m_rhi_res.valid) {
            // Phase 4d: RHI 路径不需要 OpenGL 状态清理
            return;
        }

        // RHI-only 模式（含资源未就绪的异常路径）：无 GL 上下文，禁止裸 GL
        if (m_rhi_only_mode) {
            return;
        }

        // 检查 OpenGL 错误
        GLenum gl_err = glGetError();
        if (gl_err != GL_NO_ERROR) {
            print(MES::_err, "<RHI_Renderer> end_frame OpenGL 错误: " + std::to_string(gl_err));
        }

        // 清理 OpenGL 状态，解绑纹理
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindVertexArray(0);
        glUseProgram(0);
    }

    void rhi_ui_renderer::clear(const color& c) {
        // RHI-only（DX12）模式无 GL 上下文：清屏改由 flush_batch_rhi 的
        // begin_ui_render_pass 用 m_dx_clear_color 完成，此处空操作。
        if (m_rhi_only_mode) {
            set_clear_color(c);
            return;
        }
        glClearColor(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    // DX12 清屏色更新（GL 路径忽略）
    void rhi_ui_renderer::set_clear_color(const color& c) {
        m_dx_clear_color[0] = c.r / 255.0f;
        m_dx_clear_color[1] = c.g / 255.0f;
        m_dx_clear_color[2] = c.b / 255.0f;
        m_dx_clear_color[3] = c.a / 255.0f;
    }

    // ============================================================
    // 混合模式
    // ============================================================

    void rhi_ui_renderer::set_blend_mode(blend_mode mode) {
        // RHI-only（DX12）模式：混合状态在 PSO 创建时预设（alpha 混合），
        // 无 GL 上下文可切换，空操作。
        if (m_rhi_only_mode) return;
        switch (mode) {
            case blend_mode::none:
                glDisable(GL_BLEND);
                break;
            case blend_mode::alpha:
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                break;
            case blend_mode::additive:
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                break;
            case blend_mode::multiply:
                glEnable(GL_BLEND);
                glBlendFunc(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA);
                break;
        }
    }

    // ============================================================
    // 绘制基本图形
    // ============================================================

    void rhi_ui_renderer::draw_rect(const rect& r, const color& fill, const color& border, int border_width) {
        static bool s_rect_logged = false;
        if (!s_rect_logged && m_rhi_only_mode && fill.a > 0) {
            s_rect_logged = true;
            print(MES::_inf, "<RHI_Renderer> draw_rect 首次: rect=" +
                  std::to_string(r.x) + "," + std::to_string(r.y) + "," +
                  std::to_string(r.width) + "x" + std::to_string(r.height) +
                  " fill=" + std::to_string(static_cast<int>(fill.r)) + "," +
                  std::to_string(static_cast<int>(fill.g)) + "," +
                  std::to_string(static_cast<int>(fill.b)) + "," +
                  std::to_string(static_cast<int>(fill.a)));
        }
        if (fill.a > 0) {
            add_rect_quad(r, fill);
        }
        if (border.a > 0 && border_width > 0) {
            int bw = border_width;
            add_rect_quad({r.x, r.y, r.width, bw}, border);
            add_rect_quad({r.x, r.y + r.height - bw, r.width, bw}, border);
            add_rect_quad({r.x, r.y, bw, r.height}, border);
            add_rect_quad({r.x + r.width - bw, r.y, bw, r.height}, border);
        }
    }

    void rhi_ui_renderer::draw_text(const std::string& text, const point& p, ui_font* font, const color& c) {
        if (text.empty()) return;

        if (m_rhi_only_mode) {
            print(MES::_inf, "<RHI_Renderer> draw_text color=" +
                  std::to_string(static_cast<int>(c.r)) + "," +
                  std::to_string(static_cast<int>(c.g)) + "," +
                  std::to_string(static_cast<int>(c.b)) + "," +
                  std::to_string(static_cast<int>(c.a)) + " len=" +
                  std::to_string(text.size()));
        }

        if (font) {
            // 检查是否为 SDF 字体（通过 rhi_ui_font_impl 的 SDF 模式判断）
            auto* font_impl = dynamic_cast<class rhi_ui_font_impl*>(font);
            bool use_sdf = (font_impl && font_impl->get_sdf_mode() && m_sdf_text_shader_valid);

            if (use_sdf) {
                // SDF 文本渲染路径
                // 刷新当前批次
                if (!m_vertices.empty()) {
                    flush_batch();
                }

                glUseProgram(m_sdf_text_shader);
                glUniformMatrix4fv(static_cast<GLint>(m_sdf_text_projection_loc), 1, GL_FALSE, m_projection);
                glUniform1i(static_cast<GLint>(m_sdf_text_texture_loc), 0);
                // SDF 缩放因子：控制文本粗细/清晰度
                float sdf_scale = 0.15f;
                glUniform1f(static_cast<GLint>(m_sdf_text_scale_loc), sdf_scale);

                // p 为文本顶部（与 SDL2 后端语义一致）；stbtt 的 y_offset 是相对
                // 基线的偏移（字形在基线上方时为负），先下移 ascent 得到基线再叠加，
                // 否则整体上飘约一个 ascent（文本飘到控件外）。
                int x = p.x;
                int y = p.y + font->get_ascent();
                
                // DX12 模式下输出文本基线信息（仅首次）
                if (m_rhi_only_mode) {
                    static bool logged = false;
                    if (!logged) {
                        print(MES::_inf, "<RHI_Renderer> DX12 文本基线: y=" + 
                              std::to_string(y) + " ascent=" + std::to_string(font->get_ascent()));
                        logged = true;
                    }
                }

                size_t index = 0;
                while (index < text.length()) {
                    char32_t codepoint = utf8_decode_next(text, index);
                    if (codepoint == 0) break;

                    ui_glyph glyph;
                    if (font->get_glyph(codepoint, glyph)) {
                        if (glyph.texture && glyph.use_atlas_uv) {
                            rect glyph_rect = {x + glyph.x_offset, y + glyph.y_offset, glyph.width, glyph.height};

                            // 绑定图集纹理
                            void* native_handle = get_texture_native_handle(glyph.texture.get());
                            if (native_handle) {
                                GLuint tex_id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(native_handle));
                                glActiveTexture(GL_TEXTURE0);
                                glBindTexture(GL_TEXTURE_2D, tex_id);
                            }

                            // 设置颜色 uniform
                            glUniform4f(static_cast<GLint>(m_sdf_text_color_loc),
                                        c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f);

                            // 计算 src rect
                            rect src_rect;
                            src_rect.x = static_cast<int>(glyph.uv_u0 * glyph.texture->get_width());
                            src_rect.y = static_cast<int>(glyph.uv_v0 * glyph.texture->get_height());
                            src_rect.width = static_cast<int>((glyph.uv_u1 - glyph.uv_u0) * glyph.texture->get_width());
                            src_rect.height = static_cast<int>((glyph.uv_v1 - glyph.uv_v0) * glyph.texture->get_height());

                            // 构建四边形顶点（纹理坐标使用 src_rect 区域）
                            float tex_w = static_cast<float>(glyph.texture->get_width());
                            float tex_h = static_cast<float>(glyph.texture->get_height());
                            float u0 = static_cast<float>(src_rect.x) / tex_w;
                            float v0 = static_cast<float>(src_rect.y) / tex_h;
                            float u1 = static_cast<float>(src_rect.x + src_rect.width) / tex_w;
                            float v1 = static_cast<float>(src_rect.y + src_rect.height) / tex_h;

                            struct sdf_text_vert { float x, y, u, v; uint8_t r, g, b, a; };
                            sdf_text_vert verts[4] = {
                                {static_cast<float>(glyph_rect.x), static_cast<float>(glyph_rect.y), u0, v0, 255, 255, 255, 255},
                                {static_cast<float>(glyph_rect.x + glyph_rect.width), static_cast<float>(glyph_rect.y), u1, v0, 255, 255, 255, 255},
                                {static_cast<float>(glyph_rect.x + glyph_rect.width), static_cast<float>(glyph_rect.y + glyph_rect.height), u1, v1, 255, 255, 255, 255},
                                {static_cast<float>(glyph_rect.x), static_cast<float>(glyph_rect.y + glyph_rect.height), u0, v1, 255, 255, 255, 255}
                            };
                            uint32_t indices[6] = {0, 1, 2, 0, 2, 3};

                            glBindVertexArray(m_gl_state->vao);
                            glBindBuffer(GL_ARRAY_BUFFER, m_gl_state->vbo);
                            glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STREAM_DRAW);
                            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_gl_state->ibo);
                            glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STREAM_DRAW);

                            glEnableVertexAttribArray(0);
                            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(sdf_text_vert),
                                                 reinterpret_cast<void*>(offsetof(sdf_text_vert, x)));
                            glEnableVertexAttribArray(1);
                            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(sdf_text_vert),
                                                 reinterpret_cast<void*>(offsetof(sdf_text_vert, u)));
                            glEnableVertexAttribArray(2);
                            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(sdf_text_vert),
                                                 reinterpret_cast<void*>(offsetof(sdf_text_vert, r)));

                            glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
                            glBindVertexArray(0);

                            m_draw_call_count++;
                            m_vertex_count += 4;
                        }
                        x += static_cast<int>(glyph.advance_x);
                    }
                }

                // 恢复标准着色器
                glUseProgram(m_gl_state->shader_program);
                return;
            }

            // 标准文本渲染路径
            // p 为文本顶部（与 SDL2 后端语义一致）；stbtt 的 y_offset 是相对
            // 基线的偏移（字形在基线上方时为负），先下移 ascent 得到基线再叠加，
            // 否则整体上飘约一个 ascent（文本飘到控件外）。
            static bool s_dt_logged = false;
            if (!s_dt_logged && m_rhi_only_mode) {
                s_dt_logged = true;
                print(MES::_inf, "<RHI_Renderer> draw_text 首次: len=" +
                      std::to_string(text.size()) + " font=" +
                      std::to_string(static_cast<int>(font != nullptr)));
            }
            int x = p.x;
            int y = p.y + font->get_ascent();

            // 使用 UTF-8 解码正确处理多字节字符
            size_t index = 0;
            while (index < text.length()) {
                char32_t codepoint = utf8_decode_next(text, index);
                if (codepoint == 0) break;

                ui_glyph glyph;
                static bool s_dt_glyph_logged = false;
                if (font->get_glyph(codepoint, glyph)) {
                    if (!s_dt_glyph_logged && m_rhi_only_mode) {
                        s_dt_glyph_logged = true;
                        print(MES::_inf, "<RHI_Renderer> draw_text get_glyph: tex=" +
                              std::to_string(static_cast<int>(glyph.texture != nullptr)) +
                              " atlasUV=" + std::to_string(static_cast<int>(glyph.use_atlas_uv)) +
                              " w=" + std::to_string(glyph.width));
                    }
                    if (glyph.texture) {
                        rect glyph_rect = {x + glyph.x_offset, y + glyph.y_offset, glyph.width, glyph.height};

                        if (glyph.use_atlas_uv) {
                            // 使用图集UV坐标绘制子区域
                            // 计算src rect（像素坐标）
                            rect src_rect;
                            src_rect.x = static_cast<int>(glyph.uv_u0 * glyph.texture->get_width());
                            src_rect.y = static_cast<int>(glyph.uv_v0 * glyph.texture->get_height());
                            src_rect.width = static_cast<int>((glyph.uv_u1 - glyph.uv_u0) * glyph.texture->get_width());
                            src_rect.height = static_cast<int>((glyph.uv_v1 - glyph.uv_v0) * glyph.texture->get_height());
                            draw_texture(glyph.texture.get(), glyph_rect, &src_rect, c);
                        } else {
                            draw_texture(glyph.texture.get(), glyph_rect, nullptr, c);
                        }
                    }
                    x += static_cast<int>(glyph.advance_x);
                }
            }
        } else {
            // 无字体时，使用 UTF-8 解码计算字符数
            int x = p.x;
            int y = p.y;
            int char_width = 8;
            int char_height = 16;
            
            size_t index = 0;
            int char_count = 0;
            while (index < text.length()) {
                char32_t codepoint = utf8_decode_next(text, index);
                if (codepoint == 0) break;
                
                rect char_rect = {x + char_count * char_width, y, char_width - 1, char_height};
                add_rect_quad(char_rect, c);
                char_count++;
            }
        }
    }

    void rhi_ui_renderer::draw_texture(ui_texture* tex, const rect& dest, const rect* src, const color& tint) {
        if (!tex) return;

        void* native_handle = get_texture_native_handle(tex);
        if (!native_handle) return;
        // DX 模式：注册纹理句柄，供 flush 时查表绑定 SRV（幂等）
        if (m_rhi_only_mode) {
            register_dx_texture(rhi_texture_from_ui(tex));
        }
        GLuint tex_id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(native_handle));

        if (src) {
            // 根据 src 区域计算 UV 坐标
            float tex_w = static_cast<float>(tex->get_width());
            float tex_h = static_cast<float>(tex->get_height());
            if (tex_w > 0.0f && tex_h > 0.0f) {
                float u0 = static_cast<float>(src->x) / tex_w;
                float v0 = static_cast<float>(src->y) / tex_h;
                float u1 = static_cast<float>(src->x + src->width) / tex_w;
                float v1 = static_cast<float>(src->y + src->height) / tex_h;
                add_textured_quad(dest, native_handle, tint, u0, v0, u1, v1);
                return;
            }
        }

        add_textured_quad(dest, native_handle, tint);
    }

    void rhi_ui_renderer::draw_image(ui_texture* tex, const rect& dest, ui_scale_mode mode, float angle, const color& tint) {
        if (!tex) return;

        void* native_handle = get_texture_native_handle(tex);
        if (!native_handle) return;
        // DX 模式：把纹理注册进句柄注册表，供 flush 时查表绑定 SRV（幂等）
        if (m_rhi_only_mode) {
            register_dx_texture(rhi_texture_from_ui(tex));
        }
        GLuint tex_id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(native_handle));

        if (angle != 0.0f) {
            // 旋转绘制
            float cx = dest.x + dest.width / 2.0f;
            float cy = dest.y + dest.height / 2.0f;
            float rad = angle * 3.14159265f / 180.0f;
            float cos_a = std::cos(rad);
            float sin_a = std::sin(rad);

            float hw = dest.width / 2.0f;
            float hh = dest.height / 2.0f;

            float corners[4][2] = {
                {-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}
            };

            float uvs[4][2] = {
                {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}
            };

            uint32_t base_index = static_cast<uint32_t>(m_vertices.size());

            for (int i = 0; i < 4; ++i) {
                float rx = corners[i][0] * cos_a - corners[i][1] * sin_a;
                float ry = corners[i][0] * sin_a + corners[i][1] * cos_a;
                m_vertices.push_back({cx + rx, cy + ry, uvs[i][0], uvs[i][1],
                                     tint.r, tint.g, tint.b, tint.a});
            }

            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 1);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index);
            m_indices.push_back(base_index + 2);
            m_indices.push_back(base_index + 3);

            if (m_gl_state) {
                m_gl_state->current_texture = tex_id;
            } else {
                m_dx_current_tex = native_handle;  // RHI-only（DX）批次纹理跟踪
            }
            return;
        }

        rect actual_dest = dest;
        if (mode != ui_scale_mode::stretch && tex->get_width() > 0 && tex->get_height() > 0) {
            float tex_aspect = static_cast<float>(tex->get_width()) / tex->get_height();
            float dest_aspect = static_cast<float>(dest.width) / dest.height;

            if (mode == ui_scale_mode::fit) {
                if (tex_aspect > dest_aspect) {
                    int new_height = static_cast<int>(dest.width / tex_aspect);
                    actual_dest.y += (dest.height - new_height) / 2;
                    actual_dest.height = new_height;
                } else {
                    int new_width = static_cast<int>(dest.height * tex_aspect);
                    actual_dest.x += (dest.width - new_width) / 2;
                    actual_dest.width = new_width;
                }
            } else if (mode == ui_scale_mode::fill) {
                if (tex_aspect < dest_aspect) {
                    int new_height = static_cast<int>(dest.width / tex_aspect);
                    actual_dest.y += (dest.height - new_height) / 2;
                    actual_dest.height = new_height;
                } else {
                    int new_width = static_cast<int>(dest.height * tex_aspect);
                    actual_dest.x += (dest.width - new_width) / 2;
                    actual_dest.width = new_width;
                }
            } else if (mode == ui_scale_mode::center) {
                int new_width = (std::min)(dest.width, tex->get_width());
                int new_height = (std::min)(dest.height, tex->get_height());
                actual_dest.x += (dest.width - new_width) / 2;
                actual_dest.y += (dest.height - new_height) / 2;
                actual_dest.width = new_width;
                actual_dest.height = new_height;
            }
        }

        add_textured_quad(actual_dest, native_handle, tint);
    }

    void rhi_ui_renderer::draw_line(const point& p1, const point& p2, const color& c, int width) {
        float dx = static_cast<float>(p2.x - p1.x);
        float dy = static_cast<float>(p2.y - p1.y);
        float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.001f) return;

        float thickness = static_cast<float>(width);
        float nx = -dy / len * thickness * 0.5f;
        float ny = dx / len * thickness * 0.5f;

        uint32_t base_index = static_cast<uint32_t>(m_vertices.size());

        m_vertices.push_back({static_cast<float>(p1.x) + nx, static_cast<float>(p1.y) + ny, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(p1.x) - nx, static_cast<float>(p1.y) - ny, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(p2.x) - nx, static_cast<float>(p2.y) - ny, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(p2.x) + nx, static_cast<float>(p2.y) + ny, 0.0f, 0.0f, c.r, c.g, c.b, c.a});

        m_indices.push_back(base_index);
        m_indices.push_back(base_index + 1);
        m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index);
        m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index + 3);
    }

    void rhi_ui_renderer::draw_circle(const point& center, int radius, const color& fill, const color& /*border*/) {
        // 根据半径动态计算分段数，保证视觉平滑度的同时控制性能
        int segments = (std::max)(8, (std::min)(64, radius * 2));
        if (segments < 3) segments = 3;

        uint32_t center_index = static_cast<uint32_t>(m_vertices.size());

        m_vertices.push_back({static_cast<float>(center.x), static_cast<float>(center.y), 0.0f, 0.0f, fill.r, fill.g, fill.b, fill.a});

        for (int i = 0; i <= segments; ++i) {
            float angle = 2.0f * 3.14159265f * i / segments;
            float x = static_cast<float>(center.x) + radius * std::cos(angle);
            float y = static_cast<float>(center.y) + radius * std::sin(angle);

            m_vertices.push_back({x, y, 0.0f, 0.0f, fill.r, fill.g, fill.b, fill.a});
        }

        for (int i = 0; i < segments; ++i) {
            m_indices.push_back(center_index);
            m_indices.push_back(center_index + 1 + i);
            m_indices.push_back(center_index + 2 + i);
        }
    }

    void rhi_ui_renderer::draw_rounded_rect(const rect& r, int radius, const color& fill,
        const color& border, int border_width) {
        // 限制半径
        int max_r = (std::min)(r.width, r.height) / 2;
        if (radius > max_r) radius = (std::max)(0, max_r);
        if (radius <= 0 || (fill.a == 0 && border.a == 0)) {
            draw_rect(r, fill, border, border_width);
            return;
        }

        // SDF 路径可用时使用 SDF 着色器（单 drawcall）
        if (m_sdf_shader_valid) {
            draw_sdf_rounded_rect(r, radius, fill, border, border_width);
            return;
        }

        // 降级：几何方案（不相交瓦片 + 4 个 1/4 圆盘）
        // 确保 white texture 模式（回退到 0，同 add_rect_quad 逻辑）
        if (m_gl_state) {
            if (m_gl_state->current_texture != 0 && !m_vertices.empty()) {
                flush_batch();
            }
            m_gl_state->current_texture = 0;
        } else {
            if (m_dx_current_tex != nullptr && !m_vertices.empty()) {
                flush_batch();
            }
            m_dx_current_tex = nullptr;
        }

        // 边框 + 填充：先用边框色铺满整个圆角矩形，再用填充色铺内缩一圈的圆角矩形。
        // 内缩块严格落在外轮廓内部（半径同步内缩 border_width），因此不存在旧实现
        // 「边框环与填充块互相覆盖、半透明时颜色被叠脏」的问题。
        if (border.a > 0 && border_width > 0) {
            add_rounded_rect_vertices(r, radius, border);
            rect inner = {r.x + border_width, r.y + border_width,
                          r.width - 2 * border_width, r.height - 2 * border_width};
            if (inner.width > 0 && inner.height > 0 && fill.a > 0) {
                int inner_r = (std::max)(0, radius - border_width);
                add_rounded_rect_vertices(inner, inner_r, fill);
            }
        } else if (fill.a > 0) {
            add_rounded_rect_vertices(r, radius, fill);
        }
    }

    void rhi_ui_renderer::draw_sdf_rounded_rect(const rect& r, int radius, const color& fill,
        const color& border, int border_width) {
        // RHI-only（DX12）模式：SDF 着色器未编译（m_sdf_shader_valid 恒 false），
        // 且本函数体为 GL 直绘路径，绝不可执行 ⇒ 显式守卫降级为几何方案
        if (!m_sdf_shader_valid || m_rhi_only_mode || r.width <= 0 || r.height <= 0) {
            // SDF 不可用，降级为几何方案
            draw_rounded_rect(r, radius, fill, border, border_width);
            return;
        }

        // 限制半径
        int max_r = (std::min)(r.width, r.height) / 2;
        if (radius > max_r) radius = (std::max)(0, max_r);
        if (radius <= 0) {
            draw_rect(r, fill, border, border_width);
            return;
        }

        // 刷新当前批次（切换着色器需要）
        if (!m_vertices.empty()) {
            flush_batch();
        }

        // 使用 SDF 着色器绘制单个四边形
        glUseProgram(m_sdf_shader_program);
        glUniformMatrix4fv(static_cast<GLint>(m_sdf_projection_loc), 1, GL_FALSE, m_projection);
        glUniform4f(static_cast<GLint>(m_sdf_rect_loc),
                    static_cast<float>(r.x), static_cast<float>(r.y),
                    static_cast<float>(r.width), static_cast<float>(r.height));
        glUniform1f(static_cast<GLint>(m_sdf_radius_loc), static_cast<float>(radius));
        glUniform4f(static_cast<GLint>(m_sdf_color_loc),
                    fill.r / 255.0f, fill.g / 255.0f, fill.b / 255.0f, fill.a / 255.0f);
        glUniform1f(static_cast<GLint>(m_sdf_border_width_loc), static_cast<float>(border_width));
        glUniform4f(static_cast<GLint>(m_sdf_border_color_loc),
                    border.r / 255.0f, border.g / 255.0f, border.b / 255.0f, border.a / 255.0f);

        // 绑定白色纹理（SDF 不需要纹理采样）
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_gl_state->white_texture);

        // 使用现有的 VAO/VBO 绘制一个四边形
        // 构建临时顶点数据
        struct sdf_vertex { float x, y, u, v; uint8_t r, g, b, a; };
        sdf_vertex verts[4] = {
            {static_cast<float>(r.x),          static_cast<float>(r.y),          0.0f, 0.0f, 255, 255, 255, 255},
            {static_cast<float>(r.x + r.width), static_cast<float>(r.y),          1.0f, 0.0f, 255, 255, 255, 255},
            {static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), 1.0f, 1.0f, 255, 255, 255, 255},
            {static_cast<float>(r.x),          static_cast<float>(r.y + r.height), 0.0f, 1.0f, 255, 255, 255, 255}
        };
        uint32_t indices[6] = {0, 1, 2, 0, 2, 3};

        glBindVertexArray(m_gl_state->vao);

        glBindBuffer(GL_ARRAY_BUFFER, m_gl_state->vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STREAM_DRAW);

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_gl_state->ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STREAM_DRAW);

        // 重新设置顶点属性（SDF 顶点格式：pos + texcoord + color）
        // 注意：SDF 顶点与标准顶点格式相同（rhi_ui_vertex），复用布局
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(sdf_vertex),
                             reinterpret_cast<void*>(offsetof(sdf_vertex, x)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(sdf_vertex),
                             reinterpret_cast<void*>(offsetof(sdf_vertex, u)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(sdf_vertex),
                             reinterpret_cast<void*>(offsetof(sdf_vertex, r)));

        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);

        glBindVertexArray(0);

        m_draw_call_count++;
        m_vertex_count += 4;

        // 恢复标准着色器
        glUseProgram(m_gl_state->shader_program);
    }

    void rhi_ui_renderer::draw_shadow(const rect& r, int elevation,
        const color& shadow_color, int offset_x, int offset_y) {
        if (elevation <= 0 || shadow_color.a == 0) return;
        if (elevation > 5) elevation = 5;

        static const float alpha_table[6][3] = {
            {0.00f, 0.00f, 0.00f}, {0.12f, 0.08f, 0.04f},
            {0.16f, 0.12f, 0.08f}, {0.19f, 0.15f, 0.10f},
            {0.22f, 0.18f, 0.12f}, {0.26f, 0.21f, 0.15f}
        };

        // 确保 white texture 模式
        if (m_gl_state) {
            if (m_gl_state->current_texture != 0 && !m_vertices.empty()) {
                flush_batch();
            }
            m_gl_state->current_texture = 0;
        } else {
            if (m_dx_current_tex != nullptr && !m_vertices.empty()) {
                flush_batch();
            }
            m_dx_current_tex = nullptr;
        }

        // ===== 阴影只画在矩形**外侧**（不再压内部）=====
        // 旧实现把每一层都画成与 r 同尺寸（只做整体偏移 offset+d）的圆角矩形，
        // 于是三层阴影整块盖在实体内部：弹层/面板填色被糊成偏暗的异色，
        // 调用方只好再补一次 draw_rect 把内部重新盖回来（dropdown 弹层的底衬即此）。
        // 修复：每层画成「外扩 grow 的外轮廓减去实体」的一圈环带（draw_shadow_ring），
        // 只落在实体外侧。grow = (base_spread - layer) + layer*(base_spread/2)：
        //   · elevation 1–2：各层 grow 相同（e=1 → 2px 两层，e=2 → 3px 三层，
        //     e=1 的 layer2 因 ring<=0 跳过）⇒ 落在**同一环带**内同带堆叠，
        //     带宽恒定、没有逐层外推，也没有带内渐变；
        //   · elevation 3–5：grow 逐层外推（e=3 → 4/5/6，e=4 → 5/6/7，
        //     e=5 → 6/8/10），每层都从实体边缘起画、越靠内叠加的层数越多
        //     （各层 alpha 递减）⇒ 由内到外逐层变淡。
        // （2026-11-29 修复轮 P3-d 更正：旧注释「内缩量按层递增、形成由内到外衰减的
        //   柔和边缘」与 elevation1–2 的实际行为不符。）
        const int base_spread = 1 + elevation;
        for (int layer = 0; layer < 3; layer++) {
            const float af = alpha_table[elevation][layer];
            if (af <= 0.0f) continue;
            const color lc = shadow_color.with_alpha(
                static_cast<uint8_t>(shadow_color.a * af));

            // ring 只是 grow 的中间量；环带实际从实体外缘向外延伸 grow 像素
            // （定宽由 grow 决定，见 draw_shadow_ring —— ring 本身不直接控制带宽）
            const int ring = base_spread - layer;
            if (ring <= 0) continue;
            const int grow = ring + layer * (base_spread / 2);

            draw_shadow_ring(r, grow, offset_x, offset_y, lc);
        }
    }

    // 阴影环带：外扩 grow 像素的圆角矩形，挖掉实体 r 与其内侧 —— 用 4 条边带
    // 拼出环带（不上覆盖测试，一次批次内完成，兼容 GL 与 DX 两条路径）。
    void rhi_ui_renderer::draw_shadow_ring(const rect& r, int grow,
                                           int offset_x, int offset_y, const color& c) {
        if (grow <= 0 || c.a == 0) return;
        if (r.width <= 0 || r.height <= 0) return;

        const int ox = offset_x, oy = offset_y;
        // 外轮廓（实体 + 阴影偏移 + 外扩）
        const rect outer(r.x + ox - grow, r.y + oy - grow,
                         r.width + 2 * grow, r.height + 2 * grow);
        // 被挖掉的内轮廓（实体 + 阴影偏移本身）
        const rect inner(r.x + ox, r.y + oy, r.width, r.height);

        // 上边带
        add_rect_quad(rect(outer.x, outer.y, outer.width, inner.y - outer.y), c);
        // 下边带
        add_rect_quad(rect(outer.x, inner.get_bottom(),
                           outer.width, outer.get_bottom() - inner.get_bottom()), c);
        // 左边带（夹在上/下边带之间，避免在四角重复叠加半透明）
        add_rect_quad(rect(outer.x, inner.y, inner.x - outer.x, inner.height), c);
        // 右边带
        add_rect_quad(rect(inner.get_right(), inner.y,
                           outer.get_right() - inner.get_right(), inner.height), c);
    }

    void rhi_ui_renderer::draw_gradient_rect(const rect& r,
        const color& top_left, const color& top_right,
        const color& bottom_left, const color& bottom_right) {
        if (r.width <= 0 || r.height <= 0) return;
        // 利用shader插值：四边形每顶点设不同颜色
        if (m_gl_state) {
            if (m_gl_state->current_texture != 0 && !m_vertices.empty()) {
                flush_batch();
            }
            m_gl_state->current_texture = 0;
        } else {
            if (m_dx_current_tex != nullptr && !m_vertices.empty()) {
                flush_batch();
            }
            m_dx_current_tex = nullptr;
        }
        add_gradient_quad(r, top_left, top_right, bottom_left, bottom_right);
    }

    void rhi_ui_renderer::draw_path(const std::vector<point>& points, const color& c, int width) {
        if (points.size() < 2) return;

        for (size_t i = 0; i < points.size() - 1; ++i) {
            draw_line(points[i], points[i + 1], c, width);
        }
    }

    // ============================================================
    // 批处理
    // ============================================================

    void rhi_ui_renderer::begin_batch() {
        m_in_batch = true;
    }

    void rhi_ui_renderer::end_batch() {
        m_in_batch = false;
        flush();
    }

    void rhi_ui_renderer::flush() {
        flush_batch();
    }

    // ============================================================
    // 裁剪
    // ============================================================

    void rhi_ui_renderer::push_scissor(const rect& r) {
        // ===== 缺陷 A 根因修复（scissor 必须**在记录期**生效）=====
        // 旧实现：push 后只调 apply_scissor，顶点继续攒批，flush 时才把「当前」
        // 裁剪一次性套到整批上。于是 push 之前已累积的顶点（典型：面板背景
        // quad、网格底色）会随 push 之后的 draw_text 一起被裁掉 —— 实测表现为
        // 属性树底部工具栏落在未绘制的清屏色上（深色带）、按钮像画在深底上。
        //
        // 修复：裁剪是**记录期**状态。切换裁剪前，先把在途顶点按「旧裁剪」
        // 提交出去；此后记录的顶点才归属新裁剪。这样每条绘制指令在进入缓冲时
        // 就已绑定其当时生效的裁剪，flush 的时机不再影响裁剪结果。
        const rect prev = m_scissor_stack.empty()
            ? rect(0, 0, m_current_width, m_current_height)
            : m_scissor_stack.top();
        // 嵌套裁剪只能更小：与父级求交，防止子控件 push 出更大的矩形而放大裁剪区
        const rect next = ui::rhi_detail::nested_scissor(
            m_scissor_stack.empty() ? nullptr : &m_scissor_stack.top(), r);

        if (ui::rhi_detail::needs_flush_before_scissor_switch(
                !m_vertices.empty(), prev, next)) {
            flush_batch();
        }

        m_scissor_stack.push(next);
        apply_scissor(next);
    }

    void rhi_ui_renderer::pop_scissor() {
        if (m_scissor_stack.empty()) return;

        // 同理：pop 之前本层裁剪下记录的顶点必须先落墨，不能用恢复后的更大
        // 裁剪去画（否则本层该被裁掉的内容会漏出到父级区域）。
        if (!m_vertices.empty()) {
            flush_batch();
        }

        m_scissor_stack.pop();
        if (!m_scissor_stack.empty()) {
            apply_scissor(m_scissor_stack.top());
        } else if (!m_rhi_only_mode) {
            glDisable(GL_SCISSOR_TEST);
        }
    }

    // ============================================================
    // 纹理管理
    // ============================================================

    std::unique_ptr<ui_texture> rhi_ui_renderer::create_texture(int width, int height, const void* data) {
        // Step 8: 统一 RHI/GL 双路径纹理创建
        // P2-5: 返回 unique_ptr，调用方获取纹理所有权
        if (m_rhi_device) {
            rhi::extents3d ext = { static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1 };
            auto rhi_tex = m_rhi_device->create_texture(
                rhi::texture_type::texture_2d,
                rhi::texture_format::r8g8b8a8_unorm,
                ext, 1, 1, rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst
            );
            if (rhi_tex) {
                if (data) {
                    rhi_tex->upload_data(data);
                }
                // DX 模式：注册句柄→纹理映射（对象地址在 move 后不变）
                if (m_rhi_only_mode) {
                    register_dx_texture(rhi_tex.get());
                }
                return std::make_unique<rhi_ui_texture>(std::move(rhi_tex), width, height);
            }
        }
        // Legacy GL 降级路径
        return std::make_unique<rhi_ui_texture>(width, height, static_cast<const uint8_t*>(data));
    }

    void rhi_ui_renderer::destroy_texture(ui_texture* texture) {
        // DX 模式尽力反注册，避免注册表残留悬空指针（注册表命中失败会回退白纹理）
        if (m_rhi_only_mode && texture) {
            if (rhi::texture* rt = rhi_texture_from_ui(texture)) {
                m_dx_tex_registry.erase(rt->get_native_handle());
            }
        }
        delete texture;
    }

    // ============================================================
    // 私有辅助方法
    // ============================================================

    // DX 模式：把 rhi::texture 的原生句柄（ID3D12Resource*）登记进查表注册表。
    // 幂等；空指针/空句柄安全跳过。
    void rhi_ui_renderer::register_dx_texture(rhi::texture* tex) {
        if (!m_rhi_only_mode || !tex) return;
        void* handle = tex->get_native_handle();
        if (!handle) return;
        m_dx_tex_registry[handle] = tex;
    }

    void* rhi_ui_renderer::get_texture_native_handle(ui_texture* tex) {
        // 通过统一抽象接口获取原生句柄，消除 GL 类型依赖
        return tex ? tex->get_native_handle() : nullptr;
    }

    bool rhi_ui_renderer::create_shader_program() {
        assert_ui_gl_owner_thread();  // F1：着色器编译/链接的裸 GL 调用与 owner 同线程
        // 确保有 OpenGL 上下文
        GLint current_program = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &current_program);

        // 单一真源：ui_main_shader.h（与 RHI 路径共用同一份 GLSL）
        const char* vertex_shader_source = rhi_shaders::k_ui_main_vs_glsl;
        const char* fragment_shader_source = rhi_shaders::k_ui_main_fs_glsl;

        GLuint vertex_shader = glCreateShader(GL_VERTEX_SHADER);
        glShaderSource(vertex_shader, 1, &vertex_shader_source, nullptr);
        glCompileShader(vertex_shader);

        GLint success;
        glGetShaderiv(vertex_shader, GL_COMPILE_STATUS, &success);
        if (!success) {
            char info_log[512];
            glGetShaderInfoLog(vertex_shader, 512, nullptr, info_log);
            print(MES::_err, std::string("<RHI_UI_Renderer> 顶点着色器编译失败: ") + info_log);
            glDeleteShader(vertex_shader);
            return false;
        }

        GLuint fragment_shader = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(fragment_shader, 1, &fragment_shader_source, nullptr);
        glCompileShader(fragment_shader);

        glGetShaderiv(fragment_shader, GL_COMPILE_STATUS, &success);
        if (!success) {
            char info_log[512];
            glGetShaderInfoLog(fragment_shader, 512, nullptr, info_log);
            print(MES::_err, std::string("<RHI_UI_Renderer> 片段着色器编译失败: ") + info_log);
            glDeleteShader(vertex_shader);
            glDeleteShader(fragment_shader);
            return false;
        }

        m_gl_state->shader_program = glCreateProgram();
        glAttachShader(m_gl_state->shader_program, vertex_shader);
        glAttachShader(m_gl_state->shader_program, fragment_shader);
        glLinkProgram(m_gl_state->shader_program);

        glGetProgramiv(m_gl_state->shader_program, GL_LINK_STATUS, &success);
        if (!success) {
            char info_log[512];
            glGetProgramInfoLog(m_gl_state->shader_program, 512, nullptr, info_log);
            print(MES::_err, std::string("<RHI_UI_Renderer> 着色器程序链接失败: ") + info_log);
            glDeleteShader(vertex_shader);
            glDeleteShader(fragment_shader);
            return false;
        }

        glDeleteShader(vertex_shader);
        glDeleteShader(fragment_shader);

        m_projection_location = static_cast<uint32_t>(glGetUniformLocation(m_gl_state->shader_program, "u_projection"));
        m_texture_location = static_cast<uint32_t>(glGetUniformLocation(m_gl_state->shader_program, "u_texture"));

        print(MES::_inf, "<RHI_UI_Renderer> 着色器初始化成功");
        return true;
    }

    bool rhi_ui_renderer::create_sdf_shader() {
        assert_ui_gl_owner_thread();  // F1：SDF 着色器编译的裸 GL 调用与 owner 同线程
        // 单一真源：ui_sdf_shader.h（顶点与主批同布局，片段为 SDF 圆角矩形）
        const char* sdf_vertex = rhi_shaders::k_ui_sdf_vs_glsl;
        const char* sdf_fragment = rhi_shaders::k_ui_sdf_fs_glsl;

        // 编译顶点着色器
        GLuint vert = glCreateShader(GL_VERTEX_SHADER);
        glShaderSource(vert, 1, &sdf_vertex, nullptr);
        glCompileShader(vert);

        GLint success;
        glGetShaderiv(vert, GL_COMPILE_STATUS, &success);
        if (!success) {
            char log[512];
            glGetShaderInfoLog(vert, 512, nullptr, log);
            print(MES::_err, std::string("<RHI_UI_Renderer> SDF 顶点着色器编译失败: ") + log);
            glDeleteShader(vert);
            return false;
        }

        // 编译片段着色器
        GLuint frag = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(frag, 1, &sdf_fragment, nullptr);
        glCompileShader(frag);

        glGetShaderiv(frag, GL_COMPILE_STATUS, &success);
        if (!success) {
            char log[512];
            glGetShaderInfoLog(frag, 512, nullptr, log);
            print(MES::_err, std::string("<RHI_UI_Renderer> SDF 片段着色器编译失败: ") + log);
            glDeleteShader(vert);
            glDeleteShader(frag);
            return false;
        }

        // 链接程序
        m_sdf_shader_program = glCreateProgram();
        glAttachShader(m_sdf_shader_program, vert);
        glAttachShader(m_sdf_shader_program, frag);
        glLinkProgram(m_sdf_shader_program);

        glGetProgramiv(m_sdf_shader_program, GL_LINK_STATUS, &success);
        if (!success) {
            char log[512];
            glGetProgramInfoLog(m_sdf_shader_program, 512, nullptr, log);
            print(MES::_err, std::string("<RHI_UI_Renderer> SDF 着色器链接失败: ") + log);
            glDeleteShader(vert);
            glDeleteShader(frag);
            glDeleteProgram(m_sdf_shader_program);
            m_sdf_shader_program = 0;
            return false;
        }

        // 注意：vert 不能在此删除——下方 SDF 文本程序还要复用同一顶点着色器对象
        // （旧代码先 glDeleteShader(vert) 再 attach 已删除对象，属未定义行为，一并修正）
        glDeleteShader(frag);

        // 缓存 uniform 位置
        m_sdf_projection_loc = static_cast<uint32_t>(glGetUniformLocation(m_sdf_shader_program, "u_projection"));
        m_sdf_rect_loc = static_cast<uint32_t>(glGetUniformLocation(m_sdf_shader_program, "u_rect"));
        m_sdf_radius_loc = static_cast<uint32_t>(glGetUniformLocation(m_sdf_shader_program, "u_radius"));
        m_sdf_color_loc = static_cast<uint32_t>(glGetUniformLocation(m_sdf_shader_program, "u_color"));
        m_sdf_border_width_loc = static_cast<uint32_t>(glGetUniformLocation(m_sdf_shader_program, "u_border_width"));
        m_sdf_border_color_loc = static_cast<uint32_t>(glGetUniformLocation(m_sdf_shader_program, "u_border_color"));

        m_sdf_shader_valid = true;
        print(MES::_inf, "<RHI_UI_Renderer> SDF 着色器初始化成功");

        // ===== SDF 文本着色器（片段单一真源：ui_sdf_text_shader.h）=====
        const char* sdf_text_frag_src = rhi_shaders::k_ui_sdf_text_fs_glsl;

        GLuint text_frag = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(text_frag, 1, &sdf_text_frag_src, nullptr);
        glCompileShader(text_frag);

        glGetShaderiv(text_frag, GL_COMPILE_STATUS, &success);
        if (!success) {
            char log[512];
            glGetShaderInfoLog(text_frag, 512, nullptr, log);
            print(MES::_err, std::string("<RHI_UI_Renderer> SDF 文本片段着色器编译失败: ") + log);
            glDeleteShader(text_frag);
            glDeleteShader(vert);
            // SDF 文本着色器失败不影响其他功能
        } else {
            // 复用 SDF 圆角矩形的顶点着色器（此时 vert 仍有效）
            GLuint text_prog = glCreateProgram();
            glAttachShader(text_prog, vert);
            glAttachShader(text_prog, text_frag);
            glLinkProgram(text_prog);

            glGetProgramiv(text_prog, GL_LINK_STATUS, &success);
            if (success) {
                m_sdf_text_shader = text_prog;
                m_sdf_text_projection_loc = static_cast<uint32_t>(glGetUniformLocation(text_prog, "u_projection"));
                m_sdf_text_texture_loc = static_cast<uint32_t>(glGetUniformLocation(text_prog, "u_texture"));
                m_sdf_text_color_loc = static_cast<uint32_t>(glGetUniformLocation(text_prog, "u_color"));
                m_sdf_text_scale_loc = static_cast<uint32_t>(glGetUniformLocation(text_prog, "u_sdf_scale"));
                m_sdf_text_shader_valid = true;
                print(MES::_inf, "<RHI_UI_Renderer> SDF 文本着色器初始化成功");
            } else {
                char log[512];
                glGetProgramInfoLog(text_prog, 512, nullptr, log);
                print(MES::_err, std::string("<RHI_UI_Renderer> SDF 文本着色器链接失败: ") + log);
                glDeleteProgram(text_prog);
            }
            glDeleteShader(text_frag);
            glDeleteShader(vert);
        }

        return true;
    }

    void rhi_ui_renderer::create_buffers() {
        assert_ui_gl_owner_thread();  // F1：VAO/VBO/纹理创建的裸 GL 调用与 owner 同线程
        glGenVertexArrays(1, &m_gl_state->vao);
        glGenBuffers(1, &m_gl_state->vbo);
        glGenBuffers(1, &m_gl_state->ibo);

        glBindVertexArray(m_gl_state->vao);

        glBindBuffer(GL_ARRAY_BUFFER, m_gl_state->vbo);
        glBufferData(GL_ARRAY_BUFFER, 65536 * sizeof(rhi_ui_vertex), nullptr, GL_STREAM_DRAW);

        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(rhi_ui_vertex), 
                             reinterpret_cast<void*>(offsetof(rhi_ui_vertex, x)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(rhi_ui_vertex), 
                             reinterpret_cast<void*>(offsetof(rhi_ui_vertex, u)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(rhi_ui_vertex), 
                             reinterpret_cast<void*>(offsetof(rhi_ui_vertex, r)));

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_gl_state->ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, 196608 * sizeof(uint32_t), nullptr, GL_STREAM_DRAW);

        glBindVertexArray(0);
        
        // 创建 1x1 白色纹理用于无纹理绘制
        glGenTextures(1, &m_gl_state->white_texture);
        glBindTexture(GL_TEXTURE_2D, m_gl_state->white_texture);
        unsigned char white_pixel[4] = {255, 255, 255, 255};
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white_pixel);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    void rhi_ui_renderer::apply_scissor(const rect& r) {
        if (m_rhi_only_mode) {
            // DX12 模式：通过 RHI 命令缓冲区设置裁剪矩形
            if (m_rhi_res.command_buffer) {
                m_rhi_res.command_buffer->set_scissor(r.x, r.y, r.width, r.height);
            }
            return;
        }
        // OpenGL 模式
        glEnable(GL_SCISSOR_TEST);
        glScissor(static_cast<GLint>(r.x), 
                 static_cast<GLint>(m_current_height - r.y - r.height),
                 static_cast<GLsizei>(r.width), 
                 static_cast<GLsizei>(r.height));
    }

    void rhi_ui_renderer::add_rect_quad(const rect& r, const color& c) {
        // 从纹理模式切换到无纹理模式时刷新批次
        if (m_gl_state) {
            if (m_gl_state->current_texture != 0 && !m_vertices.empty()) {
                flush_batch();
            }
            // 设置为无纹理模式（使用白色纹理）
            m_gl_state->current_texture = 0;
        } else {
            if (m_dx_current_tex != nullptr && !m_vertices.empty()) {
                flush_batch();
            }
            m_dx_current_tex = nullptr;  // RHI-only：null 句柄 = 白纹理
        }
        
        uint32_t base_index = static_cast<uint32_t>(m_vertices.size());

        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y), 0.0f, 0.0f, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y), 1.0f, 0.0f, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), 1.0f, 1.0f, c.r, c.g, c.b, c.a});
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height), 0.0f, 1.0f, c.r, c.g, c.b, c.a});

        m_indices.push_back(base_index);
        m_indices.push_back(base_index + 1);
        m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index);
        m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index + 3);
    }

    void rhi_ui_renderer::add_textured_quad(const rect& r, void* texture_id, const color& tint) {
        // 纹理变化时刷新批次（包括从无纹理切换到有纹理，或不同纹理之间切换）
        if (m_gl_state) {
            GLuint gl_tex_id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(texture_id));
            if (m_gl_state->current_texture != gl_tex_id && !m_vertices.empty()) {
                flush_batch();
            }
            m_gl_state->current_texture = gl_tex_id;
        } else {
            // RHI-only（DX）：按原生句柄（ID3D12Resource*）比较
            if (m_dx_current_tex != texture_id && !m_vertices.empty()) {
                flush_batch();
            }
            m_dx_current_tex = texture_id;
        }

        uint32_t base_index = static_cast<uint32_t>(m_vertices.size());

        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y), 0.0f, 0.0f, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y), 1.0f, 0.0f, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), 1.0f, 1.0f, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height), 0.0f, 1.0f, tint.r, tint.g, tint.b, tint.a});

        m_indices.push_back(base_index);
        m_indices.push_back(base_index + 1);
        m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index);
        m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index + 3);
    }
    
    void rhi_ui_renderer::add_textured_quad(const rect& r, void* texture_id, const color& tint,
                                              float u0, float v0, float u1, float v1) {
        // 纹理变化时刷新批次
        if (m_gl_state) {
            GLuint gl_tex_id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(texture_id));
            if (m_gl_state->current_texture != gl_tex_id && !m_vertices.empty()) {
                flush_batch();
            }
            m_gl_state->current_texture = gl_tex_id;
        } else {
            // RHI-only（DX）：按原生句柄（ID3D12Resource*）比较
            if (m_dx_current_tex != texture_id && !m_vertices.empty()) {
                flush_batch();
            }
            m_dx_current_tex = texture_id;
        }

        uint32_t base_index = static_cast<uint32_t>(m_vertices.size());

        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y), u0, v0, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y), u1, v0, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height), u1, v1, tint.r, tint.g, tint.b, tint.a});
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height), u0, v1, tint.r, tint.g, tint.b, tint.a});

        m_indices.push_back(base_index);
        m_indices.push_back(base_index + 1);
        m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index);
        m_indices.push_back(base_index + 2);
        m_indices.push_back(base_index + 3);
    }

    // ============================================================
    // 圆角矩形 / 阴影 / 渐变 私有辅助
    // ============================================================

    void rhi_ui_renderer::add_rounded_rect_vertices(const rect& r, int radius, const color& fill) {
        if (fill.a == 0) return;
        if (r.width <= 0 || r.height <= 0) return;

        // ===== 缺陷 B 根因修复（圆角填充的正确几何）=====
        // 旧实现是「1 个中央竖条 + 4 个矩形 + 4 个角弧」，其中
        //   · 顶部/底部横条与中央竖条**完全重叠**（中心竖条已覆盖 y..y+h），
        //     半透明填充会叠画两遍 ⇒ 亮度被抬高一倍；
        //   · 中央竖条用 width-2*radius、左右竖条用 height-2*radius，
        //     四条边在角部由三角扇拼接；「扇的斜边留缝 ⇒ 角部与边中部
        //     缺墨」的说法已于 2026-11-29 证伪（忠实复刻覆盖 99.95%≈
        //     解析值，缺墨真因是 SDF 覆盖率方向，几何侧真缺陷是上述重叠，
        //     见 rhi_ui_renderer.md §5.2 更正框）。
        // 修复：改用 tile 分解（5 块两两不相交的矩形 + 4 个 1/4 圆盘），
        // 并集**恰好**等于圆角矩形：不漏、不重。几何真值由
        // src/ui_rhi/ui_rhi_draw_state.h 提供，测试与生产共用同一份实现。
        const ui::rhi_detail::rounded_tiles t =
            ui::rhi_detail::make_rounded_tiles(r, radius);

        // 半径被夹到 0 ⇒ 退化为直角矩形，直接走单 quad 路径
        if (t.radius <= 0) {
            add_rect_quad(r, fill);
            return;
        }

        // 1. 中央块 + 四条边（两两不相交）
        add_rect_quad(t.center, fill);
        add_rect_quad(t.top,    fill);
        add_rect_quad(t.bottom, fill);
        add_rect_quad(t.left,   fill);
        add_rect_quad(t.right,  fill);

        // 2. 四个 1/4 圆盘。角度区间按屏幕坐标（y 向下）给出，凸方向朝外：
        //    左上 180..270、右上 270..360、右下 0..90、左下 90..180
        const int seg = ui::rhi_detail::corner_segment_count(t.radius);
        add_corner_arc(t.corner_centers[0].x, t.corner_centers[0].y, t.radius, 180, 270, fill, seg);
        add_corner_arc(t.corner_centers[1].x, t.corner_centers[1].y, t.radius, 270, 360, fill, seg);
        add_corner_arc(t.corner_centers[2].x, t.corner_centers[2].y, t.radius,   0,  90, fill, seg);
        add_corner_arc(t.corner_centers[3].x, t.corner_centers[3].y, t.radius,  90, 180, fill, seg);
    }

    void rhi_ui_renderer::add_corner_arc(int cx, int cy, int radius, int start_deg, int end_deg,
                                         const color& fill, int segments) {
        if (radius <= 0) return;
        if (segments < 2) segments = 2;

        float start_rad = start_deg * 3.14159265f / 180.0f;
        float end_rad = end_deg * 3.14159265f / 180.0f;
        // 确保 end > start
        if (end_rad <= start_rad) end_rad += 2.0f * 3.14159265f;
        float step = (end_rad - start_rad) / static_cast<float>(segments);

        uint32_t center_idx = static_cast<uint32_t>(m_vertices.size());
        m_vertices.push_back({static_cast<float>(cx), static_cast<float>(cy),
                              0.0f, 0.0f, fill.r, fill.g, fill.b, fill.a});

        for (int i = 0; i <= segments; i++) {
            float a = start_rad + step * i;
            float x = static_cast<float>(cx) + static_cast<float>(radius) * std::cos(a);
            float y = static_cast<float>(cy) + static_cast<float>(radius) * std::sin(a);
            m_vertices.push_back({x, y, 0.0f, 0.0f, fill.r, fill.g, fill.b, fill.a});
        }

        for (int i = 0; i < segments; i++) {
            m_indices.push_back(center_idx);
            m_indices.push_back(center_idx + 1 + i);
            m_indices.push_back(center_idx + 2 + i);
        }
    }

    void rhi_ui_renderer::add_gradient_quad(const rect& r,
        const color& tl, const color& tr, const color& bl, const color& br) {
        uint32_t base_idx = static_cast<uint32_t>(m_vertices.size());

        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y),
                              0.0f, 0.0f, tl.r, tl.g, tl.b, tl.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y),
                              1.0f, 0.0f, tr.r, tr.g, tr.b, tr.a});
        m_vertices.push_back({static_cast<float>(r.x + r.width), static_cast<float>(r.y + r.height),
                              1.0f, 1.0f, br.r, br.g, br.b, br.a});
        m_vertices.push_back({static_cast<float>(r.x), static_cast<float>(r.y + r.height),
                              0.0f, 1.0f, bl.r, bl.g, bl.b, bl.a});

        m_indices.push_back(base_idx);
        m_indices.push_back(base_idx + 1);
        m_indices.push_back(base_idx + 2);
        m_indices.push_back(base_idx);
        m_indices.push_back(base_idx + 2);
        m_indices.push_back(base_idx + 3);
    }

    // 刷新当前批次到 GPU
    void rhi_ui_renderer::flush_batch() {
        assert_ui_gl_owner_thread();  // F1：批提交内全部裸 GL 调用与 owner 同线程
        if (m_rhi_only_mode && !m_dx_frame_cleared) {
            print(MES::_inf, "<RHI_Renderer> flush_batch 首帧: verts=" +
                  std::to_string(m_vertices.size()) + " rhi_valid=" +
                  std::to_string(static_cast<int>(m_rhi_res.valid)));
        }
        if (m_vertices.empty()) return;

        if (m_rhi_res.valid) {
            flush_batch_rhi();
            return;
        }

        // RHI-only 模式但 RHI 资源未就绪（初始化中途失败的理论路径）：
        // 绝不能进入下方裸 GL 分支（无 GL 上下文 ⇒ AV），丢弃本批顶点。
        if (m_rhi_only_mode) {
            m_vertices.clear();
            m_indices.clear();
            return;
        }

        // ===== 传统 OpenGL 路径 =====
        glUseProgram(m_gl_state->shader_program);
        glUniformMatrix4fv(static_cast<GLint>(m_projection_location), 1, GL_FALSE, m_projection);
        glUniform1i(static_cast<GLint>(m_texture_location), 0);  // 设置纹理单元 0

        // 绑定当前纹理或白色纹理
        glActiveTexture(GL_TEXTURE0);
        if (m_gl_state->current_texture != 0) {
            glBindTexture(GL_TEXTURE_2D, m_gl_state->current_texture);
        } else {
            glBindTexture(GL_TEXTURE_2D, m_gl_state->white_texture);
        }

        glBindVertexArray(m_gl_state->vao);

        glBindBuffer(GL_ARRAY_BUFFER, m_gl_state->vbo);
        glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(rhi_ui_vertex), 
                    m_vertices.data(), GL_STREAM_DRAW);

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_gl_state->ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, m_indices.size() * sizeof(uint32_t), 
                    m_indices.data(), GL_STREAM_DRAW);

        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(m_indices.size()), 
                      GL_UNSIGNED_INT, nullptr);

        m_draw_call_count++;
        m_vertex_count += m_vertices.size();
        
        m_vertices.clear();
        m_indices.clear();
        
        // 解绑纹理，防止状态污染
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    // RHI-only 出图链路是否接通：里程碑 A 已完成——DX12 的 RTV 绑定 / 资源 barrier /
    // SRV 描述符表根参数 / 回缓冲 PRESENT↔RENDER_TARGET 转换全部接通。
    bool rhi_ui_renderer::rhi_output_ready() const {
        if (!m_rhi_only_mode) return true;      // 传统 GL 路径不经此判断
        if (!m_rhi_device) return false;
        return true;
    }

    // Phase 4d: 通过 RHI command_buffer 刷新批次（去 GL 化）
    void rhi_ui_renderer::flush_batch_rhi() {
        if (m_vertices.empty() || !m_rhi_res.valid) return;

        // 链路未接通时（理论上不再发生，保留防御）：丢弃本批顶点，不录制。
        if (!rhi_output_ready()) {
            m_vertices.clear();
            m_indices.clear();
            return;
        }

        auto& cmdbuf = m_rhi_res.command_buffer;
        auto& vbuf = m_rhi_res.vertex_buffer;
        auto& ibuf = m_rhi_res.index_buffer;

        // DX12 后端判定（里程碑A：出图链路接通）
#ifdef _WIN32
        const bool is_dx = m_rhi_device &&
            m_rhi_device->get_backend_type() == rhi::backend_type::directx12;
        auto* dx_device = is_dx ? dynamic_cast<rhi::directx12::dx12_device*>(m_rhi_device) : nullptr;
        auto* dx_cmdbuf = is_dx ? dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmdbuf.get()) : nullptr;
#else
        const bool is_dx = false;
#endif

        // 1. 上传顶点/索引数据到缓冲区
        {
            size_t vertex_bytes = m_vertices.size() * sizeof(rhi_ui_vertex);
            size_t index_bytes = m_indices.size() * sizeof(uint32_t);

            void* vdata = vbuf->map();
            if (vdata) {
                std::memcpy(vdata, m_vertices.data(), vertex_bytes);
                vbuf->unmap();
                print(MES::_log, "<RHI_Renderer> 顶点缓冲区映射成功, 大小=" + std::to_string(vertex_bytes));
            } else {
                print(MES::_war, "<RHI_Renderer> 顶点缓冲区映射失败!");
            }

            void* idata = ibuf->map();
            if (idata) {
                std::memcpy(idata, m_indices.data(), index_bytes);
                ibuf->unmap();
            }
        }

        // 2. 录制命令缓冲区
        cmdbuf->begin();

        // 3. 设置视口
        cmdbuf->set_viewport(0, 0,
                             static_cast<float>(m_current_width),
                             static_cast<float>(m_current_height));
        // 3b. 裁剪：套用**记录期**的有效裁剪，而不是无条件铺满视口。
        //     旧代码对 DX 写死 set_scissor(0,0,w,h)，等于把控件请求的裁剪全部
        //     撤销 —— 与缺陷 A 同源的另一半：GL 路径"裁多了"，DX 路径"完全不裁"。
        //     经 push/pop 的冲刷约束后，本批顶点与当前栈顶裁剪一一对应。
        if (is_dx) {
            const rect sc = get_current_scissor();
            const int32_t sx = (std::max)(0, sc.x);
            const int32_t sy = (std::max)(0, sc.y);
            const uint32_t sw = static_cast<uint32_t>((std::max)(0, (std::min)(sc.width,  m_current_width  - sx)));
            const uint32_t sh = static_cast<uint32_t>((std::max)(0, (std::min)(sc.height, m_current_height - sy)));
            cmdbuf->set_scissor(sx, sy, sw, sh);
        }

        // 4. 绑定图形管线（激活着色器程序）
        cmdbuf->bind_graphics_pipeline(m_rhi_res.pipeline.get(),
                                       m_rhi_res.pipeline_layout.get());

        // 5. 设置着色器 uniform（DX：根常量0=投影矩阵；GL：uniform 位置；int uniform 在 DX 为空操作）
        cmdbuf->set_graphics_uniform_matrix4f(is_dx ? 0u : m_projection_location, m_projection);
        cmdbuf->set_graphics_uniform_int(m_texture_location, 0);

        // 6. 设置混合状态
        cmdbuf->set_blend_state(true);

#ifdef _WIN32
        if (is_dx && dx_device && dx_cmdbuf) {
            // ===== DX12 出图路径（里程碑A）=====
            ID3D12Resource* backbuffer = dx_device->get_back_buffer();
            if (!backbuffer) {
                print(MES::_err, "<RHI_Renderer> DX12 back buffer 为空，本批丢弃");
                cmdbuf->end();
                m_vertices.clear();
                m_indices.clear();
                return;
            }
            D3D12_CPU_DESCRIPTOR_HANDLE rtv = dx_device->get_back_buffer_rtv();

            // 每帧首批清除回缓冲；后续批次仅重绑定 RTV（load 语义，保留前序内容）
            const bool do_clear = !m_dx_frame_cleared;
            if (do_clear) {
                float vx = 0, vy = 0;
                if (!m_vertices.empty()) { vx = m_vertices[0].x; vy = m_vertices[0].y; }
                print(MES::_inf, "<RHI_Renderer> DX12 首帧批次: verts=" +
                      std::to_string(m_vertices.size()) + " idx=" +
                      std::to_string(m_indices.size()) + " is_dx=" +
                      std::to_string(static_cast<int>(is_dx)) + " clearRGB=" +
                      std::to_string(m_dx_clear_color[0]) + "," +
                      std::to_string(m_dx_clear_color[1]) + "," +
                      std::to_string(m_dx_clear_color[2]) +
                      " proj[0,5,12,13]=" + std::to_string(m_projection[0]) + "," +
                      std::to_string(m_projection[5]) + "," +
                      std::to_string(m_projection[12]) + "," +
                      std::to_string(m_projection[13]) +
                      " v0=(" + std::to_string(vx) + "," + std::to_string(vy) + ")");
            }
            dx_cmdbuf->begin_ui_render_pass(backbuffer, rtv, do_clear ? m_dx_clear_color : nullptr);
            m_dx_frame_cleared = true;

            // 当前批次纹理：句柄查注册表 → dx12_texture；查不到回退白纹理
            rhi::texture* cur_tex = nullptr;
            if (m_dx_current_tex != nullptr) {
                auto it = m_dx_tex_registry.find(m_dx_current_tex);
                if (it != m_dx_tex_registry.end()) {
                    // 验证句柄是否仍然有效
                    rhi::texture* tex = it->second;
                    if (tex && tex->get_native_handle() == m_dx_current_tex) {
                        cur_tex = tex;
                    } else {
                        // 句柄已失效，从注册表中移除
                        m_dx_tex_registry.erase(it);
                        print(MES::_war, "<RHI_Renderer> 纹理句柄已失效，从注册表中移除");
                    }
                }
            }
            if (!cur_tex) cur_tex = m_dx_white_tex.get();

            static bool s_tex_logged = false;
            if (!s_tex_logged && is_dx && m_dx_current_tex != nullptr) {
                s_tex_logged = true;
                uint8_t vr = 0, vg = 0, vb = 0, va = 0;
                if (!m_vertices.empty()) {
                    vr = m_vertices[0].r; vg = m_vertices[0].g;
                    vb = m_vertices[0].b; va = m_vertices[0].a;
                }
                print(MES::_inf, "<RHI_Renderer> 首次批次: 回退白纹理=" +
                      std::to_string(static_cast<int>(cur_tex == m_dx_white_tex.get())) +
                      " handle=" +
                      std::to_string(static_cast<long long>(reinterpret_cast<uintptr_t>(m_dx_current_tex))) +
                      " v0color=" + std::to_string(vr) + "," + std::to_string(vg) + "," +
                      std::to_string(vb) + "," + std::to_string(va));
            }

            auto* dx_tex = cur_tex ? dynamic_cast<rhi::directx12::dx12_texture*>(cur_tex) : nullptr;
            if (dx_tex && dx_tex->get_resource()) {
                // 采样前：COMMON → SHADER_RESOURCE（状态跟踪，避免重复 barrier）
                const D3D12_RESOURCE_STATES sr_state =
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                if (dx_tex->get_state() != sr_state) {
                    dx_cmdbuf->transition_resource(dx_tex->get_resource(),
                                                   dx_tex->get_state(), sr_state);
                    dx_tex->set_state(sr_state);
                }
                print(MES::_log, "<RHI_Renderer> 绑定纹理: " +
                      std::to_string(reinterpret_cast<uintptr_t>(dx_tex->get_resource())) +
                      " 是白纹理=" + std::to_string(static_cast<int>(cur_tex == m_dx_white_tex.get())));
                cmdbuf->bind_graphics_texture(0, dx_tex);
            } else {
                print(MES::_war, "<RHI_Renderer> DX 批次纹理不可用，回退白纹理");
                if (m_dx_white_tex) {
                    auto* white = dynamic_cast<rhi::directx12::dx12_texture*>(m_dx_white_tex.get());
                    if (white) cmdbuf->bind_graphics_texture(0, white);
                }
            }

            // 绑定顶点/索引缓冲区并绘制
            print(MES::_log, "<RHI_Renderer> DX12 bind+draw: verts=" +
                  std::to_string(m_vertices.size()) + " idx=" +
                  std::to_string(m_indices.size()) + " vbuf=" +
                  std::to_string(static_cast<int>(vbuf != nullptr)));
            
            // 调试：输出所有顶点数据（每次调用）
            if (!m_vertices.empty()) {
                for (size_t i = 0; i < std::min(m_vertices.size(), size_t(6)); ++i) {
                    auto& v = m_vertices[i];
                    print(MES::_log, "<RHI_Renderer> 顶点" + std::to_string(i) + 
                          ": pos=(" + std::to_string(v.x) + "," + std::to_string(v.y) + 
                          ") uv=(" + std::to_string(v.u) + "," + std::to_string(v.v) + 
                          ") color=(" + std::to_string(v.r) + "," + std::to_string(v.g) + 
                          "," + std::to_string(v.b) + "," + std::to_string(v.a) + ")");
                }
            }
            
            // 调试：输出前几个索引（每次调用）
            if (!m_indices.empty()) {
                std::string indices_str;
                for (size_t i = 0; i < std::min(m_indices.size(), size_t(6)); ++i) {
                    indices_str += std::to_string(m_indices[i]) + " ";
                }
                print(MES::_log, "<RHI_Renderer> 索引: " + indices_str);
            }
            cmdbuf->bind_vertex_buffer(0, *vbuf, 0, sizeof(rhi_ui_vertex));
            cmdbuf->bind_index_buffer(*ibuf, 0, rhi::index_type::uint32);
            cmdbuf->draw_indexed(static_cast<uint32_t>(m_indices.size()));

            // 结束渲染通道（RENDER_TARGET → PRESENT，供随后 swapchain::present）
            dx_cmdbuf->end_ui_render_pass(backbuffer);
        } else
#endif
        {
            // ===== GL/RHI 路径（行为保持不变）=====
            (void)is_dx;
            // 7. 绑定纹理（RHI 抽象纹理绑定待 Step 7/8 实现；DX 无 GL 上下文，禁止触碰 GL 绑定）
            if (!m_rhi_only_mode) {
                glActiveTexture(GL_TEXTURE0);
                if (m_gl_state->current_texture != 0) {
                    glBindTexture(GL_TEXTURE_2D, m_gl_state->current_texture);
                } else {
                    glBindTexture(GL_TEXTURE_2D, m_gl_state->white_texture);
                }
            }

            // 8. 绑定顶点/索引缓冲区
            cmdbuf->bind_vertex_buffer(0, *vbuf, 0, sizeof(rhi_ui_vertex));
            cmdbuf->bind_index_buffer(*ibuf, 0, rhi::index_type::uint32);

            // 9. 执行绘制
            cmdbuf->draw_indexed(static_cast<uint32_t>(m_indices.size()));
        }

        // 10. 结束录制并提交
        cmdbuf->end();
        cmdbuf->submit_and_wait();

        m_draw_call_count++;
        m_vertex_count += m_vertices.size();

        m_vertices.clear();
        m_indices.clear();
    }

} // namespace ui