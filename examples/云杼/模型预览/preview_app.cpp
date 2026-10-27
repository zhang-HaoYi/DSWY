// ==============================================================================
// examples/云杼/模型预览/preview_app.cpp —— 显示段实现（T8 + T9）
//
// 照 src/engine/ui_canvas_bridge.cpp 八步母本自写直绘循环（不动 engine 交付面，D2）：
//   force_register_all → create_context_with_fallback(映射枚举) → SDL2 窗口 →
//   ui 适配器 → 取 rhi device → shader → 深度 → render_pass/layout/pipeline
//   → buffer 上传（mesh_converter 产物）→ 每帧绘制 + 事件泵 → 逆序释放。
// 与母本差异：① 开深度（两后端对称：D3 深度资源归 rhi 的 dx12_context 持有）；
//   ② 顶点来自 mesh_converter 而非写死三角形；③ 贴图（T9）；④ 交互操控（T9）。
// SDL2/GL/UI 重头仅本 TU 引入；终端段（main.cpp）不引任何 SDL/GL 头（E2）。
//
// ===== T9 四项改造（顺序不可颠倒，z 修复必须在开深度之前）=====
//   ① z 口径修复（D13）：HLSL VS 输出 float4(pos.xy, pos.z*0.5+0.5, 1.0)
//      —— DX12 裁剪空间 z∈[0,w]，而 fit_to_view 产出 NDC z≈±0.82 ⇒ 原先
//      z<0 的那一半几何被裁掉。**只改 HLSL**，GLSL 保持原样（GL 是 [-1,1]）。
//   ② DX12 深度（E1/D3）：depth_test/write=true + depth_attachment_format=d32_float
//      + begin_ui_render_pass(..., true)；深度资源由 dx12_context 持有。
//   ③ PMX 贴图（E2/E3）：engine 解码 → create_texture/upload_data → 逐 draw 绑槽；
//      着色器 UV 采样 × diffuse + alpha cutoff(D15/D16)。
//   ④ 操控（E6/D18）与组平行排布（E7/D22）：CPU 侧重算顶点 + example 层排布。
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
#include <unordered_map>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <dbghelp.h>   // T9 临时诊断件（VEH 栈符号化，T9_DIAG=1 时才走）
#endif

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
#include "rhi/opengl/gl_shader.h"     // get_gl_program / get_uniform_location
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

namespace {

#ifdef _WIN32
// ===== T9 临时诊断件（T9 定位用，受 T9_DIAG/T9_SIMULATE_INPUT/T9_NO_DEPTH 门控，默认不生效）：捕获访问违例并打印故障点 + 符号化调用栈 =====
LONG WINAPI t9_veh(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord &&
        ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        const auto* rec = ep->ExceptionRecord;
        const void* addr = reinterpret_cast<const void*>(rec->ExceptionInformation[1]);
        const void* op   = reinterpret_cast<const void*>(rec->ExceptionInformation[2]);
        char buf[512];
        const int n = _snprintf(buf, sizeof(buf),
            "[T9_VEH] 访问违例: 故障地址=%p 指令地址=%p 读=%d 写=%d\n",
            addr, op,
            (rec->ExceptionInformation[0] == 0) ? 1 : 0,
            (rec->ExceptionInformation[0] == 1) ? 1 : 0);
        fwrite(buf, 1, static_cast<size_t>(n), stderr);
        fflush(stderr);

        // 符号化调用栈
        // ⚠️ 必须用 ep->ContextRecord（异常发生点的上下文）；
        //    RtlCaptureContext 抓的是 VEH 自己的上下文 ⇒ 栈会失真。
        HANDLE hProcess = GetCurrentProcess();
        HANDLE hThread  = GetCurrentThread();
        CONTEXT ctx;
        memset(&ctx, 0, sizeof(ctx));
        if (ep->ContextRecord) {
            ctx = *ep->ContextRecord;
        } else {
            ctx.ContextFlags = CONTEXT_FULL;
            RtlCaptureContext(&ctx);
        }

        STACKFRAME64 sf;
        memset(&sf, 0, sizeof(sf));
        sf.AddrPC.Offset = ctx.Rip;
        sf.AddrPC.Mode = AddrModeFlat;
        sf.AddrFrame.Offset = ctx.Rbp;
        sf.AddrFrame.Mode = AddrModeFlat;
        sf.AddrStack.Offset = ctx.Rsp;
        sf.AddrStack.Mode = AddrModeFlat;

        SymInitialize(hProcess, nullptr, TRUE);
        for (int i = 0; i < 20; ++i) {
            if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, hProcess, hThread, &sf,
                             &ctx, nullptr, SymFunctionTableAccess64,
                             SymGetModuleBase64, nullptr)) {
                break;
            }
            if (sf.AddrPC.Offset == 0) break;
            char sym[256] = {0};
            DWORD64 disp = 0;
            if (SymFromAddr(hProcess, sf.AddrPC.Offset, &disp, (SYMBOL_INFO*)sym)) {
                fprintf(stderr, "[T9_STACK] #%d %p %s+0x%llx\n", i,
                        (void*)sf.AddrPC.Offset, sym, (unsigned long long)disp);
            } else {
                // 无符号 ⇒ 报出所在模块名 + 偏移（系统 DLL 常用）
                HMODULE mod = nullptr;
                GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    (LPCSTR)sf.AddrPC.Offset, &mod);
                char modname[MAX_PATH] = {0};
                if (mod) GetModuleFileNameA(mod, modname, MAX_PATH);
                fprintf(stderr, "[T9_STACK] #%d %p [%s +0x%llx]\n", i,
                        (void*)sf.AddrPC.Offset, modname,
                        (unsigned long long)(sf.AddrPC.Offset - (DWORD64)mod));
            }
            fflush(stderr);
        }
        SymCleanup(hProcess);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
