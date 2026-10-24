// ==============================================================================
// examples/云杼/模型预览/preview_app.cpp —— 显示段实现（T8）
//
// 照 src/engine/ui_canvas_bridge.cpp 八步母本自写直绘循环（不动 engine 交付面，D2）：
//   force_register_all → create_context_with_fallback(映射枚举) → SDL2 窗口 →
//   ui 适配器 → 取 rhi device → shader → 深度（母本差异①）→ render_pass/layout/pipeline
//   → buffer 上传（mesh_converter 产物，母本差异②）→ 每帧绘制 + 事件泵 → 逆序释放。
// 与母本差异：① 开深度（GL 默认帧缓冲深度附件 + depth_test=true；DX12 r1 见已知边界）；
//   ② 顶点来自 mesh_converter 而非写死三角形。
// SDL2/GL/UI 重头仅本 TU 引入；终端段（main.cpp）不引任何 SDL/GL 头（E2）。
// ==============================================================================

#include "preview_app.h"
#include "mesh_converter.h"

#include "message/print.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

// ── RHI 基础（device / context / 资源公开虚接口）────────────────────────────
#include "rhi/rhi.h"                // backend_type + backend_registry + context（候选注册检查）
#include "rhi/device.h"
#include "rhi/resources.h"
#include "rhi/active_device.h"
#include "rhi/force_register_all.h"
#include "rhi/sdl2/window.h"        // sdl2::window（SDL_MAIN_HANDLED 经 init.h 首行定义）

// ── UI 窗口适配器（提供 window→rhi device + present 通路）────────────────────
#include "UI/Window/adapter/ui_window_adapter.h"

// ── OpenGL（GLEW 经 rhi/opengl 头引入，先于 DX12 段，与母本同序）─────────────
#ifdef MYLIB_RHI_HAS_OPENGL
#include "UI/Window/adapter/opengl_window_adapter.h"
#include "rhi/opengl/gl_context.h"
#include "rhi/opengl/gl_device.h"      // gl_context::get_device() inline 定义
#include "rhi/opengl/gl_pipeline.h"    // create_internal_vao / add_vertex_attribute
#endif

// ── DX12（concrete 路径：begin/end_ui_render_pass，与母本同款）───────────────
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
#include "UI/Window/adapter/dx12_window_adapter.h"
#include "rhi/directx12/dx12_device.h"
#include "rhi/directx12/dx12_command.h"
#endif

// ── engine 模型层（分发器 + 三格式内容）──────────────────────────────────────
#include "engine/asset/model/model_dispatcher.h"
#include "engine/asset/model/model.h"
#include "engine/asset/model/obj_model.h"
#include "engine/asset/model/gltf_model.h"
#include "engine/asset/model/pmx_model.h"

