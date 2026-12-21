// ==============================================================================
// ui_canvas_bridge.cpp —— ui 画布承接通路实现（游戏引擎基建 r3）
//
// 时序（与 include/engine/core/ui_canvas_bridge.h 头注释一致）：
//   begin_frame(GL 清屏) → scene.render → canvas 模式 A 回调内 rhi 画
//   三角形并 submit_and_wait → end_frame(ui 批恒空早退) → 【GL 截屏窗口】
//   → render_ui(present + swap + done_current)。
//
// 隔离口径：SDL/GL/UI 重头仅本翻译单元引入；对外只暴露 PIMPL 轻头，
// 测试 TU 保持普通 int main（不链接 SDL2main 入口替换）。
// ==============================================================================

#include "engine/core/ui_canvas_bridge.h"
#include "message/print.hpp"

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

// ── UI 层（经 window_manager 注册窗口 + canvas 模式 A 承接）─────────────────
#include "UI/Window/window_manager.h"
#include "UI/Window/window_context.h"
#include "UI/Window/scene.h"
#include "UI/Window/control/canvas.h"
#include "UI/Window/adapter/ui_window_adapter.h"

// ── RHI 基础（device/command_buffer 公开虚接口，只调用不改动）──────────────
#include "rhi/sdl2/window.h"     // sdl2::window + SDL_MAIN_HANDLED（经 init.h 首行定义）
#include "rhi/device.h"
#include "rhi/resources.h"
#include "rhi/active_device.h"

// ── OpenGL（GLEW 经 rhi/opengl 头引入，先于 DX12 段，与 rhi_ui_renderer 同序）──
#ifdef MYLIB_RHI_HAS_OPENGL
#include "UI/Window/adapter/opengl_window_adapter.h"
#include "rhi/opengl/gl_context.h"
#include "rhi/opengl/gl_post.h"   // T4/A3：截图读回走三件套（gl_post）
#include "rhi/opengl/gl_device.h"      // gl_context::get_device() inline 定义
#include "rhi/opengl/gl_pipeline.h"    // create_internal_vao / add_vertex_attribute
#endif

// ── DX12（历史遗留预存失败路径：仅链路级跑通，不为它改任何 rhi 代码）────────
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
#include "UI/Window/adapter/dx12_window_adapter.h"
#include "rhi/directx12/dx12_device.h"
#include "rhi/directx12/dx12_command.h"
#include "rhi/directx12/dx12_resources.h"
#endif

namespace engine::core {

// ==============================================================================
// 着色器源码（内嵌字符串，无外部资源）
//   GL：组合源码 "#vertex\n" + vs + "\n#fragment\n" + fs，每段自带
//       #version 460 core（gl_shader::parse_shader_code 按标记切分，同
//       ui_main_shader.h 口径）
//   DX12：VS/PS 独立 HLSL，入口 "main"，语义 POSITION0/COLOR0（同 ui 口径）
// ==============================================================================
namespace {

#ifdef MYLIB_RHI_HAS_OPENGL
const char* k_tri_vs_glsl = R"(#version 460 core
layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec4 in_color;
layout(location = 0) out vec4 v_color;
void main() {
    gl_Position = vec4(in_pos, 0.0, 1.0);
    v_color = in_color;
}
)";
const char* k_tri_fs_glsl = R"(#version 460 core
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 out_color;
void main() {
    out_color = v_color;
}
)";
#endif

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
const char* k_tri_vs_hlsl = R"(
struct VSInput {
    float2 pos   : POSITION0;
    float4 color : COLOR0;
};
struct PSInput {
    float4 pos   : SV_POSITION;
    float4 color : COLOR0;
};
PSInput main(VSInput input) {
    PSInput o;
    o.pos   = float4(input.pos, 0.0, 1.0);
    o.color = input.color;
    return o;
}
)";
const char* k_tri_fs_hlsl = R"(
struct PSInput {
    float4 pos   : SV_POSITION;
    float4 color : COLOR0;
};
float4 main(PSInput input) : SV_TARGET {
    return input.color;
}
)";
#endif

/// 桥接顶点：位置(2×float32) + 颜色(4×float32)，stride = 24 字节
struct bridge_vertex {
    float x, y;
    float r, g, b, a;
};