void t9_install_veh() {
    if (std::getenv("T9_DIAG") == nullptr) return;   // 默认关
    AddVectoredExceptionHandler(1, t9_veh);
}
#else
void t9_install_veh() {}
#endif

// ==============================================================================
// 着色器源码（内嵌；两后端各自一套）
//   GL：组合源码 "#vertex\n"+vs+"\n#fragment\n"+fs（gl_shader::parse_shader_code 按标记切分）
//   DX12：VS/PS 独立 HLSL，入口 "main"，语义 POSITION0/NORMAL0/TEXCOORD0
// 着色：法线 Lambert + 环境项，输出恒非纯白（基色×[0.30,1.00]），背景为暗色 ⇒ 上屏非纯白。
// 顶点已在 CPU 侧归一到 NDC（fit_to_view）⇒ 无 MVP uniform，规避 DX12 根常量复杂度。
//
// ===== T9：贴图与材质色 =====
//   · UV 传入片元；采样 u_texture（槽 0）→ albedo = tex × diffuse。
//   · alpha cutoff：两后端统一 `if (albedo.a < 0.5) discard;`（D16；两后端行为一致）。
//   · **无贴图材质**回退到 1×1 白纹理（D15）⇒ 着色器单一路径、无分支、DX12 少一个 PSO 变体。
//   · DX12 的 diffuse 走**根常量 b0**（VS 声明 cbuffer，PS 经插值器接收）：
//     根签名的根常量项 ShaderVisibility = VERTEX（D2 约束，不得动根签名），
//     故 cbuffer 只能声明在 VS；PS 的输入结构须与 VS 输出结构逐语义对齐。
//   · GL 的 diffuse 是普通 uniform（u_diffuse），由 example 用 glProgramUniform4f 直写。
// ==============================================================================

#ifdef MYLIB_RHI_HAS_OPENGL
const char* k_vs_glsl = R"(#version 460 core
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 0) out vec3 v_normal;
layout(location = 1) out vec2 v_uv;
void main() {
    gl_Position = vec4(in_pos, 1.0);
    v_normal = in_normal;
    v_uv = in_uv;
}
)";
const char* k_fs_glsl = R"(#version 460 core
layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec2 v_uv;
uniform sampler2D u_texture;
uniform vec4 u_diffuse;
layout(location = 0) out vec4 out_color;
void main() {
    vec4 albedo = texture(u_texture, v_uv) * u_diffuse;
    if (albedo.a < 0.5) discard;
    vec3 n = v_normal;
    float len = length(n);
    n = (len > 1e-5) ? (n / len) : vec3(0.0, 0.0, 1.0);
    vec3 light_dir = normalize(vec3(0.35, 0.65, 0.65));
    float diff = max(dot(n, light_dir), 0.0);
    // 色调基底：近白微蓝（R/G 恒 < 1 ⇒ 输出恒非纯白，仍满足「非纯白」证据口径）
    vec3 base = vec3(0.85, 0.90, 1.0);
    float shade = 0.30 + 0.70 * diff;      // [0.30, 1.00]
    out_color = vec4(base * shade * albedo.rgb, 1.0);
}
)";
#endif

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
const char* k_vs_hlsl = R"(
cbuffer PreviewParams : register(b0) {
    // 根常量 b0 的可见性被 DX12 根签约定为 **仅 VERTEX**（D2 约束，不得动根签名）
    // ⇒ cbuffer 只能声明在 VS；PS 的 diffuse 经插值器接收。
    // 布局：4 个 float4 槽（root constants 固定 16×32bit）；diffuse 取 u_params[0]。
    float4 u_params[4];
};
struct VSInput {
    float3 pos    : POSITION0;
    float3 normal : NORMAL0;
    float2 uv     : TEXCOORD0;
};
struct PSInput {
    float4 pos     : SV_Position;
    float3 normal  : NORMAL0;
    float2 uv      : TEXCOORD0;
    float4 diffuse : COLOR0;
};
PSInput main(VSInput input) {
    PSInput o;
    // T9 z 口径修复：DX12 裁剪空间 z∈[0,w]，NDC z∈[-1,1] ⇒ 须 z*0.5+0.5
    o.pos     = float4(input.pos.xy, input.pos.z * 0.5 + 0.5, 1.0);
    o.normal  = input.normal;
    o.uv      = input.uv;
    o.diffuse = u_params[0];
    return o;
}
)";
const char* k_fs_hlsl = R"(
Texture2D    u_texture : register(t0);
SamplerState u_sampler : register(s0);