namespace model_preview {

using rhi::asset::mesh_data;

// ==============================================================================
// 着色器源码（内嵌；两后端各自一套）
//   GL：组合源码 "#vertex\n"+vs+"\n#fragment\n"+fs（gl_shader::parse_shader_code 按标记切分）
//   DX12：VS/PS 独立 HLSL，入口 "main"，语义 POSITION0/NORMAL0/TEXCOORD0
// 着色：法线 Lambert + 环境项，输出恒非纯白（基色×[0.15,0.90]），背景为暗色 ⇒ 上屏非纯白。
// 顶点已在 CPU 侧归一到 NDC（fit_to_view）⇒ 无 MVP uniform，规避 DX12 根常量复杂度。
// ==============================================================================
namespace {

#ifdef MYLIB_RHI_HAS_OPENGL
const char* k_vs_glsl = R"(#version 460 core
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 0) out vec3 v_normal;
void main() {
    gl_Position = vec4(in_pos, 1.0);
    v_normal = in_normal;
}
)";
const char* k_fs_glsl = R"(#version 460 core
layout(location = 0) in vec3 v_normal;
layout(location = 0) out vec4 out_color;
void main() {
    vec3 n = v_normal;
    float len = length(n);
    n = (len > 1e-5) ? (n / len) : vec3(0.0, 0.0, 1.0);
    vec3 light_dir = normalize(vec3(0.35, 0.65, 0.65));
    float diff = max(dot(n, light_dir), 0.0);
    float shade = 0.15 + 0.72 * diff;      // [0.15, 0.87] 非纯白
    vec3 base = vec3(0.55, 0.72, 0.95);    // 淡蓝基色
    out_color = vec4(base * shade, 1.0);
}
)";
#endif

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
const char* k_vs_hlsl = R"(
struct VSInput {
    float3 pos    : POSITION0;
    float3 normal : NORMAL0;
    float2 uv     : TEXCOORD0;
};
struct PSInput {
    float4 pos    : SV_POSITION;
    float3 normal : NORMAL0;
};
PSInput main(VSInput input) {
    PSInput o;
    o.pos    = float4(input.pos, 1.0);
    o.normal = input.normal;
    return o;
}
)";
const char* k_fs_hlsl = R"(
struct PSInput {
    float4 pos    : SV_POSITION;
    float3 normal : NORMAL0;
};
float4 main(PSInput input) : SV_TARGET {
    float3 n = input.normal;
    float len = length(n);
    n = (len > 1e-5) ? (n / len) : float3(0.0, 0.0, 1.0);
    float3 light_dir = normalize(float3(0.35, 0.65, 0.65));
    float diff = max(dot(n, light_dir), 0.0);
    float shade = 0.15 + 0.72 * diff;
    float3 base = float3(0.55, 0.72, 0.95);
    return float4(base * shade, 1.0);
}
)";
#endif

/// 画布背景 = 暗色（模型着色恒亮于背景 ⇒ 非纯白非背景）
constexpr int k_bg_rgb = 18;

/// 一条绘制范围（合并顶点/索引缓冲后的绝对区间 + 顶点基址，draw_indexed vertex_offset）
struct draw_range {
    uint32_t first_index;
    uint32_t index_count;
    int32_t  vertex_base;
};

/// 把多个 mesh_data 合并为单顶点/索引缓冲，并登记每条绘制范围
void build_merged(const std::vector<mesh_data>& meshes, mesh_data& merged,
                  std::vector<draw_range>& ranges) {
    for (const auto& m : meshes) {
        const auto vbase = static_cast<uint32_t>(merged.vertices.size());
        const auto ibase = static_cast<uint32_t>(merged.indices.size());
        merged.vertices.insert(merged.vertices.end(), m.vertices.begin(), m.vertices.end());
        merged.indices.insert(merged.indices.end(), m.indices.begin(), m.indices.end());
        if (m.sub_meshes.empty()) {
            ranges.push_back({ibase, static_cast<uint32_t>(m.indices.size()),
                              static_cast<int32_t>(vbase)});
        } else {
            for (const auto& sm : m.sub_meshes) {
                ranges.push_back({ibase + sm.index_start, sm.index_count,
                                  static_cast<int32_t>(vbase + sm.vertex_start)});
            }
        }
    }
}

/// 适配视口（D7 扩展点同款 CPU 侧变换）：居中 → 固定俯仰/偏航旋转 → 缩放到 NDC。
/// 无投影矩阵即可让任意尺度模型落在可视区；法线随同一旋转（等比缩放保持方向）。
void fit_to_view(mesh_data& m) {
    if (m.vertices.empty()) return;
    glm::vec3 bmin(1e30f), bmax(-1e30f);
    for (const auto& v : m.vertices) {
        bmin = glm::min(bmin, v.position);
        bmax = glm::max(bmax, v.position);
    }
    const glm::vec3 center = (bmin + bmax) * 0.5f;
    glm::vec3 half = (bmax - bmin) * 0.5f;
    float maxhalf = std::max(half.x, std::max(half.y, half.z));
    if (maxhalf < 1e-6f) maxhalf = 1.0f;
    const float scale = 0.82f / maxhalf;

    const float pitch = glm::radians(-24.0f);
    const float yaw   = glm::radians(36.0f);
    const glm::mat4 roty = glm::rotate(glm::mat4(1.0f), yaw,   glm::vec3(0, 1, 0));
    const glm::mat4 rotx = glm::rotate(glm::mat4(1.0f), pitch, glm::vec3(1, 0, 0));
    const glm::mat3 rot  = glm::mat3(roty * rotx);

    for (auto& v : m.vertices) {
        v.position = rot * ((v.position - center) * scale);
        const float nlen = glm::length(v.normal);
        v.normal = (nlen > 1e-5f) ? (rot * (v.normal / nlen)) : glm::vec3(0, 0, 1);
    }
    m.calculate_bounds();
}