/// 三角形三个顶点的 NDC 基形（顶点在上、CCW 无所谓：cull none）
constexpr float k_tri[3][2] = {
    { 0.00f,  0.70f},
    {-0.68f, -0.55f},
    { 0.68f, -0.55f},
};

/// 色相每帧旋转步长（测试用 91 帧 ⇒ 首末帧差 90×18°=1620°≡180°，色差最大化）
constexpr float k_hue_step_deg = 18.0f;

/// 画布背景 = 适配器清屏色（像素断言的基线）
constexpr int k_bg_rgb = 16;

// HSV(H∈[0,360), S=V=1) → RGB∈[0,1]（顶点纯色，帧间色相旋转）
void hsv_pure_rgb(float h_deg, float& r, float& g, float& b) {
    float h = std::fmod(h_deg, 360.0f);
    if (h < 0.0f) h += 360.0f;
    const float sector = h / 60.0f;
    const int   i      = static_cast<int>(sector) % 6;
    const float f      = sector - std::floor(sector);
    switch (i) {
        case 0: r = 1.0f; g = f;     b = 0.0f; break;
        case 1: r = 1.0f - f; g = 1.0f; b = 0.0f; break;
        case 2: r = 0.0f; g = 1.0f; b = f;     break;
        case 3: r = 0.0f; g = 1.0f - f; b = 1.0f; break;
        case 4: r = f;     g = 0.0f; b = 1.0f; break;
        default:r = 1.0f; g = 0.0f; b = 1.0f - f; break;
    }
}

// 24bpp BMP 落盘（无外部依赖；glReadPixels 底行序 = BMP 自下而上序 → 直写正立）
#pragma pack(push, 1)
struct bmp_file_header {
    uint16_t type;
    uint32_t size;
    uint16_t reserved1;
    uint16_t reserved2;
    uint32_t off_bits;
};
struct bmp_info_header {
    uint32_t size;
    int32_t  width;
    int32_t  height;      // 正值 = 自下而上存储
    uint16_t planes;
    uint16_t bit_count;
    uint32_t compression;
    uint32_t image_size;
    int32_t  x_pels;
    int32_t  y_pels;
    uint32_t clr_used;
    uint32_t clr_important;
};
#pragma pack(pop)

bool save_bmp24(const std::string& path, const std::vector<uint8_t>& rgba_bottom_up,
                int w, int h) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;

    const uint32_t stride    = (static_cast<uint32_t>(w) * 3u + 3u) & ~3u;
    const uint32_t image_size = stride * static_cast<uint32_t>(h);

    bmp_file_header fh{};
    fh.type      = 0x4D42;                 // 'BM'
    fh.size      = static_cast<uint32_t>(sizeof(bmp_file_header) +
                                         sizeof(bmp_info_header)) + image_size;
    fh.off_bits  = static_cast<uint32_t>(sizeof(bmp_file_header) +
                                         sizeof(bmp_info_header));
    bmp_info_header ih{};
    ih.size       = sizeof(bmp_info_header);
    ih.width      = w;
    ih.height     = h;
    ih.planes     = 1;
    ih.bit_count  = 24;
    ih.image_size = image_size;
    ih.x_pels     = 2835;                  // 72 DPI
    ih.y_pels     = 2835;

    out.write(reinterpret_cast<const char*>(&fh), sizeof(fh));
    out.write(reinterpret_cast<const char*>(&ih), sizeof(ih));

    std::vector<uint8_t> row(stride, 0);
    for (int y = 0; y < h; ++y) {          // rgba 行序同 BMP 序（底行起），逐行直写
        const uint8_t* src = &rgba_bottom_up[static_cast<size_t>(y) * w * 4];
        uint8_t* dst = row.data();
        for (int x = 0; x < w; ++x) {      // RGBA → BGR（alpha 弃）
            dst[0] = src[2];
            dst[1] = src[1];
            dst[2] = src[0];
            dst += 3;
            src += 4;
        }
        out.write(reinterpret_cast<const char*>(row.data()),
                  static_cast<std::streamsize>(stride));
    }
    return out.good();
}

} // namespace

// ==============================================================================
// impl —— 桥接全状态（PIMPL：SDL/GL/UI 类型全部封闭在本翻译单元）
// ==============================================================================
struct uiCanvasBridge::impl {
    // ── 窗口与场景（wm 持适配器所有权；platform 本桥 RAII，owns_window=false）──
    std::unique_ptr<win::window>      platform;
    ui::window_id                     wid;
    bool                              registered = false;
    ui::ui_window_adapter*            adapter    = nullptr;   // 非拥有（wm 内）
    ui::control::canvas*              canvas_ctrl = nullptr;  // 非拥有（scene 内）
    bool                              is_gl      = false;