struct PSInput {
    float4 pos     : SV_Position;
    float3 normal  : NORMAL0;
    float2 uv      : TEXCOORD0;
    float4 diffuse : COLOR0;
};
float4 main(PSInput input) : SV_Target {
    float4 albedo = u_texture.Sample(u_sampler, input.uv) * input.diffuse;
    if (albedo.a < 0.5) discard;
    float3 n = input.normal;
    float len = length(n);
    n = (len > 1e-5) ? (n / len) : float3(0, 0, 1);
    float3 light_dir = normalize(float3(0.35, 0.65, 0.65));
    float diff = max(dot(n, light_dir), 0.0);
    // 色调基底：近白微蓝（R/G 恒 < 1 ⇒ 输出恒非纯白，仍满足「非纯白」证据口径）
    float3 base = float3(0.85, 0.90, 1.0);
    float shade = 0.30 + 0.70 * diff;
    return float4(base * shade * albedo.rgb, 1.0);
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
    int32_t  material_index = -1;   ///< -1 = 无材质（obj/gltf）
    int32_t  mesh_index     = -1;   ///< 来源网格下标（PMX 组内定位材质绑定表）
    int32_t  texture_slot   =  0;   ///< 纹理槽（0 = 1×1 白纹理；>0 = 已加载贴图）
};

/// 把多个 mesh_data 合并为单顶点/索引缓冲，并登记每条绘制范围
void build_merged(const std::vector<mesh_data>& meshes, mesh_data& merged,
                  std::vector<draw_range>& ranges) {
    for (size_t mi = 0; mi < meshes.size(); ++mi) {
        const auto& m = meshes[mi];
        const auto vbase = static_cast<uint32_t>(merged.vertices.size());
        const auto ibase = static_cast<uint32_t>(merged.indices.size());
        merged.vertices.insert(merged.vertices.end(), m.vertices.begin(), m.vertices.end());
        merged.indices.insert(merged.indices.end(), m.indices.begin(), m.indices.end());
        if (m.sub_meshes.empty()) {
            ranges.push_back({ibase, static_cast<uint32_t>(m.indices.size()),
                              static_cast<int32_t>(vbase), -1, static_cast<int32_t>(mi), 0});
        } else {
            for (const auto& sm : m.sub_meshes) {
                ranges.push_back({ibase + sm.index_start, sm.index_count,
                                  static_cast<int32_t>(vbase + sm.vertex_start),
                                  sm.material_index, static_cast<int32_t>(mi), 0});
            }
        }
    }
}

// ==============================================================================
// T9：相机状态与排布（CPU 侧重算顶点；D18 走 CPU 而非 MVP uniform）
// ==============================================================================

/// 相机状态（唯一真源；鼠标与键盘都改它）
struct cam_state {
    float yaw   = glm::radians(36.0f);   ///< 偏航（初值 = 原 fit_to_view 的 36°）
    float pitch = glm::radians(-24.0f);  ///< 俯仰（初值 = 原 fit_to_view 的 -24°）
    float zoom  = 1.0f;                  ///< 缩放（1.0 = 原视觉）
};

/// 角度/缩放钳位（D20）
constexpr float k_pitch_min_deg  = -85.0f;
constexpr float k_pitch_max_deg  =  85.0f;
constexpr float k_zoom_min       = 0.25f;
constexpr float k_zoom_max       = 4.0f;
constexpr float k_zoom_step      = 0.9f;   ///< 滚轮一格：zoom *= pow(0.9, wheel_y)

/// 钳位相机状态（pitch 防翻转、zoom 防越界、yaw 按 2π 归一防浮点漂移）
void clamp_cam(cam_state& cam) {
    const float pmin = glm::radians(k_pitch_min_deg);
    const float pmax = glm::radians(k_pitch_max_deg);
    cam.pitch = glm::clamp(cam.pitch, pmin, pmax);
    cam.zoom  = glm::clamp(cam.zoom, k_zoom_min, k_zoom_max);
    // yaw 不钳（可无限转），按 2π 归一
    const float two_pi = glm::two_pi<float>();
    cam.yaw = std::fmod(cam.yaw, two_pi);
    if (cam.yaw > two_pi) cam.yaw -= two_pi;
    if (cam.yaw < -two_pi) cam.yaw += two_pi;
}

/// 拖动灵敏度（像素 → 弧度）
constexpr float k_drag_yaw_per_px   = 0.008f;
constexpr float k_drag_pitch_per_px = 0.008f;
/// 键盘连续旋转的每帧固定步长（D18 口径：固定步长，非时间步长）
constexpr float k_key_yaw_step   = glm::radians(1.5f);
constexpr float k_key_pitch_step = glm::radians(1.5f);

/// 单个网格的排布参数（独立居中 + 独立归一 + 组内 X 偏移）
struct mesh_layout {
    glm::vec3 center{0.0f};   ///< 原始包围盒中心
    float     scale  = 1.0f;  ///< 独立归一尺度
    glm::vec3 offset{0.0f};   ///< 组内偏移（单模型恒 0）
    size_t    vstart = 0;     ///< 在合并缓冲中的顶点起始
    size_t    vend   = 0;     ///< 在合并缓冲中的顶点结束（不含）
};

/// 组内相邻成员的水平间距（NDC 单位，D22）
constexpr float k_group_gap = 0.08f;

/// 归一化到「最大半轴 = 0.82」的尺度（原 fit_to_view 的口径）
constexpr float k_fit_radius = 0.82f;

/// 计算网格的包围盒（原始坐标）
void compute_bounds(const mesh_data& m, glm::vec3& bmin, glm::vec3& bmax) {
    bmin = glm::vec3(1e30f);
    bmax = glm::vec3(-1e30f);
    for (const auto& v : m.vertices) {
        bmin = glm::min(bmin, v.position);
        bmax = glm::max(bmax, v.position);
    }
}