#ifdef MYLIB_RHI_HAS_OPENGL
// 24bpp BMP 落盘（冒烟末帧截图证据；glReadPixels 底行序 = BMP 自下而上序 → 直写正立）
#pragma pack(push, 1)
struct bmp_fh { uint16_t t; uint32_t s; uint16_t r1, r2; uint32_t off; };
struct bmp_ih { uint32_t sz; int32_t w, h; uint16_t pl, bc; uint32_t comp, is; int32_t xp, yp; uint32_t cu, ci; };
#pragma pack(pop)
bool save_bmp24(const std::string& path, const std::vector<uint8_t>& rgba, int w, int h) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    const uint32_t stride = (static_cast<uint32_t>(w) * 3u + 3u) & ~3u;
    const uint32_t imgsz = stride * static_cast<uint32_t>(h);
    bmp_fh fh{}; fh.t = 0x4D42; fh.s = sizeof(bmp_fh) + sizeof(bmp_ih) + imgsz;
    fh.off = sizeof(bmp_fh) + sizeof(bmp_ih);
    bmp_ih ih{}; ih.sz = sizeof(bmp_ih); ih.w = w; ih.h = h; ih.pl = 1; ih.bc = 24;
    ih.is = imgsz; ih.xp = ih.yp = 2835;
    out.write(reinterpret_cast<const char*>(&fh), sizeof(fh));
    out.write(reinterpret_cast<const char*>(&ih), sizeof(ih));
    std::vector<uint8_t> row(stride, 0);
    for (int y = 0; y < h; ++y) {
        const uint8_t* src = rgba.data() + static_cast<size_t>(y) * w * 4;
        uint8_t* dst = row.data();
        for (int x = 0; x < w; ++x) { dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst += 3; src += 4; }
        out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(stride));
    }
    return out.good();
}

/// 冒烟末帧 GL 截图：读默认帧缓冲（GL_BACK，present 前）落 %TEMP%，供「非纯白」人工复核
std::string capture_gl_bmp(int w, int h) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
    const std::string path = (dir / "model_preview_gl_last.bmp").string();
    save_bmp24(path, px, w, h);
    return path;
}
#endif

} // namespace

// ==============================================================================
// map_backend —— 后端字符串映射表（写死，三键外 → false / D6）
// ==============================================================================
bool map_backend(const std::string& s, rhi::backend_type& out) {
    if (s == "auto") { out = rhi::backend_type::none;      return true; }
    if (s == "dx12") { out = rhi::backend_type::directx12; return true; }
    if (s == "gl")   { out = rhi::backend_type::opengl;    return true; }
    return false;
}