    // ── rhi 设备（GL = 桥自建轻量 gl_device；DX12 = 适配器注入的 active device）──
    std::unique_ptr<rhi::device> owned_dev;
    rhi::device*                 dev = nullptr;

    // ── rhi 图形管线资源（create 时一次建好，跨帧复用）────────────────────────
    std::unique_ptr<rhi::shader>           vs;
    std::unique_ptr<rhi::shader>           fs;
    std::unique_ptr<rhi::render_pass>      render_pass;
    std::unique_ptr<rhi::pipeline_layout>  layout;
    std::unique_ptr<rhi::graphics_pipeline> pipeline;
    std::unique_ptr<rhi::buffer>           vbuf;
    std::unique_ptr<rhi::command_pool>     cmd_pool;
    std::unique_ptr<rhi::command_buffer>   cmd;
    bool res_ready = false;

    // ── 动画与统计 ────────────────────────────────────────────────────────────
    float   hue = 0.0f;
    canvasBridgeStats st;

    // ── 截屏（GL；底行优先 = glReadPixels 原始序）─────────────────────────────
    std::string capture_dir;
    uint32_t    run_total = 0;
    uint32_t    frame_seq = 0;             // 本次 run_frames 内的帧序号（回调读）
    int         cap_w = 0, cap_h = 0;
    std::vector<uint8_t> cap_first;
    std::vector<uint8_t> cap_last;

    // ── 三角形顶点上传（色相旋转 + 顶点色重传）────────────────────────────────
    void upload_triangle() {
        bridge_vertex verts[3];
        for (int i = 0; i < 3; ++i) {
            verts[i].x = k_tri[i][0];
            verts[i].y = k_tri[i][1];
            hsv_pure_rgb(hue + 120.0f * static_cast<float>(i),
                         verts[i].r, verts[i].g, verts[i].b);
            verts[i].a = 1.0f;
        }
        void* p = vbuf->map();
        if (!p) throw std::runtime_error("顶点缓冲 map 失败");
        std::memcpy(p, verts, sizeof(verts));
        vbuf->unmap();
        hue += k_hue_step_deg;
    }