/// 依据当前相机状态重算合并缓冲的顶点位置/法线（D18：CPU 侧变换，零 uniform）
void rebuild_transformed(mesh_data& merged,
                         const std::vector<mesh_layout>& layouts,
                         const std::vector<glm::vec3>& raw_pos,
                         const std::vector<glm::vec3>& raw_nrm,
                         const cam_state& cam) {
    const glm::mat4 roty = glm::rotate(glm::mat4(1.0f), cam.yaw,   glm::vec3(0, 1, 0));
    const glm::mat4 rotx = glm::rotate(glm::mat4(1.0f), cam.pitch, glm::vec3(1, 0, 0));
    const glm::mat3 rot  = glm::mat3(roty * rotx);

    for (const auto& lay : layouts) {
        for (size_t vi = lay.vstart; vi < lay.vend && vi < merged.vertices.size(); ++vi) {
            const glm::vec3 p = raw_pos[vi];
            const glm::vec3 n = raw_nrm[vi];
            auto& v = merged.vertices[vi];
            // 局部：独立居中 + 独立归一；组偏移在旋转之后叠加（横向排布保持水平）
            const glm::vec3 local = (p - lay.center) * lay.scale;
            v.position = (rot * local + lay.offset) * cam.zoom;
            const float nlen = glm::length(n);
            v.normal = (nlen > 1e-5f) ? (rot * (n / nlen)) : glm::vec3(0.0f, 0.0f, 1.0f);
        }
    }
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

/// 冒烟末帧 GL 截图：读默认帧缓冲（GL_BACK，present 前）落 %TEMP%，供「非纯白」复核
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

    // T9 临时诊断：安装向量异常处理器（捕获访问违例的故障地址/指令地址/符号化栈）
    // 开关：环境变量 T9_DIAG=1（默认关，正常出图无任何额外输出）
    t9_install_veh();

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
    //    T9：PMX 同时产出**材质绑定表**（材质 → 贴图路径 + diffuse）；目录组的每个
    //    成员各用自己的文件路径解析贴图（相对路径基准不同）。
    std::vector<mesh_data> meshes;
    std::vector<std::vector<pmx_material_binding>> mesh_bindings;  ///< 与 meshes 同下标
    bool is_pmx_group = false;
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
                is_pmx_group = true;
                const size_t n = grp->member_count();
                meshes.reserve(n);
                mesh_bindings.reserve(n);
                for (size_t i = 0; i < n; ++i) {
                    const engine::asset::pmxModel* member = grp->member(i);
                    if (!member) continue;
                    meshes.push_back(model_preview::convert(member->document()));
                    // 成员各自的文件路径（贴图相对路径的基准）
                    mesh_bindings.push_back(model_preview::build_pmx_material_bindings(
                        member->document(), member->path()));
                }
            } else if (auto* pm = dynamic_cast<engine::asset::pmxModel*>(model)) {
                meshes.push_back(model_preview::convert(pm->document()));
                mesh_bindings.push_back(model_preview::build_pmx_material_bindings(
                    pm->document(), pm->path()));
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

    // 5. 合并为单顶点/索引缓冲 + 绘制范围 + 排布参数
    //    T9 D22：目录组 → 各成员**独立居中 + 独立归一 + X 偏移**（横向一字排开）；
    //            单模型 / gltf 多 primitive → 保持「合并后统一 fit」。
    mesh_data merged("preview_merged");
    std::vector<draw_range> ranges;
    build_merged(meshes, merged, ranges);

    std::vector<mesh_layout> layouts;
    layouts.reserve(meshes.size());
    {
        // 记录各网格在合并缓冲中的顶点区间
        size_t vcursor = 0;
        for (const auto& m : meshes) {
            mesh_layout lay;
            lay.vstart = vcursor;
            lay.vend   = vcursor + m.vertices.size();
            vcursor = lay.vend;
            layouts.push_back(lay);
        }
    }

    if (is_pmx_group && meshes.size() > 1) {
        // ── 组平行排布（D22）──
        // 各成员先独立居中 + 独立归一（各自保持完整可见），再按横向一字排开算 X 偏移：
        //   w_i      = 归一后成员 i 的宽度
        //   total_w  = Σ w_i + gap*(n-1)
        //   offset_i = (Σ_{j<i} w_j + gap*i) + w_i/2 - total_w/2
        // Y/Z 全部对齐 0（一排平行摆放，不再堆在原点互相穿插）。
        // 组整体缩放 g = 0.82 / (total_w/2) ⇒ 整排占满与单模型同等的画面比例；
        // 该系数折进布局（而非塞进 zoom），避免受 zoom 下限 0.25 钳位而被裁出画面。
        std::vector<float> widths(meshes.size(), 0.0f);
        for (size_t i = 0; i < meshes.size(); ++i) {
            glm::vec3 bmin, bmax;
            compute_bounds(meshes[i], bmin, bmax);
            const glm::vec3 center = (bmin + bmax) * 0.5f;
            const glm::vec3 half   = (bmax - bmin) * 0.5f;
            float maxhalf = std::max(half.x, std::max(half.y, half.z));
            if (maxhalf < 1e-6f) maxhalf = 1.0f;
            layouts[i].center = center;
            layouts[i].scale  = k_fit_radius / maxhalf;
            widths[i] = 2.0f * k_fit_radius * (half.x / maxhalf);
        }
        float total_w = 0.0f;
        for (float w : widths) total_w += w;
        total_w += k_group_gap * static_cast<float>(meshes.size() - 1);
        const float g = (total_w > 1e-6f) ? (k_fit_radius / (total_w * 0.5f)) : 1.0f;

        float acc = 0.0f;
        for (size_t i = 0; i < meshes.size(); ++i) {
            const float x = (acc + k_group_gap * static_cast<float>(i)) + widths[i] * 0.5f
                            - total_w * 0.5f;
            layouts[i].offset = glm::vec3(x * g, 0.0f, 0.0f);
            layouts[i].scale *= g;
            acc += widths[i];
        }
        print(MES::_inf, "<模型预览> 目录组平行排布: 成员=" +
              std::to_string(meshes.size()) + " total_w=" + std::to_string(total_w) +
              " gap=" + std::to_string(k_group_gap) + " 组缩放=" + std::to_string(g));
    } else {
        // ── 单模型 / 多 primitive：统一 fit（与原 fit_to_view 同口径）──
        glm::vec3 bmin, bmax;
        compute_bounds(merged, bmin, bmax);
        const glm::vec3 center = (bmin + bmax) * 0.5f;
        const glm::vec3 half   = (bmax - bmin) * 0.5f;
        float maxhalf = std::max(half.x, std::max(half.y, half.z));
        if (maxhalf < 1e-6f) maxhalf = 1.0f;
        const float scale = k_fit_radius / maxhalf;
        for (auto& lay : layouts) {
            lay.center = center;
            lay.scale  = scale;
            lay.offset = glm::vec3(0.0f);
        }
    }

    // 原始坐标快照（重算时作为输入；变换只改 position/normal，索引与范围不变）
    std::vector<glm::vec3> raw_pos(merged.vertices.size());
    std::vector<glm::vec3> raw_nrm(merged.vertices.size());
    for (size_t i = 0; i < merged.vertices.size(); ++i) {
        raw_pos[i] = merged.vertices[i].position;
        raw_nrm[i] = merged.vertices[i].normal;
    }

    cam_state cam;   // 初值 = 原 fit_to_view 的 -24°/36°/1.0
    rebuild_transformed(merged, layouts, raw_pos, raw_nrm, cam);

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

        // graphics_pipeline（vertex_input 三属性 + index u32；深度两后端对称开启）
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
            // 深度（T9 ②）：**两后端对称开启**。
            //   GL：默认帧缓冲自带深度附件（SDL_GL_DEPTH_SIZE=24）⇒ 真深度遮挡。
            //   DX12：深度资源归 rhi 的 dx12_context 持有（D32_FLOAT），格式必须与
            //          PSO 的 depth_attachment_format 严格一致（D2），否则校验层报错。
            info.depth_stencil.depth_test_enable  = true;
            info.depth_stencil.depth_write_enable = true;
            info.depth_stencil.depth_compare_op   = rhi::compare_op::less;
            rhi::color_blend_attachment_state blend;   // 不混合（几何不透明）
            blend.blend_enable = false;
            info.color_blend.attachments.push_back(blend);
            info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);
            info.rendering.depth_attachment_format = rhi::texture_format::d32_float;

            pipeline = dev->create_graphics_pipeline(
                info, vs.get(), is_dx ? fs.get() : nullptr, layout.get(), render_pass.get());
            if (!pipeline) { print(MES::_err, "<模型预览> 创建图形管线失败"); rc = 6; }
        }

        // 顶点/索引缓冲（host_visible：可反复 map 重写 ⇒ 支撑 CPU 侧重算，D21）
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

        // ── T9 ③：贴图数组（engine 解码 + 上传；槽 0 = 1×1 白纹理）──────────
        // 纹理槽 0 恒为白纹理（D15：无贴图材质的回退，着色器单一路径无分支）。
        std::vector<std::unique_ptr<rhi::texture>> textures;
        std::unordered_map<std::string, int32_t> path_to_slot;
        if (rc == 0) {
            textures.push_back(nullptr);
            {
                auto white = dev->create_texture(rhi::texture_type::texture_2d,
                                                 rhi::texture_format::r8g8b8a8_unorm,
                                                 rhi::extents3d{1, 1, 1}, 1, 1,
                                                 rhi::texture_usage::sampled);
                if (!white) {
                    print(MES::_err, "<模型预览> 创建白纹理失败");
                    rc = 6;
                } else {
                    const uint8_t px[4] = {255, 255, 255, 255};
                    white->upload_data(px);
                    textures[0] = std::move(white);
                }
            }
        }
        if (rc == 0) {
            // 收集各材质引用的贴图路径（去重；键 = engine 解析出的绝对路径）
            // 逐材质记录 (doc, model_path, texture_index) ⇒ 目录组的每个成员各用自己的
            // 文件路径作基准（相对路径基准不同）。
            struct tex_request {
                std::string path;
                const engine::asset::pmxDocument* doc = nullptr;
                std::string model_path;
                int32_t index = -1;
            };
            std::vector<tex_request> requests;
            // 成员 doc/路径表（与 meshes 同序：PMX 单模型 = 1 项；组 = 成员数）
            std::vector<const engine::asset::pmxDocument*> member_docs;
            std::vector<std::string> member_paths;
            if (auto* pm = dynamic_cast<engine::asset::pmxModel*>(model)) {
                member_docs.push_back(&pm->document());
                member_paths.push_back(pm->path());
            } else if (auto* grp = dynamic_cast<engine::asset::pmxGroupModel*>(model)) {
                for (size_t i = 0; i < grp->member_count(); ++i) {
                    const engine::asset::pmxModel* mem = grp->member(i);
                    if (!mem) continue;
                    member_docs.push_back(&mem->document());
                    member_paths.push_back(mem->path());
                }
            }
            for (size_t mi = 0; mi < mesh_bindings.size() && mi < member_docs.size(); ++mi) {
                for (const auto& b : mesh_bindings[mi]) {
                    if (b.texture_path.empty() || b.texture_index < 0) continue;
                    if (path_to_slot.count(b.texture_path)) continue;
                    requests.push_back({b.texture_path, member_docs[mi],
                                       member_paths[mi], b.texture_index});
                }
            }
            print(MES::_inf, "<模型预览> 待加载贴图数: " + std::to_string(requests.size()));

            for (const auto& req : requests) {
                // 解码归 engine（路径解析 + 图像解码；禁止 stbi_load(filename)）
                auto img = engine::asset::load_pmx_texture(*req.doc, req.model_path, req.index);
                if (!img.ok()) {
                    print(MES::_war, "<模型预览> 贴图加载失败（回退纯 diffuse 色）: " +
                          req.path + " → " + img.message());
                    continue;
                }
                const auto& im = img.value();
                if (im.width == 0 || im.height == 0 || im.rgba8.empty()) {
                    print(MES::_war, "<模型预览> 贴图为空（回退纯 diffuse 色）: " + req.path);
                    continue;
                }
                auto tex = dev->create_texture(rhi::texture_type::texture_2d,
                                               rhi::texture_format::r8g8b8a8_unorm,
                                               rhi::extents3d{im.width, im.height, 1}, 1, 1,
                                               rhi::texture_usage::sampled);
                if (!tex) {
                    print(MES::_err, "<模型预览> 创建贴图失败: " + req.path);
                    rc = 6;
                    break;
                }
                tex->upload_data(im.rgba8.data());
                const int32_t slot = static_cast<int32_t>(textures.size());
                path_to_slot[req.path] = slot;
                textures.push_back(std::move(tex));
            }
            print(MES::_inf, "<模型预览> 贴图就绪: " + std::to_string(textures.size() - 1) +
                  " 张（不含槽 0 的 1×1 白纹理回退）");
        }

        // 绘制范围 → 纹理槽（材质 → 贴图路径 → 槽位；无贴图 → 槽 0 白纹理）
        if (rc == 0) {
            for (auto& r : ranges) {
                r.texture_slot = 0;
                if (r.mesh_index < 0 || r.material_index < 0) continue;
                if (static_cast<size_t>(r.mesh_index) >= mesh_bindings.size()) continue;
                const auto& binds = mesh_bindings[static_cast<size_t>(r.mesh_index)];
                if (static_cast<size_t>(r.material_index) >= binds.size()) continue;
                const auto& b = binds[static_cast<size_t>(r.material_index)];
                if (b.texture_path.empty()) continue;
                auto it = path_to_slot.find(b.texture_path);
                if (it != path_to_slot.end()) r.texture_slot = it->second;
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

        // GL：材质 diffuse uniform 的定位（u_diffuse 在片元着色器中）
#ifdef MYLIB_RHI_HAS_OPENGL
        GLint gl_diffuse_loc = -1;
        GLuint gl_program = 0;
        if (rc == 0 && is_gl) {
            auto* gl_pipe = dynamic_cast<rhi::opengl::gl_graphics_pipeline*>(pipeline.get());
            if (gl_pipe) {
                auto* gl_vs = gl_pipe->get_vertex_shader();   // GL 侧为「组合 program」
                if (gl_vs) {
                    gl_program = gl_vs->get_gl_program();
                    gl_diffuse_loc = gl_vs->get_uniform_location("u_diffuse");
                }
            }
            if (gl_diffuse_loc < 0) {
                print(MES::_war, "<模型预览> GL 未定位到 u_diffuse uniform（材质色将退化为白）");
            }
        }
#endif

        // ── 事件泵退出标志（ESC / 关窗 / 退出）───────────────────────────────
        bool quit = false;
        // T9 ④：操控状态（鼠标左键拖动旋转 / 滚轮缩放 / 方向键连续旋转）
        bool dragging = false;
        bool key_left = false, key_right = false, key_up = false, key_down = false;
        bool cam_dirty = false;

        // T9 临时诊断：自动注入鼠标移动/拖动/滚轮（复现操控路径崩溃用）
        //   环境变量 T9_SIMULATE_INPUT=1 开启
        const bool simulate_input = (std::getenv("T9_SIMULATE_INPUT") != nullptr);
        int sim_frame = 0;

        if (auto* ed = platform->get_event_dispatcher()) {
            ed->on_window_close([&quit](win::window_close_event&) { quit = true; });
            ed->on_quit([&quit](win::quit_event&) { quit = true; });
            // ---- T9：键盘（ESC 退出 + 方向键旋转）----
            // ⚠️ sdl2::event_dispatcher 每种事件只存**一个**回调（赋值覆盖）⇒
            //    ESC 与方向键必须合并在**同一个** on_key_down 回调里，不可分两次注册。
            ed->on_key_down([&](win::key_down_event& e) {
                if (e.get_keycode() == 27) { quit = true; return; }   // ESC
                switch (e.get_keycode()) {
                    case SDLK_LEFT:  key_left  = true; break;
                    case SDLK_RIGHT: key_right = true; break;
                    case SDLK_UP:    key_up    = true; break;
                    case SDLK_DOWN:  key_down  = true; break;
                    default: break;
                }
            });
            ed->on_key_up([&](win::key_up_event& e) {
                switch (e.get_keycode()) {
                    case SDLK_LEFT:  key_left  = false; break;
                    case SDLK_RIGHT: key_right = false; break;
                    case SDLK_UP:    key_up    = false; break;
                    case SDLK_DOWN:  key_down  = false; break;
                    default: break;
                }
            });
            // ---- T9：鼠标拖动旋转（左键按下才响应；未按下时 motion 不旋转）----
            ed->on_mouse_button_down([&dragging](win::mouse_button_down_event& e) {
                if (e.get_button() == win::mouse_button::left) dragging = true;
            });
            ed->on_mouse_button_up([&dragging](win::mouse_button_up_event& e) {
                if (e.get_button() == win::mouse_button::left) dragging = false;
            });
            ed->on_mouse_motion([&dragging, &cam, &cam_dirty](win::mouse_motion_event& e) {
                if (!dragging) return;                     // 必须按住左键
                cam.yaw   += static_cast<float>(e.get_rel_x()) * k_drag_yaw_per_px;
                cam.pitch -= static_cast<float>(e.get_rel_y()) * k_drag_pitch_per_px;
                clamp_cam(cam);
                cam_dirty = true;
            });
            ed->on_mouse_wheel([&cam, &cam_dirty](win::mouse_wheel_event& e) {
                cam.zoom *= std::pow(k_zoom_step, static_cast<float>(e.get_wheel_y()));
                clamp_cam(cam);
                cam_dirty = true;
            });
        }

        // ── 帧循环 ────────────────────────────────────────────────────────────
        int frames = 0;
        while (!quit && rc == 0) {
            platform->process_events();          // 事件泵（ESC/关窗置 quit）

            // T9 临时诊断：注入合成鼠标事件（复现操控路径）
            if (simulate_input) {
                ++sim_frame;
                SDL_Event e{};
                if (sim_frame % 3 == 0) {
                    // 合成鼠标移动（不按下 ⇒ dragging 保持 false，不改相机）
                    e.type = SDL_MOUSEMOTION;
                    e.motion.x = 100 + (sim_frame % 50);
                    e.motion.y = 100;
                    e.motion.xrel = 3;
                    e.motion.yrel = 1;
                    SDL_PushEvent(&e);
                } else if (sim_frame % 7 == 0) {
                    // 合成左键按下 + 移动（⇒ 相机旋转 → 顶点重写路径）
                    e.type = SDL_MOUSEBUTTONDOWN;
                    e.button.button = SDL_BUTTON_LEFT;
                    e.button.x = 100; e.button.y = 100;
                    SDL_PushEvent(&e);
                    e.type = SDL_MOUSEMOTION;
                    e.motion.x = 103; e.motion.y = 101;
                    e.motion.xrel = 3; e.motion.yrel = 1;
                    SDL_PushEvent(&e);
                } else if (sim_frame % 11 == 0) {
                    // 合成左键松开
                    e.type = SDL_MOUSEBUTTONUP;
                    e.button.button = SDL_BUTTON_LEFT;
                    e.button.x = 100; e.button.y = 100;
                    SDL_PushEvent(&e);
                } else if (sim_frame % 13 == 0) {
                    // 合成滚轮
                    e.type = SDL_MOUSEWHEEL;
                    e.wheel.x = 0; e.wheel.y = 1;
                    SDL_PushEvent(&e);
                }
            }

            // T9：方向键连续旋转（每帧固定步长）
            if (key_left)  { cam.yaw   -= k_key_yaw_step;   cam_dirty = true; }
            if (key_right) { cam.yaw   += k_key_yaw_step;   cam_dirty = true; }
            if (key_up)    { cam.pitch += k_key_pitch_step; cam_dirty = true; }
            if (key_down)  { cam.pitch -= k_key_pitch_step; cam_dirty = true; }
            if (cam_dirty) { clamp_cam(cam); }

            adapter->begin_frame();              // GL：make current + 清屏颜色；DX12：ui begin

            // T9：相机变化 ⇒ CPU 侧重算顶点并重写顶点缓冲（缓冲大小不变，D21）
            //
            // ⚠️ 必须在 begin_frame() **之后**：`begin_frame` 才让 GL 上下文成为
            // 当前上下文（opengl_window_adapter::begin_frame → make_current），
            // 而 gl_buffer::map() 内部走 glMapBuffer —— 上下文非当前时调用
            // 驱动直接崩溃（0xC0000005）。同理 setup 期那次 map 是在窗口刚
            // 创建、上下文仍当前时做的。
            if (cam_dirty) {
                rebuild_transformed(merged, layouts, raw_pos, raw_nrm, cam);
                if (vbuf) {
                    void* vp = vbuf->map();
                    if (vp) {
                        std::memcpy(vp, merged.vertices.data(), merged.get_vertex_data_size());
                        vbuf->unmap();
                    }
                }
                cam_dirty = false;
            }

            if (is_gl) {
#ifdef MYLIB_RHI_HAS_OPENGL
                // 深度清屏（默认帧缓冲带深度附件，见 SDL_GL_DEPTH_SIZE）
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
                // T9 ②：use_depth=true ⇒ 上下文确保深度附件 + 状态转换 + 清深度 + 绑 DSV
                // T9 临时诊断：T9_NO_DEPTH=1 可关闭深度（隔离深度链路是否为崩溃源）
                const bool use_depth = (std::getenv("T9_NO_DEPTH") == nullptr);
                dx_cmd->begin_ui_render_pass(dx_bb, dx_dev->get_back_buffer_rtv(), clear, use_depth);
            }
#endif

            // T9 ③：DX12 贴图状态一次性转 SHADER_RESOURCE（上传后停在 COMMON）
            if (is_dx) {
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
                const D3D12_RESOURCE_STATES sr_state =
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                for (auto& t : textures) {
                    if (!t) continue;
                    auto* dt = dynamic_cast<rhi::directx12::dx12_texture*>(t.get());
                    if (!dt) continue;
                    if (dt->get_state() != sr_state) {
                        dx_cmd->transition_resource(dt->get_resource(), dt->get_state(), sr_state);
                        dt->set_state(sr_state);
                    }
                }
#endif
            }

            // 绑定顶点/索引缓冲并逐范围绘制（单缓冲 + draw_indexed vertex_offset）
            // GL：setup 期 VAO 已捕获 vbuf，绑定后直接绘制即可（索引缓冲进 VAO 状态）
            cmd->bind_vertex_buffer(0, *vbuf, 0, sizeof(rhi::asset::vertex));
            cmd->bind_index_buffer(*ibuf, 0, rhi::index_type::uint32);
            for (const auto& r : ranges) {
                if (r.index_count == 0) continue;
                // 逐 draw 绑定该材质的主贴图（槽 0 = 白纹理回退）
                const int32_t slot = (r.texture_slot >= 0 &&
                                      static_cast<size_t>(r.texture_slot) < textures.size())
                                     ? r.texture_slot : 0;
                if (slot > 0 && textures[slot]) {
                    cmd->bind_graphics_texture(0, textures[slot].get());
                } else {
                    cmd->bind_graphics_texture(0, textures[0].get());
                }
                // 材质 diffuse（GL：普通 uniform；DX12：根常量 b0）
                float diffuse[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                if (r.mesh_index >= 0 && r.material_index >= 0 &&
                    static_cast<size_t>(r.mesh_index) < mesh_bindings.size()) {
                    const auto& binds = mesh_bindings[static_cast<size_t>(r.mesh_index)];
                    if (static_cast<size_t>(r.material_index) < binds.size()) {
                        const auto& d = binds[static_cast<size_t>(r.material_index)].diffuse;
                        diffuse[0] = d[0]; diffuse[1] = d[1];
                        diffuse[2] = d[2]; diffuse[3] = d[3];
                    }
                }
                if (is_dx) {
                    // DX12：根常量 b0（float4x4 = 16 个 32bit 槽；diffuse 占前 4 个）
                    // set_graphics_uniform_matrix4f 固定写 16 个 float ⇒ 必须给 16 长度数组
                    float params[16] = {0.0f};
                    params[0] = diffuse[0];
                    params[1] = diffuse[1];
                    params[2] = diffuse[2];
                    params[3] = diffuse[3];
                    cmd->set_graphics_uniform_matrix4f(0, params);
                }
#ifdef MYLIB_RHI_HAS_OPENGL
                else if (gl_diffuse_loc >= 0 && gl_program != 0) {
                    glProgramUniform4f(gl_program, gl_diffuse_loc,
                                       diffuse[0], diffuse[1], diffuse[2], diffuse[3]);
                }
#endif
                cmd->draw_indexed(r.index_count, 1, r.first_index, r.vertex_base, 0);
            }

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
            if (is_dx && dx_cmd && dx_bb) {
                dx_cmd->end_ui_render_pass(dx_bb);   // RENDER_TARGET → PRESENT（深度状态不动）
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
        // T9 临时诊断：释放阶段标记（仅 T9_DIAG=1 时打印）
        const bool t9_diag = (std::getenv("T9_DIAG") != nullptr);
        auto t9_mark = [t9_diag](const char* s) {
            if (!t9_diag) return;
            fprintf(stderr, "[T9_STAGE] %s\n", s); fflush(stderr);
        };
        t9_mark("reset cmd/cmd_pool");
        cmd.reset();
        cmd_pool.reset();
        // 贴图逆序释放（先于缓冲/管线，避免纹理句柄仍被引用时销毁管线）
        t9_mark("reset textures");
        for (auto it = textures.rbegin(); it != textures.rend(); ++it) {
            it->reset();
        }
        textures.clear();
        t9_mark("reset vbuf/ibuf");
        vbuf.reset();
        ibuf.reset();
        t9_mark("reset pipeline");
        pipeline.reset();
        layout.reset();
        render_pass.reset();
        vs.reset();
        fs.reset();
#ifdef MYLIB_RHI_HAS_OPENGL
        t9_mark("reset owned_dev");
        owned_dev.reset();
        if (gl_ctx) gl_ctx->done_current();
#endif
        t9_mark("adapter->shutdown");
        // 关窗（DX12 device 归适配器；GL 上下文随适配器析构）
        adapter->shutdown();
        t9_mark("platform.reset");
        platform.reset();
        t9_mark("run() done");

    } catch (const std::exception& ex) {
        print(MES::_err, std::string("<模型预览> 显示段异常: ") + ex.what());
        rc = 7;
    }

    // 7. release(model*) 配对（borrow 归零，指针随即失效）
    dispatcher.release(model);
    if (std::getenv("T9_DIAG")) {
        fprintf(stderr, "[T9_STAGE] after release(model)\n"); fflush(stderr);
    }
    return rc;
}

} // namespace model_preview