// ==============================================================================
// run —— 显示段主入口（八步直绘循环）
// ==============================================================================
int run(const std::string& u8_path, engine::asset::modelFormat format,
        const std::string& backend_str, int max_frames) {

    // 0. 后端字符串映射（三键外 = invalid_argument，直接报错返回非零，D6）
    rhi::backend_type wanted = rhi::backend_type::none;
    if (!map_backend(backend_str, wanted)) {
        print(MES::_err, "<模型预览> 未知后端: " + backend_str + "（应为 auto/dx12/gl）");
        return 2;
    }

    // 1. 显式注册全部已构建后端（force_register_all 唯一公开入口）
    rhi::force_register_all();

    // 2. 候选后端（回退口径对齐 E4/D6：auto=Win dx12→gl；dx12=dx12→gl；gl=仅 gl）。
    //    【实测修正】不走 create_context_with_fallback 的 headless 探针：本构建里
    //    mylib_rhi_opengl 的 gl_context::initialize() 无窗口模式需 USE_GLFW（未启用）
    //    ⇒ 探针恒返回 nullptr，会把 SDL 可用的 GL 一并误拒。改为「适配器 initialize
    //    即真实校验」，在适配器层实现同一回退语义（首个初始化成功的候选胜出）。
    std::vector<rhi::backend_type> candidates;
    if (wanted == rhi::backend_type::directx12) {
        candidates = { rhi::backend_type::directx12, rhi::backend_type::opengl };
    } else if (wanted == rhi::backend_type::opengl) {
        candidates = { rhi::backend_type::opengl };
    } else {   // auto（none）
#if defined(_WIN32) || defined(_WIN64)
        candidates = { rhi::backend_type::directx12, rhi::backend_type::opengl };
#else
        candidates = { rhi::backend_type::opengl };
#endif
    }
    {
        auto& reg = rhi::backend_registry::instance();
        std::vector<rhi::backend_type> filtered;
        for (auto bt : candidates) {
            if (reg.is_backend_registered(bt)) filtered.push_back(bt);
        }
        candidates = std::move(filtered);
    }
    if (candidates.empty()) {
        print(MES::_err, "<模型预览> 无已注册的渲染后端（" + backend_str + "）");
        return 3;
    }

    // 3. 模型分发器（实例活在 run 内）+ acquire（配对契约：成功必配一次 release）
    engine::asset::modelDispatcher dispatcher;
    auto acq = dispatcher.acquire(u8_path, format);
    if (!acq.ok() || !acq.value()) {
        print(MES::_err, "<模型预览> acquire 失败: " + acq.message());
        return 4;
    }
    engine::asset::model* model = acq.value();

    // 4. 模型内容 → 多网格（按格式向下转型 + mesh_converter 四入口）
    std::vector<mesh_data> meshes;
    switch (model->format()) {
        case engine::asset::modelFormat::obj: {
            auto* om = dynamic_cast<engine::asset::objModel*>(model);
            if (om) meshes.push_back(model_preview::convert(om->document()));
            break;
        }
        case engine::asset::modelFormat::gltf:
        case engine::asset::modelFormat::glb: {
            auto* gm = dynamic_cast<engine::asset::gltfModel*>(model);
            if (gm) meshes = model_preview::convert(gm->scene());   // 多 primitive → 多网格
            break;
        }
        case engine::asset::modelFormat::pmx: {
            // 目录组 → 多成员；单文件 → 单网格
            if (auto* grp = dynamic_cast<engine::asset::pmxGroupModel*>(model)) {
                meshes = model_preview::convert(*grp);
            } else if (auto* pm = dynamic_cast<engine::asset::pmxModel*>(model)) {
                meshes.push_back(model_preview::convert(pm->document()));
            }
            break;
        }
        default:
            break;
    }
    if (meshes.empty()) {
        print(MES::_err, "<模型预览> 模型无网格内容（或格式不支持）: " + u8_path);
        dispatcher.release(model);
        return 5;
    }

    // 5. 合并为单顶点/索引缓冲 + 绘制范围 + 适配视口
    mesh_data merged("preview_merged");
    std::vector<draw_range> ranges;
    build_merged(meshes, merged, ranges);
    fit_to_view(merged);
    if (merged.vertices.empty() || merged.indices.empty()) {
        print(MES::_err, "<模型预览> 合并后网格为空");
        dispatcher.release(model);
        return 5;
    }

    int rc = 0;
    // 6. 开窗（SDL2）+ 适配器 + rhi 资源 + 帧循环；失败收敛为 rc，统一清理
    try {
        // 原生平台窗口（RAII；适配器 owns_window=false）——按候选顺序尝试，首个成功者胜出
        std::unique_ptr<sdl2::window> platform;
        std::unique_ptr<ui::ui_window_adapter> adapter;
#ifdef MYLIB_RHI_HAS_OPENGL
        std::unique_ptr<rhi::device> owned_dev;   // GL：适配器 gl_context 自建轻量 device
#endif
        rhi::device* dev = nullptr;
        bool is_gl = false;

        constexpr int kW = 800, kH = 600;
        ui::ui_window_adapter_config cfg;
        cfg.clear_color = ui::color(k_bg_rgb, k_bg_rgb, k_bg_rgb, 255);
        cfg.enable_vsync = (max_frames == 0);   // 冒烟不锁垂直同步，加速
        cfg.enable_depth_test = false;          // 深度由本 TU 直绘路径自管（避免适配器 UI 深度开关干扰）

        for (rhi::backend_type bt : candidates) {
            try {
                platform.reset();
                adapter.reset();
                is_gl = (bt == rhi::backend_type::opengl);
                const char* bname = is_gl ? "gl" : "dx12";
#ifdef MYLIB_RHI_HAS_OPENGL
                if (is_gl) {
                    // GL：请求默认帧缓冲带深度附件（母本未设；T8 开深度所需，显式 24）
                    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
                    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
                    platform = std::make_unique<sdl2::window>(
                        "云杼·模型预览", kW, kH, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                        SDL_WINDOW_SHOWN, win::backend_rendering::opengl);
                    adapter = ui::create_opengl_adapter(platform.get(), false);
                }
#endif
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
                if (!is_gl) {
                    platform = std::make_unique<sdl2::window>(
                        "云杼·模型预览", kW, kH, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                        SDL_WINDOW_SHOWN, win::backend_rendering::directx12);
                    adapter = ui::create_dx12_adapter(platform.get(), false);
                }
#endif
                if (!adapter) {
                    print(MES::_war, std::string("<模型预览> 后端 ") + bname + " 适配器创建失败，尝试下一候选");
                    continue;
                }
                if (adapter->initialize(cfg)) {
                    break;   // 成功：is_gl/platform/adapter 定型
                }
                print(MES::_war, std::string("<模型预览> 后端 ") + bname + " 适配器初始化失败，尝试下一候选");
                adapter->shutdown();
                adapter.reset();
                platform.reset();
            } catch (const std::exception& ex) {
                // sdl2::window 构造抛异常（如 GL 上下文创建失败）：记为该候选失败，继续回退
                print(MES::_war, std::string("<模型预览> 后端创建异常: ") + ex.what());
                adapter.reset();
                platform.reset();
                continue;
            }
        }
        if (!adapter || !adapter->is_initialized()) {
            print(MES::_err, "<模型预览> 所有候选后端均不可用（" + backend_str +
                  "）：GL ICD / GPU 环境不可用（属环境问题）");
            dispatcher.release(model);
            return 3;
        }

        // 取 rhi device（GL = 适配器 gl_context 自建；DX12 = active device）
#ifdef MYLIB_RHI_HAS_OPENGL
        if (is_gl) {
            auto* gl_ad = dynamic_cast<ui::opengl_window_adapter*>(adapter.get());
            if (!gl_ad || !gl_ad->get_gl_context()) {
                print(MES::_err, "<模型预览> GL 适配器无 gl_context");
                adapter->shutdown();
                dispatcher.release(model);
                return 3;
            }
            owned_dev = gl_ad->get_gl_context()->get_device();
            dev = owned_dev.get();
        }
#endif
        if (!is_gl) {
            dev = rhi::get_active_device();
        }
        if (!dev) {
            print(MES::_err, "<模型预览> rhi device 获取失败");
            adapter->shutdown();
            dispatcher.release(model);
            return 3;
        }

        const bool is_dx = (dev->get_backend_type() == rhi::backend_type::directx12);

        // ── rhi 图形管线资源（一次建好，跨帧复用）────────────────────────────
        std::unique_ptr<rhi::shader> vs, fs;
        std::unique_ptr<rhi::render_pass> render_pass;
        std::unique_ptr<rhi::pipeline_layout> layout;
        std::unique_ptr<rhi::graphics_pipeline> pipeline;
        std::unique_ptr<rhi::buffer> vbuf, ibuf;
        std::unique_ptr<rhi::command_pool> cmd_pool;
        std::unique_ptr<rhi::command_buffer> cmd;

        // shader（GL 组合源码一次编译 / DX12 VS+PS 独立编译）
        if (is_dx) {
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
            vs = dev->create_shader(k_vs_hlsl, "main");
            fs = dev->create_shader(k_fs_hlsl, "main");
            if (!vs || !fs) { print(MES::_err, "<模型预览> DX12 着色器编译失败"); rc = 6; }
#endif
        } else {
#ifdef MYLIB_RHI_HAS_OPENGL
            const std::string combined = std::string("#vertex\n") + k_vs_glsl +
                                         "\n#fragment\n" + k_fs_glsl;
            vs = dev->create_shader(combined, "main");
            if (!vs) { print(MES::_err, "<模型预览> GL 着色器编译失败"); rc = 6; }
#endif
        }

        // render_pass（RGBA8；DX12 直绘经 begin_ui_render_pass 自带清屏，此处仅定格式）
        if (rc == 0) {
            rhi::render_pass_create_info rp;
            rp.attachments.push_back({});
            rp.attachments[0].format         = rhi::texture_format::r8g8b8a8_unorm;
            rp.attachments[0].color_load_op  = rhi::load_op::load;
            rp.attachments[0].color_store_op = rhi::store_op::store;
            render_pass = dev->create_render_pass(rp);
            layout = dev->create_pipeline_layout();
        }

        // graphics_pipeline（vertex_input 三属性 + index u32；深度 = 母本差异①）
        if (rc == 0) {
            rhi::graphics_pipeline_create_info info;
            info.name = "model_preview";
            info.vertex_input.bindings.push_back(
                {0, sizeof(rhi::asset::vertex), false});
            info.vertex_input.attributes.push_back(
                {0, 0, rhi::vertex_format::float32x3, offsetof(rhi::asset::vertex, position)});
            info.vertex_input.attributes.push_back(
                {1, 0, rhi::vertex_format::float32x3, offsetof(rhi::asset::vertex, normal)});
            info.vertex_input.attributes.push_back(
                {2, 0, rhi::vertex_format::float32x2, offsetof(rhi::asset::vertex, tex_coord)});
            info.input_assembly.topology           = rhi::primitive_topology::triangle_list;
            info.viewport_state                    = {0, 0, (float)kW, (float)kH, 0.0f, 1.0f};
            info.rasterization.cull_mode_          = rhi::cull_mode::none;   // 预览不剔除（PMX 顺/逆混合）
            info.rasterization.front_face_         = rhi::front_face::counter_clockwise;
            info.rasterization.polygon_mode_       = rhi::polygon_mode::fill;
            info.rasterization.line_width          = 1.0f;
            info.multisample.rasterization_samples = 1;
            // 深度（差异①）：GL 开真深度遮挡；DX12 r1 直绘经 begin_ui_render_pass 无深度附件，
            //   故 DX12 保持 depth_test=false（已知边界，见手册/检查点——降级不崩）。
            info.depth_stencil.depth_test_enable  = is_gl;
            info.depth_stencil.depth_write_enable = is_gl;
            info.depth_stencil.depth_compare_op   = rhi::compare_op::less;
            rhi::color_blend_attachment_state blend;   // 不混合（几何不透明）
            blend.blend_enable = false;
            info.color_blend.attachments.push_back(blend);
            info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);
            info.rendering.depth_attachment_format =
                is_gl ? rhi::texture_format::d32_float : rhi::texture_format::none;

            pipeline = dev->create_graphics_pipeline(
                info, vs.get(), is_dx ? fs.get() : nullptr, layout.get(), render_pass.get());
            if (!pipeline) { print(MES::_err, "<模型预览> 创建图形管线失败"); rc = 6; }
        }

        // 顶点/索引缓冲（host_visible：一次 map 上传静态几何）
        if (rc == 0) {
            vbuf = dev->create_buffer(merged.get_vertex_data_size(), rhi::buffer_type::vertex,
                                      rhi::buffer_usage::vertex_buffer,
                                      rhi::memory_property::host_visible);
            ibuf = dev->create_buffer(merged.get_index_data_size(), rhi::buffer_type::index,
                                      rhi::buffer_usage::index_buffer,
                                      rhi::memory_property::host_visible);
            if (!vbuf || !ibuf) { print(MES::_err, "<模型预览> 创建顶点/索引缓冲失败"); rc = 6; }
            else {
                void* vp = vbuf->map();
                void* ip = ibuf->map();
                if (!vp || !ip) { print(MES::_err, "<模型预览> 缓冲 map 失败"); rc = 6; }
                else {
                    std::memcpy(vp, merged.vertices.data(), merged.get_vertex_data_size());
                    std::memcpy(ip, merged.indices.data(), merged.get_index_data_size());
                    vbuf->unmap();
                    ibuf->unmap();
                }
            }
        }

        // GL：手工 VAO 顶点属性（先绑 VBO 再 attrib——母本教训；每 mesh 复用同 VAO，
        //   帧内绑定 vbuf 后重述属性以捕获本缓冲，见帧循环）
        if (rc == 0 && is_gl) {
#ifdef MYLIB_RHI_HAS_OPENGL
            auto* gl_pipe = dynamic_cast<rhi::opengl::gl_graphics_pipeline*>(pipeline.get());
            auto* gl_vbuf = dynamic_cast<rhi::opengl::gl_buffer*>(vbuf.get());
            if (gl_pipe && gl_vbuf) {
                glBindBuffer(GL_ARRAY_BUFFER, gl_vbuf->get_gl_buffer());
                gl_pipe->create_internal_vao();
                gl_pipe->add_vertex_attribute(0, 3, sizeof(rhi::asset::vertex),
                                              offsetof(rhi::asset::vertex, position), GL_FLOAT);
                gl_pipe->add_vertex_attribute(1, 3, sizeof(rhi::asset::vertex),
                                              offsetof(rhi::asset::vertex, normal), GL_FLOAT);
                gl_pipe->add_vertex_attribute(2, 2, sizeof(rhi::asset::vertex),
                                              offsetof(rhi::asset::vertex, tex_coord), GL_FLOAT);
                glBindBuffer(GL_ARRAY_BUFFER, 0);
            } else {
                print(MES::_err, "<模型预览> GL VAO 配置失败（concrete 类型转换失败）"); rc = 6;
            }
#endif
        }

        // 命令池/命令缓冲（跨帧复用）
        if (rc == 0) {
            cmd_pool = dev->create_command_pool();
            if (cmd_pool) cmd = cmd_pool->create_command_buffer();
            if (!cmd) { print(MES::_err, "<模型预览> 创建命令缓冲区失败"); rc = 6; }
        }

        // ── 事件泵退出标志（ESC / 关窗 / 退出）───────────────────────────────
        bool quit = false;
        if (auto* ed = platform->get_event_dispatcher()) {
            ed->on_window_close([&quit](win::window_close_event&) { quit = true; });
            ed->on_quit([&quit](win::quit_event&) { quit = true; });
            ed->on_key_down([&quit](win::key_down_event& e) {
                if (e.get_keycode() == 27) quit = true;   // ESC
            });
        }

        // ── 帧循环 ────────────────────────────────────────────────────────────
        int frames = 0;
        while (!quit) {
            platform->process_events();          // 事件泵（ESC/关窗置 quit）
            adapter->begin_frame();              // GL：make current + 清屏颜色；DX12：ui begin

            if (is_gl) {
#ifdef MYLIB_RHI_HAS_OPENGL
                // 深度清屏（母本差异①；默认帧缓冲带深度附件，见 SDL_GL_DEPTH_SIZE）
                glClearDepth(1.0);
                glDepthMask(GL_TRUE);
                glClear(GL_DEPTH_BUFFER_BIT);
#endif
            }

            // 录制 + 提交（单命令缓冲；DX12 经 begin_ui_render_pass 开合后缓冲）
            cmd->begin();
            cmd->set_viewport(0.0f, 0.0f, (float)kW, (float)kH);
            cmd->bind_graphics_pipeline(pipeline.get(), layout.get());

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
            rhi::directx12::dx12_command_buffer* dx_cmd = nullptr;
            ID3D12Resource* dx_bb = nullptr;
            if (is_dx) {
                auto* dx_dev = dynamic_cast<rhi::directx12::dx12_device*>(dev);
                dx_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmd.get());
                if (!dx_dev || !dx_cmd) throw std::runtime_error("DX12 concrete 类型转换失败");
                dx_bb = dx_dev->get_back_buffer();
                if (!dx_bb) throw std::runtime_error("DX12 back buffer 为空");
                const float clear[4] = { k_bg_rgb/255.0f, k_bg_rgb/255.0f, k_bg_rgb/255.0f, 1.0f };
                cmd->set_scissor(0, 0, (uint32_t)kW, (uint32_t)kH);
                dx_cmd->begin_ui_render_pass(dx_bb, dx_dev->get_back_buffer_rtv(), clear);
            }
#endif

            // 绑定顶点/索引缓冲并逐范围绘制（单缓冲 + draw_indexed vertex_offset）
            // GL：setup 期 VAO 已捕获 vbuf，绑定后直接绘制即可（索引缓冲进 VAO 状态）
            cmd->bind_vertex_buffer(0, *vbuf, 0, sizeof(rhi::asset::vertex));
            cmd->bind_index_buffer(*ibuf, 0, rhi::index_type::uint32);
            for (const auto& r : ranges) {
                if (r.index_count == 0) continue;
                cmd->draw_indexed(r.index_count, 1, r.first_index, r.vertex_base, 0);
            }

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
            if (is_dx && dx_cmd && dx_bb) {
                dx_cmd->end_ui_render_pass(dx_bb);   // RENDER_TARGET → PRESENT
            }
#endif
            cmd->end();
            if (!cmd->submit_and_wait()) {
                print(MES::_war, "<模型预览> submit_and_wait 失败");
            }

#ifdef MYLIB_RHI_HAS_OPENGL
            // 冒烟末帧 GL 截图（present 前，GL_BACK 已含本帧几何；证据供「非纯白」复核）
            if (is_gl && max_frames > 0 && frames + 1 == max_frames) {
                const std::string shot = capture_gl_bmp(kW, kH);
                print(MES::_inf, "<模型预览> GL 截图: " + shot);
            }
#endif

            adapter->end_frame();       // ui 批恒空
            adapter->render_ui();       // present + swap（GL 另 done_current）
            ++frames;

            if (max_frames > 0 && frames >= max_frames) break;   // 冒烟：渲染 N 帧退出
        }
        print(MES::_inf, "<模型预览> 渲染完成 " + std::to_string(frames) + " 帧，backend=" +
              std::string(is_gl ? "opengl" : "directx12"));

        // ── 逆序释放 rhi 资源（先于关窗；GL 需上下文 current 才能删 GL 对象，母本 P2-3）──
#ifdef MYLIB_RHI_HAS_OPENGL
        rhi::opengl::gl_context* gl_ctx = nullptr;
        if (is_gl) {
            auto* gl_ad = dynamic_cast<ui::opengl_window_adapter*>(adapter.get());
            if (gl_ad) gl_ctx = gl_ad->get_gl_context();
        }
        if (gl_ctx) gl_ctx->make_current();
#endif
        cmd.reset();
        cmd_pool.reset();
        vbuf.reset();
        ibuf.reset();
        pipeline.reset();
        layout.reset();
        render_pass.reset();
        vs.reset();
        fs.reset();
#ifdef MYLIB_RHI_HAS_OPENGL
        owned_dev.reset();
        if (gl_ctx) gl_ctx->done_current();
#endif
        // 关窗（DX12 device 归适配器；GL 上下文随适配器析构）
        adapter->shutdown();
        platform.reset();

    } catch (const std::exception& ex) {
        print(MES::_err, std::string("<模型预览> 显示段异常: ") + ex.what());
        rc = 7;
    }

    // 7. release(model*) 配对（borrow 归零，指针随即失效）
    dispatcher.release(model);
    return rc;
}

} // namespace model_preview