    // ── rhi 资源创建（照 src/ui_rhi/rhi_ui_renderer.cpp initialize_rhi_resources 母本）──
    bool init_rhi_resources() {
        try {
            const bool is_dx = dev->get_backend_type() == rhi::backend_type::directx12;

            // 1. 着色器（GL 组合源码一次编译链接 / DX12 VS+PS 独立编译）
            if (is_dx) {
                vs = dev->create_shader(k_tri_vs_hlsl, "main");
                fs = dev->create_shader(k_tri_fs_hlsl, "main");
                if (!vs || !fs) {
                    print(MES::_err, "<CanvasBridge> DX12 着色器编译失败");
                    return false;
                }
            } else {
#ifdef MYLIB_RHI_HAS_OPENGL
                const std::string combined = std::string("#vertex\n") + k_tri_vs_glsl +
                                             "\n#fragment\n" + k_tri_fs_glsl;
                vs = dev->create_shader(combined, "main");
                if (!vs) {
                    print(MES::_err, "<CanvasBridge> GL 着色器编译失败");
                    return false;
                }
#else
                print(MES::_err, "<CanvasBridge> 本构建未含 OpenGL，无法编译 GL 着色器");
                return false;
#endif
            }

            // 2. 渲染通道（RGBA8；load 语义：三角形前的清屏由适配器负责）
            rhi::render_pass_create_info rp_info;
            rp_info.attachments.push_back({});
            rp_info.attachments[0].format         = rhi::texture_format::r8g8b8a8_unorm;
            rp_info.attachments[0].color_load_op  = rhi::load_op::load;
            rp_info.attachments[0].color_store_op = rhi::store_op::store;
            render_pass = dev->create_render_pass(rp_info);

            // 3. 管线布局
            layout = dev->create_pipeline_layout();

            // 4. 图形管线（字段照母本；本管线无纹理无 uniform）
            rhi::graphics_pipeline_create_info info;
            info.name = "canvas_bridge_triangle";
            info.vertex_input.bindings.push_back({0, sizeof(bridge_vertex), false});
            info.vertex_input.attributes.push_back(
                {0, 0, rhi::vertex_format::float32x2, offsetof(bridge_vertex, x)});
            info.vertex_input.attributes.push_back(
                {1, 0, rhi::vertex_format::float32x4, offsetof(bridge_vertex, r)});
            info.input_assembly.topology            = rhi::primitive_topology::triangle_list;
            info.viewport_state                     = {0, 0,
                static_cast<float>(st.width), static_cast<float>(st.height), 0.0f, 1.0f};
            info.rasterization.cull_mode_           = rhi::cull_mode::none;
            info.rasterization.front_face_          = rhi::front_face::counter_clockwise;
            info.rasterization.polygon_mode_        = rhi::polygon_mode::fill;
            info.rasterization.line_width           = 1.0f;
            info.multisample.rasterization_samples  = 1;
            info.depth_stencil.depth_test_enable    = false;
            info.depth_stencil.depth_write_enable   = false;
            rhi::color_blend_attachment_state blend;
            blend.blend_enable              = true;
            blend.src_color_blend_factor    = rhi::blend_factor::src_alpha;
            blend.dst_color_blend_factor    = rhi::blend_factor::one_minus_src_alpha;
            blend.color_blend_op            = rhi::blend_op::add;
            blend.src_alpha_blend_factor    = rhi::blend_factor::one;
            blend.dst_alpha_blend_factor    = rhi::blend_factor::one_minus_src_alpha;
            blend.alpha_blend_op            = rhi::blend_op::add;
            blend.color_write_mask          = static_cast<uint8_t>(rhi::color_component_flag::r) |
                                               static_cast<uint8_t>(rhi::color_component_flag::g) |
                                               static_cast<uint8_t>(rhi::color_component_flag::b) |
                                               static_cast<uint8_t>(rhi::color_component_flag::a);
            info.color_blend.attachments.push_back(blend);
            info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);

            pipeline = dev->create_graphics_pipeline(
                info, vs.get(), is_dx ? fs.get() : nullptr,
                layout.get(), render_pass.get());
            if (!pipeline) {
                print(MES::_err, "<CanvasBridge> 创建图形管线失败");
                return false;
            }

            // 5. 顶点缓冲（host_visible：每帧 map 重传顶点色实现变色）
            //    【须先于 VAO 属性配置】glVertexAttribPointer 在调用时刻捕获
            //    当前 GL_ARRAY_BUFFER 绑定并固化进 VAO；先配置属性会捕获到
            //    他方缓冲（或 0）⇒ glDrawArrays 读到垃圾数据 ⇒ 三角形静默
            //    不上屏（无 GL 错误、截图全背景）。绑定时机是本根因关键。
            vbuf = dev->create_buffer(sizeof(bridge_vertex) * 3,
                                      rhi::buffer_type::vertex,
                                      rhi::buffer_usage::vertex_buffer,
                                      rhi::memory_property::host_visible);
            if (!vbuf) {
                print(MES::_err, "<CanvasBridge> 创建顶点缓冲失败");
                return false;
            }

            // 6. GL：手工 VAO 顶点属性（gl_graphics_pipeline 构造器不配置 VAO；
            //    配置前先绑定 vbuf，使属性指针捕获本桥顶点缓冲）
            //    T4/C4 自证：本段在 rhi 资源初始化期由 GL owner（窗口线程）调用，
            //    glBindBuffer 两处裸调用与 owner 同线程，不投递、调用结构不变。
#ifdef MYLIB_RHI_HAS_OPENGL
            auto* gl_pipe = dynamic_cast<rhi::opengl::gl_graphics_pipeline*>(pipeline.get());
            auto* gl_vbuf = dynamic_cast<rhi::opengl::gl_buffer*>(vbuf.get());
            if (gl_pipe && gl_vbuf) {
                glBindBuffer(GL_ARRAY_BUFFER, gl_vbuf->get_gl_buffer());
                gl_pipe->create_internal_vao();
                gl_pipe->add_vertex_attribute(0, 2, sizeof(bridge_vertex),
                                              offsetof(bridge_vertex, x), GL_FLOAT);
                gl_pipe->add_vertex_attribute(1, 4, sizeof(bridge_vertex),
                                              offsetof(bridge_vertex, r), GL_FLOAT);
                glBindBuffer(GL_ARRAY_BUFFER, 0);
            }
#endif

            // 7. 命令池与命令缓冲区（跨帧复用，同 ui_renderer 口径）
            cmd_pool = dev->create_command_pool();
            if (cmd_pool) cmd = cmd_pool->create_command_buffer();
            if (!cmd) {
                print(MES::_err, "<CanvasBridge> 创建命令缓冲区失败");
                return false;
            }

            res_ready = true;
            print(MES::_inf, "<CanvasBridge> rhi 资源就绪 backend=" +
                  std::string(is_dx ? "dx12" : "opengl") +
                  " size=" + std::to_string(st.width) + "x" + std::to_string(st.height));
            return true;
        } catch (const std::exception& ex) {
            print(MES::_err, std::string("<CanvasBridge> rhi 资源创建异常: ") + ex.what());
            return false;
        }
    }

    // ── 单帧三角形录制 + 提交（canvas 模式 A 回调内调用；GL 上下文已 current）──
    // 绑定与绘制走 rhi 公开虚接口（GL/DX12 共用）；仅「DX12 渲染通道开合」经
    // concrete 类型（照 rhi_ui_renderer::flush_batch_rhi 同款写法，不改任何接口）。
    void draw_triangle() {
        upload_triangle();

        // DX12：后缓冲无其他清屏方（ui 批恒空）⇒ 本 pass 每帧带 clear
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
        rhi::directx12::dx12_command_buffer* dx_cmd = nullptr;
        ID3D12Resource* dx_backbuffer = nullptr;
        const bool is_dx = dev->get_backend_type() == rhi::backend_type::directx12;
#endif

        cmd->begin();
        cmd->set_viewport(0.0f, 0.0f,
                          static_cast<float>(st.width),
                          static_cast<float>(st.height));
        cmd->bind_graphics_pipeline(pipeline.get(), layout.get());

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
        if (is_dx) {
            auto* dx_dev = dynamic_cast<rhi::directx12::dx12_device*>(dev);
            dx_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmd.get());
            if (!dx_dev || !dx_cmd) throw std::runtime_error("DX12 concrete 类型转换失败");
            dx_backbuffer = dx_dev->get_back_buffer();
            if (!dx_backbuffer) throw std::runtime_error("DX12 back buffer 为空");
            const float clear[4] = {
                k_bg_rgb / 255.0f, k_bg_rgb / 255.0f, k_bg_rgb / 255.0f, 1.0f};
            cmd->set_scissor(0, 0,
                             static_cast<uint32_t>(st.width),
                             static_cast<uint32_t>(st.height));
            dx_cmd->begin_ui_render_pass(dx_backbuffer, dx_dev->get_back_buffer_rtv(), clear);
        }
#endif

        cmd->bind_vertex_buffer(0, *vbuf, 0, sizeof(bridge_vertex));
        cmd->draw(3);

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
        if (is_dx && dx_cmd && dx_backbuffer) {
            dx_cmd->end_ui_render_pass(dx_backbuffer);   // RENDER_TARGET → PRESENT
        }
#endif

        cmd->end();
        if (cmd->submit_and_wait()) {
            st.draw_count++;
        } else {
            st.error_count++;
            print(MES::_err, "<CanvasBridge> submit_and_wait 失败");
        }
    }

    // ── GL 截屏（end_frame 后、present 前：上下文 current、GL_BACK 未换）──────
    // P2-6：仅首帧/末帧且 capture_dir 非空时才 glReadPixels（全帧读 1.2MB，
    // 中间帧读了也不落盘、无消费方）；首/末帧截图数据供测试像素断言。
    void capture_backbuffer() {
#ifdef MYLIB_RHI_HAS_OPENGL
        const bool is_first = (frame_seq == 0);
        const bool is_last  = (frame_seq + 1 == run_total);
        if (capture_dir.empty() || !(is_first || is_last)) return;

        std::vector<uint8_t> px(static_cast<size_t>(st.width) * st.height * 4);
        // T4/A3：截图读回走三件套（gl_post）——READ FBO / read buffer / glReadPixels
        // 与发射同闭包，开启且有 owner 时投递并阻塞等待；关闭态 / 无 owner 原地执行
        // （逐位一致）。像素与尺寸回填调用线程，可见语义不变。
        auto do_readback = [&] {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            glReadBuffer(GL_BACK);
            glReadPixels(0, 0, st.width, st.height,
                         GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        };
        auto& ex = rhi::opengl::gl_submit_executor::instance();
        if (ex.enabled() && ex.has_owner()) {
            rhi::opengl::gl_post(do_readback);
        } else {
            do_readback();  // 无执行线程/关闭态：原地读回，自证见上
        }
        cap_w = st.width;
        cap_h = st.height;
        if (is_first) cap_first = px;
        cap_last = std::move(px);
        if (is_first) {
            save_bmp24(capture_dir + "/bridge_first.bmp", cap_first, cap_w, cap_h);
        }
        if (is_last && !cap_last.empty()) {
            save_bmp24(capture_dir + "/bridge_last.bmp", cap_last, cap_w, cap_h);
        }
#endif
    }

    // ── 释放 rhi 资源（须先于关窗：DX12 device 由适配器持有）──────────────────
    void release_rhi() {
        cmd.reset();
        cmd_pool.reset();
        vbuf.reset();
        pipeline.reset();
        layout.reset();
        render_pass.reset();
        vs.reset();
        fs.reset();
        owned_dev.reset();
        dev = nullptr;
        res_ready = false;
    }
};

// ==============================================================================
// uiCanvasBridge 对外实现
// ==============================================================================
uiCanvasBridge::uiCanvasBridge() : m_impl(std::make_unique<impl>()) {}
uiCanvasBridge::~uiCanvasBridge() { shutdown(); }

mylib::result<void> uiCanvasBridge::create(uint32_t width, uint32_t height,
                                           const std::string& backend) {
    auto& im = *m_impl;
    if (im.registered) {
        return mylib::result<void>::failure(mylib::error_code::unavailable,
                                            "桥已创建，请先 shutdown()");
    }
    if (width == 0 || height == 0) {
        return mylib::result<void>::failure(mylib::error_code::unavailable,
                                            "width/height 必须非零");
    }

    try {
        std::unique_ptr<ui::ui_window_adapter> adapter;

        // 1. 原生平台窗口（RAII；适配器一律 owns_window=false）
        if (backend == "opengl") {
#ifdef MYLIB_RHI_HAS_OPENGL
            im.is_gl = true;
            im.platform = std::make_unique<sdl2::window>(
                "ui canvas bridge", static_cast<int>(width), static_cast<int>(height),
                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                SDL_WINDOW_SHOWN, win::backend_rendering::opengl);
            adapter = ui::create_opengl_adapter(im.platform.get(), false);
#else
            return mylib::result<void>::failure(mylib::error_code::unsupported,
                                                "本构建未含 OpenGL 后端");
#endif
        } else if (backend == "dx12") {
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
            im.is_gl = false;
            im.platform = std::make_unique<sdl2::window>(
                "ui canvas bridge", static_cast<int>(width), static_cast<int>(height),
                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                SDL_WINDOW_SHOWN, win::backend_rendering::directx12);
            adapter = ui::create_dx12_adapter(im.platform.get(), false);
#else
            return mylib::result<void>::failure(mylib::error_code::unsupported,
                                                "本构建未含 DX12 后端");
#endif
        } else {
            return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                "未知 backend: " + backend);
        }
        if (!adapter) {
            return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                "后端适配器创建失败");
        }

        // 2. 适配器初始化（GL：上下文 make current 并保持；DX12：注入 active device）
        ui::ui_window_adapter_config cfg;
        cfg.clear_color = ui::color(k_bg_rgb, k_bg_rgb, k_bg_rgb, 255);
        if (!adapter->initialize(cfg)) {
            shutdown();   // 释放 im.platform（SDL 窗口 RAII），失败路径不留残骸
            return mylib::result<void>::failure(
                mylib::error_code::unavailable,
                "适配器初始化失败（GL ICD / GPU 环境不可用，属环境问题）");
        }

        // 3. 注册进 window_manager（wm 接管 adapter 所有权）
        auto& wm = ui::window_manager::get();
        im.wid = wm.register_window(std::move(adapter), "canvas_bridge");
        if (!im.wid.is_valid()) {
            shutdown();
            return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                "window_manager 注册失败");
        }
        im.registered = true;
        auto* reg_ctx = wm.get_window_ptr(im.wid);
        if (!reg_ctx) {
            shutdown();
            return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                "注册后取窗口失败");
        }
        im.adapter = reg_ctx->adapter();

        // 4. 场景就绪（register_window 不设 scene 尺寸、不 on_enter，手动补齐）
        auto* ctx = wm.get_window_ptr(im.wid);
        auto& sc  = ctx->get_scene();
        sc.set_size(static_cast<int>(width), static_cast<int>(height));
        sc.on_enter();

        // 5. 挂 canvas（全窗口 bounds）+ 安装模式 A 回调
        auto* cv = sc.add_control_model<ui::control::canvas>();
        if (!cv) {
            shutdown();
            return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                "canvas 控件挂载失败");
        }
        im.canvas_ctrl = cv;
        cv->set_bounds(ui::rect(0, 0, static_cast<int>(width), static_cast<int>(height)));

        // 6. 取 rhi 设备（GL = 适配器 gl_context 自建轻量 device；DX12 = active device）
        im.st.width  = static_cast<int>(width);
        im.st.height = static_cast<int>(height);
        im.st.is_gl  = im.is_gl;   // 观测面如实反映后端（测试断言 stats().is_gl）
#ifdef MYLIB_RHI_HAS_OPENGL
        if (im.is_gl) {
            auto* gl_ad = dynamic_cast<ui::opengl_window_adapter*>(im.adapter);
            if (!gl_ad || !gl_ad->get_gl_context()) { shutdown();
                return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                    "GL 适配器无 gl_context");
            }
            im.owned_dev = gl_ad->get_gl_context()->get_device();
            im.dev = im.owned_dev.get();
        }
#endif
        if (!im.is_gl) {
            im.dev = rhi::get_active_device();   // DX12 适配器 initialize 时注入
            if (!im.dev) { shutdown();
                return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                    "DX12 active device 未注入");
            }
        }
        if (!im.dev) { shutdown();
            return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                "rhi device 获取失败");
        }

        // 7. rhi 图形管线资源（此后回调仅录制提交）
        if (!im.init_rhi_resources()) { shutdown();
            return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                "rhi 资源创建失败（详见日志）");
        }

        // 8. 模式 A 回调：回调内立即经 rhi 画三角形并 submit_and_wait
        impl* bridge = &im;
        cv->set_paint([bridge](ui::ui_renderer*, const ui::rect&, float) {
            try {
                bridge->draw_triangle();
                if (bridge->is_gl) bridge->capture_backbuffer();
            } catch (const std::exception& ex) {
                bridge->st.error_count++;
                print(MES::_err, std::string("<CanvasBridge> 绘制异常: ") + ex.what());
            }
        });

        im.st.created = true;
        print(MES::_inf, "<CanvasBridge> 承接链路建立 backend=" + backend +
              " size=" + std::to_string(width) + "x" + std::to_string(height));
        return mylib::result<void>::success();
    } catch (const std::exception& ex) {
        // sdl2::window 构造失败（GL 上下文创建失败）等异常在此收敛为失败 result
        shutdown();
        return mylib::result<void>::failure(
            mylib::error_code::unavailable,
            std::string("创建异常: ") + ex.what());
    }
}

mylib::result<void> uiCanvasBridge::run_frames(uint32_t frame_count,
                                               const std::string& capture_dir,
                                               uint32_t dwell_ms) {
    auto& im = *m_impl;
    if (!im.registered || !im.st.created) {
        return mylib::result<void>::failure(mylib::error_code::not_initialized,
                                            "未 create() 先调用 run_frames()");
    }
    if (frame_count == 0) {
        return mylib::result<void>::failure(mylib::error_code::unavailable,
                                            "frame_count 必须非零");
    }

    im.capture_dir = capture_dir;
    im.run_total   = frame_count;
    im.frame_seq   = 0;
    // P2-6：重入清空上次截屏痕迹（cap_first/last 属"本次 run"语义，
    // 不清则旧帧像素冒充本次首/末帧断言证据）
    im.cap_first.clear();
    im.cap_last.clear();
    im.cap_w = 0;
    im.cap_h = 0;
    if (im.is_gl && !capture_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(capture_dir, ec);
    }

    try {
        auto& wm = ui::window_manager::get();
        for (uint32_t f = 0; f < frame_count; ++f) {
            wm.process_events();
            auto* ctx = wm.get_window_ptr(im.wid);
            if (!ctx) {
                return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                    "窗口在事件泵中被关闭");
            }
            wm.update(1.0f / 60.0f);
            im.frame_seq = f;

            // —— 拆分渲染（等价 window_context::render，插入截屏窗口）——
            auto* ad = ctx->adapter();
            auto* renderer = (ad && ad->get_ui_context())
                                 ? ad->get_ui_context()->get_renderer() : nullptr;
            if (!renderer) {
                return mylib::result<void>::failure(mylib::error_code::unavailable,
                                                    "ui renderer 不可用");
            }
            ad->begin_frame();                    // GL：make current + 清屏
            ctx->get_scene().render(renderer);    // → canvas 模式 A 回调画三角形
                                                   //   （回调尾 GL 截屏：上下文 current、
                                                   //    GL_BACK 未换，三角形已 submit）
            ad->end_frame();                      // ui 批恒空 → 早退不覆盖
            ad->render_ui();                      // present + swap + done_current
            im.st.frame_count++;
            // 呈现驻留：本帧已 present 上屏，驻留期间画面保持可见，
            // 供肉眼观察逐帧变色（dwell_ms=0 不驻留，链路/DX12 用例不减速）
            if (dwell_ms > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(dwell_ms));
            }
        }
    } catch (const std::exception& ex) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable,
            std::string("帧循环异常: ") + ex.what());
    }

    print(MES::_inf, "<CanvasBridge> 完成 " + std::to_string(frame_count) +
          " 帧 draw=" + std::to_string(im.st.draw_count) +
          " err=" + std::to_string(im.st.error_count));
    return mylib::result<void>::success();
}

void uiCanvasBridge::shutdown() {
    if (!m_impl) return;
    auto& im = *m_impl;
    if (!im.registered && !im.platform) return;
    im.st.created = false;
    // 顺序：先释放 rhi 资源（DX12 device 归适配器），再关窗，最后销毁平台窗口
    // P2-3：帧循环尾 render_ui 已 done_current ⇒ 释放 GL 对象前须重新
    // make_current（同 opengl_window_adapter::render_ui 口径），释放后恢复
    // done_current，避免在无 current 上下文下删 GL 对象（对象泄漏/误删）。
#ifdef MYLIB_RHI_HAS_OPENGL
    rhi::opengl::gl_context* gl_ctx = nullptr;
    if (im.is_gl && im.adapter) {
        auto* gl_ad = dynamic_cast<ui::opengl_window_adapter*>(im.adapter);
        if (gl_ad) gl_ctx = gl_ad->get_gl_context();
    }
    if (gl_ctx) gl_ctx->make_current();
#endif
    im.release_rhi();
#ifdef MYLIB_RHI_HAS_OPENGL
    if (gl_ctx) gl_ctx->done_current();
#endif
    if (im.registered) {
        auto& wm = ui::window_manager::get();
        if (wm.get_window_ptr(im.wid)) wm.close_window(im.wid);
        im.registered = false;
    }
    im.adapter     = nullptr;   // 已随 window_context 析构
    im.canvas_ctrl = nullptr;
    im.platform.reset();
    im.st = canvasBridgeStats{};
    print(MES::_log, "<CanvasBridge> 承接链路已清理");
}

bool uiCanvasBridge::is_created() const { return m_impl->st.created; }

const canvasBridgeStats& uiCanvasBridge::stats() const { return m_impl->st; }

const std::vector<uint8_t>& uiCanvasBridge::first_capture() const {
    return m_impl->cap_first;
}

const std::vector<uint8_t>& uiCanvasBridge::last_capture() const {
    return m_impl->cap_last;
}

int uiCanvasBridge::capture_width() const { return m_impl->cap_w; }

int uiCanvasBridge::capture_height() const { return m_impl->cap_h; }

const rhi::context* uiCanvasBridge::native_context() const {
#ifdef MYLIB_RHI_HAS_OPENGL
    if (m_impl->is_gl && m_impl->adapter) {
        auto* gl_ad = dynamic_cast<ui::opengl_window_adapter*>(m_impl->adapter);
        if (gl_ad) return gl_ad->get_gl_context();
    }
#endif
    // DX12 / 未创建：宿主（context_host）判定面当前仅覆盖 GL 上下文，返回空
    return nullptr;
}

} // namespace engine::core
