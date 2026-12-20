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
#include <array>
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
// 顶点已在 CPU 侧归一到 NDC（fit_to_view / rebuild_transformed）⇒ 无 MVP uniform。
//
// ===== P-T3：主通道 + 描边两条管线，GLSL 与 HLSL 双写 =====
//   · 主通道 PS 结构：半球环境光 + 主/补双向光 + Blinn-Phong 高光 + 片末 gamma。
//     光照常数目前是结构占位值（P-T5 才逐个钉死并对齐两后端），但两后端此处
//     已取同一组数值，改任一处必须同步另一处。
//   · sphere 贴图 t1 按 sphere_mode 采样：0 关、1 乘算、2 加算、3 追加 UV
//     （本 example 的顶点布局不携带 add_uv，D16 规定该情形退化为普通 uv）。
//   · toon 贴图 t2 双来源（D17）：toon_flag=0 采样外部纹理并相乘；toon_flag=1
//     用内置 0..9 编号走解析式阶梯近似（无官方贴图，手册如实标注）。
//   · 描边是独立第二遍（D18）：独立 program / 独立 PSO，VS 沿法线在 NDC 外扩
//     edge_scale，剔正面（cull front），在主通道之前绘制；仅 flags bit4 材质进。
//   · alpha cutoff 两后端统一 if (albedo.a < 0.5) discard。
//   · 无贴图槽回退 1x1 白纹理（D15）：t0/t1/t2 三槽都由调用方补真实指针，
//     不依赖 DX12 表堆的空指针占位（那是「绑了别人的贴图」语义）。
//   · 材质参数：GL 走 vec4 uniform，DX12 走 b0 根常量 4 个 float4 槽 + COLOR0..3
//     插值器（根签名把 b0 可见性定为 VERTEX，故 cbuffer 只能声明在 VS）。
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

// 主通道片元：半球环境光 + 主/补双向光 + Blinn-Phong + sphere 三 mode + toon 双来源 + gamma
const char* k_fs_glsl = R"(#version 460 core
layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec2 v_uv;
uniform sampler2D u_texture;
uniform sampler2D u_sphere;
uniform sampler2D u_toon;
uniform vec4 u_diffuse;
uniform vec4 u_specular;
uniform vec4 u_ambient;
uniform vec4 u_flags;
layout(location = 0) out vec4 out_color;

const vec3  k_sky_dir    = vec3(0.0, 1.0, 0.0);
const vec3  k_sky_color  = vec3(0.62, 0.70, 0.86);
const vec3  k_ground_col = vec3(0.22, 0.20, 0.18);
const float k_hemi       = 0.30;
const vec3  k_key_dir    = vec3(0.35, 0.65, 0.65);
const float k_key        = 0.50;
const vec3  k_fill_dir   = vec3(-0.45, -0.25, -0.55);
const float k_fill       = 0.15;
const float k_shininess  = 32.0;
const float k_gamma      = 1.0 / 2.2;

// 内置卡通 0..9 的解析式阶梯近似（无官方贴图，D17；与 HLSL 同式同值）
float builtin_toon(float ndl, float index) {
    float t   = clamp(index, 0.0, 9.0);
    float thr = 0.15 + 0.06 * t;
    float e   = 0.05;
    float s   = smoothstep(thr - e, thr + e, ndl);
    return mix(0.55, 1.0, s);
}

void main() {
    vec4 albedo = texture(u_texture, v_uv) * u_diffuse;
    if (albedo.a < 0.5) discard;

    vec3 n = v_normal;
    float len = length(n);
    n = (len > 1e-5) ? (n / len) : vec3(0.0, 0.0, 1.0);

    int smode = int(u_flags.x + 0.5);
    if (smode >= 1) {
        vec3 sph = texture(u_sphere, v_uv).rgb;
        if (smode == 1)      albedo.rgb *= sph;
        else if (smode == 2) albedo.rgb += sph;
        else                 albedo.rgb *= sph;
    }

    float ndl = max(dot(n, normalize(k_key_dir)), 0.0);
    float hemi_mix = n.y * 0.5 + 0.5;
    vec3 hemi = mix(k_ground_col, k_sky_color, hemi_mix) * k_hemi;
    float key  = max(dot(n, normalize(k_key_dir)), 0.0) * k_key;
    float fill = max(dot(n, normalize(k_fill_dir)), 0.0) * k_fill;

    vec3 view_dir = vec3(0.0, 0.0, 1.0);
    vec3 half_dir = normalize(normalize(k_key_dir) + view_dir);
    float spec = pow(max(dot(n, half_dir), 0.0), k_shininess) * u_specular.w;

    vec3 color = albedo.rgb * (hemi + vec3(key + fill) + u_ambient.rgb)
                 + u_specular.rgb * spec;

    if (u_flags.y > 0.5) {
        color *= texture(u_toon, vec2(clamp(ndl, 0.0, 1.0), 0.5)).rgb;
    } else {
        color *= builtin_toon(ndl, u_flags.z);
    }

    color = pow(clamp(color, 0.0, 1.0), vec3(k_gamma));
    out_color = vec4(color, 1.0);
}
)";

// 描边顶点：沿法线在 NDC 外扩（正交投影下等价于屏幕空间外扩）
//
// 不做 z 偏移：GL 与 DX12 的 NDC z 方向相反（GL 里 +z 朝观察者，DX12 裁剪空间
// z 朝远），在着色器里加减同一个常量会让两个后端朝相反方向推，其中一个必然把
// 外壳推到主通道前面而遮住整个模型。深度关系改由管线的深度偏移（两后端同一套
// rasterization.depth_bias_* 参数）表达。
const char* k_vs_outline_glsl = R"(#version 460 core
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
uniform float u_edge_scale;
uniform float u_edge_px;
void main() {
    vec2 dir = in_normal.xy;
    float l = length(dir);
    dir = (l > 1e-5) ? (dir / l) : vec2(0.0, 0.0);
    vec3 p = in_pos;
    p.xy += dir * (u_edge_scale * u_edge_px);
    gl_Position = vec4(p, 1.0);
}
)";

// 描边片元：纯 edge_color（不做贴图采样与光照）
const char* k_fs_outline_glsl = R"(#version 460 core
uniform vec4 u_edge_color;
layout(location = 0) out vec4 out_color;
void main() {
    out_color = vec4(u_edge_color.rgb, 1.0);
}
)";
#endif

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
const char* k_vs_hlsl = R"(
cbuffer PreviewParams : register(b0) {
    // 根常量 b0 的可见性被 DX12 根签约定为仅 VERTEX（D2 约束，不得动根签名）
    // ⇒ cbuffer 只能声明在 VS；材质参数经 COLOR0..3 插值器送到 PS。
    // 布局：4 个 float4 槽（root constants 固定 16 个 32bit）
    //   [0] diffuse.rgba
    //   [1] specular.rgb + specular_strength
    //   [2] ambient.rgb + edge_scale
    //   [3] sphere_mode, toon_flag, toon_index, edge_flag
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
    float4 params0 : COLOR0;
    float4 params1 : COLOR1;
    float4 params2 : COLOR2;
    float4 params3 : COLOR3;
};
PSInput main(VSInput input) {
    PSInput o;
    // DX12 z 口径：裁剪空间 z 属于 [0,w]，NDC z 属于 [-1,1]，故须 z*0.5+0.5
    o.pos     = float4(input.pos.xy, input.pos.z * 0.5 + 0.5, 1.0);
    o.normal  = input.normal;
    o.uv      = input.uv;
    o.params0 = u_params[0];
    o.params1 = u_params[1];
    o.params2 = u_params[2];
    o.params3 = u_params[3];
    return o;
}
)";

// 主通道片元：与 GLSL 逐常数同值（半球光 + 主/补光 + Blinn-Phong + sphere 三 mode + toon + gamma）
const char* k_fs_hlsl = R"(
Texture2D    u_texture : register(t0);
Texture2D    u_sphere  : register(t1);
Texture2D    u_toon    : register(t2);
SamplerState u_sampler : register(s0);

struct PSInput {
    float4 pos     : SV_Position;
    float3 normal  : NORMAL0;
    float2 uv      : TEXCOORD0;
    float4 params0 : COLOR0;
    float4 params1 : COLOR1;
    float4 params2 : COLOR2;
    float4 params3 : COLOR3;
};

static const float3 k_sky_color  = float3(0.62, 0.70, 0.86);
static const float3 k_ground_col = float3(0.22, 0.20, 0.18);
static const float  k_hemi       = 0.30;
static const float3 k_key_dir    = float3(0.35, 0.65, 0.65);
static const float  k_key        = 0.50;
static const float3 k_fill_dir   = float3(-0.45, -0.25, -0.55);
static const float  k_fill       = 0.15;
static const float  k_shininess  = 32.0;
static const float  k_gamma      = 1.0 / 2.2;

// 内置卡通 0..9 的解析式阶梯近似（与 GLSL 同式同值，D17）
float builtin_toon(float ndl, float index) {
    float t   = clamp(index, 0.0, 9.0);
    float thr = 0.15 + 0.06 * t;
    float e   = 0.05;
    float s   = smoothstep(thr - e, thr + e, ndl);
    return lerp(0.55, 1.0, s);
}

float4 main(PSInput input) : SV_Target {
    float4 albedo = u_texture.Sample(u_sampler, input.uv) * input.params0;
    if (albedo.a < 0.5) discard;

    float3 n = input.normal;
    float len = length(n);
    n = (len > 1e-5) ? (n / len) : float3(0.0, 0.0, 1.0);

    int smode = (int)(input.params3.x + 0.5);
    if (smode >= 1) {
        float3 sph = u_sphere.Sample(u_sampler, input.uv).rgb;
        if (smode == 1)      albedo.rgb *= sph;
        else if (smode == 2) albedo.rgb += sph;
        else                 albedo.rgb *= sph;
    }

    float ndl = max(dot(n, normalize(k_key_dir)), 0.0);
    float hemi_mix = n.y * 0.5 + 0.5;
    float3 hemi = lerp(k_ground_col, k_sky_color, hemi_mix) * k_hemi;
    float key  = max(dot(n, normalize(k_key_dir)), 0.0) * k_key;
    float fill = max(dot(n, normalize(k_fill_dir)), 0.0) * k_fill;

    float3 view_dir = float3(0.0, 0.0, 1.0);
    float3 half_dir = normalize(normalize(k_key_dir) + view_dir);
    float spec = pow(max(dot(n, half_dir), 0.0), k_shininess) * input.params1.w;

    float3 color = albedo.rgb * (hemi + (key + fill) + input.params2.rgb)
                   + input.params1.rgb * spec;

    if (input.params3.y > 0.5) {
        color *= u_toon.Sample(u_sampler, float2(clamp(ndl, 0.0, 1.0), 0.5)).rgb;
    } else {
        color *= builtin_toon(ndl, input.params3.z);
    }

    color = pow(saturate(color), float3(k_gamma, k_gamma, k_gamma));
    return float4(color, 1.0);
}
)";

// 描边顶点：与 GLSL 同式（沿法线 NDC 外扩）。不做 z 偏移——GL 与 DX12 的 NDC z
// 方向相反，在着色器里加减同一常量必然让一个后端把外壳推到主通道前面遮住模型；
// 深度关系改由管线的深度偏移表达（两后端同一套 depth_bias 参数）。
const char* k_vs_outline_hlsl = R"(
cbuffer OutlineParams : register(b0) {
    // [0] edge_color.rgba
    // [1] edge_scale, edge_px, 0, 0
    float4 u_params[4];
};
struct VSInput {
    float3 pos    : POSITION0;
    float3 normal : NORMAL0;
};
struct PSInput {
    float4 pos   : SV_Position;
    float4 color : COLOR0;
};
PSInput main(VSInput input) {
    float2 dir = input.normal.xy;
    float l = length(dir);
    dir = (l > 1e-5) ? (dir / l) : float2(0.0, 0.0);
    float3 p = input.pos;
    p.xy += dir * (u_params[1].x * u_params[1].y);
    PSInput o;
    o.pos   = float4(p.xy, p.z * 0.5 + 0.5, 1.0);
    o.color = u_params[0];
    return o;
}
)";

const char* k_fs_outline_hlsl = R"(
// 注意：本段必须保留大写 SV_POSITION。dx12_shader 的 HLSL 探测只认大写
// SV_POSITION（或 register(/cbuffer 等特征），写成混合大小写 SV_Position 会被
// 当成 GLSL 处理并按 vs_5_1 编译，报 error X4502 invalid vs_5_1 output semantic。
struct PSInput {
    float4 pos   : SV_POSITION;
    float4 color : COLOR0;
};
float4 main(PSInput input) : SV_Target {
    return float4(input.color.rgb, 1.0);
}
)";
#endif

/// 画布背景 = 暗色（模型着色恒亮于背景 ⇒ 非纯白非背景）
constexpr int k_bg_rgb = 18;

/// 描边外扩的像素基准（两后端同值）
/// NDC 纵向跨度 2.0 对应 kH = 600 像素 ⇒ 1 像素 = 2/600 约 0.00333 NDC。
/// PMX 的 edge_scale 实测落在 0.5 到 1.0 之间，故取 3 像素作基准，
/// 实际外扩 = edge_scale * 3 像素（0.5 到 1.0 缩放 ⇒ 1.5 到 3 像素）。
constexpr float k_edge_px = 0.010f;

/// 描边外壳的深度偏移（两后端同一套 rasterization.depth_bias_* 参数，同值）
/// 正偏移把外壳整体推远，使主通道几何在共享位置上胜出，只在轮廓外侧留下外壳。
constexpr float k_edge_depth_bias = 1000.0f;

/// 一条绘制范围（合并顶点/索引缓冲后的绝对区间 + 顶点基址，draw_indexed vertex_offset）
struct draw_range {
    uint32_t first_index;
    uint32_t index_count;
    int32_t  vertex_base;
    int32_t  material_index = -1;   ///< -1 = 无材质（obj/gltf）
    int32_t  mesh_index     = -1;   ///< 来源网格下标（PMX 组内定位材质绑定表）
    int32_t  texture_slot   =  0;   ///< t0 主贴图槽（0 = 1x1 白纹理）
    int32_t  sphere_slot    =  0;   ///< t1 球面贴图槽（0 = 1x1 白纹理）
    int32_t  toon_slot      =  0;   ///< t2 卡通贴图槽（0 = 1x1 白纹理）
    uint8_t  sphere_mode    =  0;   ///< 生效的 sphere mode（贴图缺失时归 0，见下）
    bool     has_edge       = false; ///< flags bit4：该材质是否进描边第二遍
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
            draw_range r;
            r.first_index    = ibase;
            r.index_count    = static_cast<uint32_t>(m.indices.size());
            r.vertex_base    = static_cast<int32_t>(vbase);
            r.material_index = -1;
            r.mesh_index     = static_cast<int32_t>(mi);
            ranges.push_back(r);
        } else {
            for (const auto& sm : m.sub_meshes) {
                draw_range r;
                r.first_index    = ibase + sm.index_start;
                r.index_count    = sm.index_count;
                r.vertex_base    = static_cast<int32_t>(vbase + sm.vertex_start);
                r.material_index = sm.material_index;
                r.mesh_index     = static_cast<int32_t>(mi);
                ranges.push_back(r);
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
        // 主通道与描边各一套（D18：描边是独立管线，GL 独立 program / DX12 独立 PSO）
        std::unique_ptr<rhi::shader> vs, fs;
        std::unique_ptr<rhi::shader> vs_edge, fs_edge;
        std::unique_ptr<rhi::render_pass> render_pass;
        std::unique_ptr<rhi::pipeline_layout> layout, layout_edge;
        std::unique_ptr<rhi::graphics_pipeline> pipeline, pipeline_edge;
        std::unique_ptr<rhi::buffer> vbuf, ibuf;
        std::unique_ptr<rhi::command_pool> cmd_pool;
        std::unique_ptr<rhi::command_buffer> cmd;

        // shader（GL 组合源码一次编译 / DX12 VS+PS 独立编译）
        if (is_dx) {
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
            vs = dev->create_shader(k_vs_hlsl, "main");
            fs = dev->create_shader(k_fs_hlsl, "main");
            if (!vs || !fs) { print(MES::_err, "<模型预览> DX12 主通道着色器编译失败"); rc = 6; }
            if (rc == 0) {
                vs_edge = dev->create_shader(k_vs_outline_hlsl, "main");
                fs_edge = dev->create_shader(k_fs_outline_hlsl, "main");
                if (!vs_edge || !fs_edge) {
                    print(MES::_err, "<模型预览> DX12 描边着色器编译失败"); rc = 6;
                }
            }
#endif
        } else {
#ifdef MYLIB_RHI_HAS_OPENGL
            const std::string combined = std::string("#vertex\n") + k_vs_glsl +
                                         "\n#fragment\n" + k_fs_glsl;
            vs = dev->create_shader(combined, "main");
            if (!vs) { print(MES::_err, "<模型预览> GL 主通道着色器编译失败"); rc = 6; }
            if (rc == 0) {
                const std::string combined_edge = std::string("#vertex\n") + k_vs_outline_glsl +
                                                  "\n#fragment\n" + k_fs_outline_glsl;
                vs_edge = dev->create_shader(combined_edge, "main");
                if (!vs_edge) { print(MES::_err, "<模型预览> GL 描边着色器编译失败"); rc = 6; }
            }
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
            layout      = dev->create_pipeline_layout();
            layout_edge = dev->create_pipeline_layout();
        }

        // 主通道 graphics_pipeline（vertex_input 三属性 + index u32；深度两后端对称开启）
        if (rc == 0) {
            rhi::graphics_pipeline_create_info info;
            info.name = "model_preview_main";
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
            // 深度（T9 ②）：两后端对称开启。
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
            if (!pipeline) { print(MES::_err, "<模型预览> 创建主通道管线失败"); rc = 6; }
        }

        // 描边 graphics_pipeline（D18）：独立 PSO / 独立 program，剔正面 + 深度测试开。
        //   · cull front：只画背面外壳 ⇒ 正面被主通道几何遮住，露出的边缘即描边。
        //   · 深度测试开、深度写开：外壳参与遮挡关系。
        //   · 深度偏移（两后端同一套 rasterization.depth_bias_*）：外壳与主通道几何
        //     共享同一批顶点位置，靠深度偏移把外壳整体略微推远，避免同深度 z-fighting；
        //     不在着色器里改 z（GL 与 DX12 的 NDC z 方向相反，改 z 会让一个后端翻车）。
        //   · 顶点输入只要 pos + normal（描边不采样贴图）。
        if (rc == 0) {
            rhi::graphics_pipeline_create_info edge_info;
            edge_info.name = "model_preview_outline";
            edge_info.vertex_input.bindings.push_back(
                {0, sizeof(rhi::asset::vertex), false});
            edge_info.vertex_input.attributes.push_back(
                {0, 0, rhi::vertex_format::float32x3, offsetof(rhi::asset::vertex, position)});
            edge_info.vertex_input.attributes.push_back(
                {1, 0, rhi::vertex_format::float32x3, offsetof(rhi::asset::vertex, normal)});
            edge_info.input_assembly.topology           = rhi::primitive_topology::triangle_list;
            edge_info.viewport_state                    = {0, 0, (float)kW, (float)kH, 0.0f, 1.0f};
            edge_info.rasterization.cull_mode_          = rhi::cull_mode::front;
            edge_info.rasterization.front_face_         = rhi::front_face::counter_clockwise;
            edge_info.rasterization.polygon_mode_       = rhi::polygon_mode::fill;
            edge_info.rasterization.line_width          = 1.0f;
            edge_info.rasterization.depth_bias_enable        = true;
            edge_info.rasterization.depth_bias_constant_factor = k_edge_depth_bias;
            edge_info.rasterization.depth_bias_slope_factor    = k_edge_depth_bias;
            edge_info.multisample.rasterization_samples = 1;
            edge_info.depth_stencil.depth_test_enable   = true;
            edge_info.depth_stencil.depth_write_enable  = true;
            edge_info.depth_stencil.depth_compare_op    = rhi::compare_op::less;
            rhi::color_blend_attachment_state edge_blend;
            edge_blend.blend_enable = false;
            edge_info.color_blend.attachments.push_back(edge_blend);
            edge_info.rendering.color_attachment_formats.push_back(
                rhi::texture_format::r8g8b8a8_unorm);
            edge_info.rendering.depth_attachment_format = rhi::texture_format::d32_float;

            pipeline_edge = dev->create_graphics_pipeline(
                edge_info, vs_edge.get(), is_dx ? fs_edge.get() : nullptr,
                layout_edge.get(), render_pass.get());
            if (!pipeline_edge) { print(MES::_err, "<模型预览> 创建描边管线失败"); rc = 6; }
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

        // ── T9 / P-T3：贴图数组（engine 解码 + 上传；槽 0 = 1x1 白纹理）─────────
        // 纹理槽 0 恒为白纹理（D15：无贴图槽的回退，着色器单一路径无分支）。
        // 槽 1 起为真实贴图；t0/t1/t2 三槽缺任何一个都由调用方补槽 0 的真实指针，
        // 不依赖 DX12 表堆的空指针占位（占位语义是「绑了别人的贴图」）。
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
            // P-T3 缺陷修复②：收集阶段就判重。
            // 旧实现只在随后的上传循环里回填 path_to_slot，收集时该表恒空 ⇒ 判重失效，
            // 多材质共用同一贴图会重复上传（24 材质 / 11 纹理表却上传 24 张）。
            // 现在用本地集合在收集阶段判重，「待加载贴图数」== 去重后的文件数，
            // 必然不超过该模型的纹理表条数。
            std::unordered_map<std::string, int32_t> seen_paths;
            for (size_t mi = 0; mi < mesh_bindings.size() && mi < member_docs.size(); ++mi) {
                for (const auto& b : mesh_bindings[mi]) {
                    // 三条路径统一收集（t0/t1/t2 同一条去重通道）
                    const std::string* paths[3] = { &b.texture_path, &b.sphere_path,
                                                    &b.toon_path };
                    const int32_t indices[3] = { b.texture_index, b.sphere_index,
                                                 b.toon_index };
                    for (int k = 0; k < 3; ++k) {
                        if (paths[k]->empty() || indices[k] < 0) continue;
                        if (seen_paths.count(*paths[k])) continue;
                        seen_paths.emplace(*paths[k], static_cast<int32_t>(requests.size()));
                        requests.push_back({*paths[k], member_docs[mi],
                                            member_paths[mi], indices[k]});
                    }
                }
            }
            print(MES::_inf, "<模型预览> 待加载贴图数: " + std::to_string(requests.size()));

            for (const auto& req : requests) {
                // 解码归 engine（路径解析 + 图像解码；禁止 stbi_load(filename)）
                auto img = engine::asset::load_pmx_texture(*req.doc, req.model_path, req.index);
                if (!img.ok()) {
                    print(MES::_war, "<模型预览> 贴图加载失败（回退 1x1 白纹理）: " +
                          req.path + " → " + img.message());
                    continue;
                }
                const auto& im = img.value();
                if (im.width == 0 || im.height == 0 || im.rgba8.empty()) {
                    print(MES::_war, "<模型预览> 贴图为空（回退 1x1 白纹理）: " + req.path);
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
                  " 张（不含槽 0 的 1x1 白纹理回退）");
        }

        // 绘制范围 → 三槽纹理槽位 + 描边标志（材质 → 三条路径 → 槽位；缺失 → 槽 0）
        if (rc == 0) {
            for (auto& r : ranges) {
                r.texture_slot = 0;
                r.sphere_slot  = 0;
                r.toon_slot    = 0;
                r.sphere_mode  = 0;
                r.has_edge     = false;
                if (r.mesh_index < 0 || r.material_index < 0) continue;
                if (static_cast<size_t>(r.mesh_index) >= mesh_bindings.size()) continue;
                const auto& binds = mesh_bindings[static_cast<size_t>(r.mesh_index)];
                if (static_cast<size_t>(r.material_index) >= binds.size()) continue;
                const auto& b = binds[static_cast<size_t>(r.material_index)];
                const auto slot_of = [&path_to_slot](const std::string& p) -> int32_t {
                    if (p.empty()) return 0;
                    auto it = path_to_slot.find(p);
                    return (it != path_to_slot.end()) ? it->second : 0;
                };
                r.texture_slot = slot_of(b.texture_path);
                // sphere：mode 0 = 关；mode 非 0 但贴图缺失/解码失败 ⇒ 降级为 mode 0。
                // 不能只把 t1 换成白纹理而留着 mode 2（加算）：白纹理加算会把整个材质
                // 提亮到过曝，观感上像「光照坏了」，实际是贴图缺失的连带效应。
                if (b.sphere_mode != 0) {
                    const int32_t sph = slot_of(b.sphere_path);
                    if (sph > 0) {
                        r.sphere_slot = sph;
                        r.sphere_mode = b.sphere_mode;
                    }
                }
                // toon：flag 1 = 内置阶梯（不走 t2 采样）；flag 0 才用外部纹理。
                // flag 0 但路径缺失/解码失败 ⇒ toon_slot 留 0，着色器改走内置阶梯，
                // 否则「采样白纹理再相乘」等价于无 toon，会掩盖缺失。
                if (b.toon_flag == 0) {
                    const int32_t tn = slot_of(b.toon_path);
                    if (tn > 0) r.toon_slot = tn;
                }
                r.has_edge     = b.has_edge();
            }
        }

        // 三槽绑定的表堆占用预估（DX12 共享 SRV 表堆的环形游标容量核算）
        //
        // 口径（与 dx12_command.h 的 span 一致）：一次 bind_graphics_texture_table(0, {3}, 3)
        // 占 span = 3 个表堆槽。命令侧另有三元组缓存：同一段录制内相同
        // (t0, t1, t2) 组合复用同一段槽位 ⇒ 实际占用 = 唯一三元组数 * 3。
        // 本段打印的是「按缓存后的真实占用」，用于验收「全部材质绑完不发生回绕」。
        if (rc == 0) {
            size_t draws = 0;
            std::vector<std::array<int32_t, 3>> triples;
            for (const auto& r : ranges) {
                if (r.index_count == 0) continue;
                ++draws;
                const std::array<int32_t, 3> key = { r.texture_slot, r.sphere_slot,
                                                     r.toon_slot };
                bool seen = false;
                for (const auto& t : triples) {
                    if (t == key) { seen = true; break; }
                }
                if (!seen) triples.push_back(key);
            }
            const size_t need_span = triples.size() * 3u;
            std::string cap_str = "n/a（GL 无共享表堆）";
            bool wrapped = false;
            if (is_dx) {
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
                if (auto* dx_dev2 = dynamic_cast<rhi::directx12::dx12_device*>(dev)) {
                    if (auto* dx_ctx = dx_dev2->get_context()) {
                        const unsigned cap = dx_ctx->srv_table_capacity();
                        cap_str = std::to_string(cap);
                        wrapped = (need_span > cap);
                    }
                }
#endif
            }
            print(MES::_inf, "<模型预览> 三槽绑定占用: 绘制材质数=" + std::to_string(draws) +
                  " 唯一贴图三元组=" + std::to_string(triples.size()) +
                  " 需表堆槽=" + std::to_string(need_span) +
                  " 容量=" + cap_str +
                  " 回绕=" + (wrapped ? "是" : "否"));
        }

        // GL：手工 VAO 顶点属性（先绑 VBO 再 attrib——母本教训；每 mesh 复用同 VAO，
        //   帧内绑定 vbuf 后重述属性以捕获本缓冲，见帧循环）
        // 主通道与描边各有独立 program ⇒ 各有独立 VAO，两者都要按同一 vbuf 建属性。
        if (rc == 0 && is_gl) {
#ifdef MYLIB_RHI_HAS_OPENGL
            auto* gl_pipe = dynamic_cast<rhi::opengl::gl_graphics_pipeline*>(pipeline.get());
            auto* gl_edge_pipe = dynamic_cast<rhi::opengl::gl_graphics_pipeline*>(
                pipeline_edge.get());
            auto* gl_vbuf = dynamic_cast<rhi::opengl::gl_buffer*>(vbuf.get());
            if (gl_pipe && gl_edge_pipe && gl_vbuf) {
                glBindBuffer(GL_ARRAY_BUFFER, gl_vbuf->get_gl_buffer());
                gl_pipe->create_internal_vao();
                gl_pipe->add_vertex_attribute(0, 3, sizeof(rhi::asset::vertex),
                                              offsetof(rhi::asset::vertex, position), GL_FLOAT);
                gl_pipe->add_vertex_attribute(1, 3, sizeof(rhi::asset::vertex),
                                              offsetof(rhi::asset::vertex, normal), GL_FLOAT);
                gl_pipe->add_vertex_attribute(2, 2, sizeof(rhi::asset::vertex),
                                              offsetof(rhi::asset::vertex, tex_coord), GL_FLOAT);
                // 描边 program 只要 pos + normal（不采样贴图，无需 uv 属性）
                gl_edge_pipe->create_internal_vao();
                gl_edge_pipe->add_vertex_attribute(0, 3, sizeof(rhi::asset::vertex),
                                              offsetof(rhi::asset::vertex, position), GL_FLOAT);
                gl_edge_pipe->add_vertex_attribute(1, 3, sizeof(rhi::asset::vertex),
                                              offsetof(rhi::asset::vertex, normal), GL_FLOAT);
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

        // GL：主通道材质 uniform 与描边 uniform 的定位
#ifdef MYLIB_RHI_HAS_OPENGL
        GLint gl_diffuse_loc   = -1;
        GLint gl_specular_loc  = -1;
        GLint gl_ambient_loc   = -1;
        GLint gl_flags_loc     = -1;
        GLint gl_tex_loc       = -1;
        GLint gl_sphere_loc    = -1;
        GLint gl_toon_loc      = -1;
        GLint gl_edge_color_loc = -1;
        GLint gl_edge_scale_loc = -1;
        GLint gl_edge_px_loc    = -1;
        GLuint gl_program      = 0;
        GLuint gl_edge_program = 0;
        if (rc == 0 && is_gl) {
            auto* gl_pipe = dynamic_cast<rhi::opengl::gl_graphics_pipeline*>(pipeline.get());
            if (gl_pipe) {
                auto* gl_vs = gl_pipe->get_vertex_shader();   // GL 侧为「组合 program」
                if (gl_vs) {
                    gl_program = gl_vs->get_gl_program();
                    gl_diffuse_loc  = gl_vs->get_uniform_location("u_diffuse");
                    gl_specular_loc = gl_vs->get_uniform_location("u_specular");
                    gl_ambient_loc  = gl_vs->get_uniform_location("u_ambient");
                    gl_flags_loc    = gl_vs->get_uniform_location("u_flags");
                    gl_tex_loc      = gl_vs->get_uniform_location("u_texture");
                    gl_sphere_loc   = gl_vs->get_uniform_location("u_sphere");
                    gl_toon_loc     = gl_vs->get_uniform_location("u_toon");
                }
            }
            auto* gl_edge_pipe = dynamic_cast<rhi::opengl::gl_graphics_pipeline*>(
                pipeline_edge.get());
            if (gl_edge_pipe) {
                auto* gl_vs_edge = gl_edge_pipe->get_vertex_shader();
                if (gl_vs_edge) {
                    gl_edge_program = gl_vs_edge->get_gl_program();
                    gl_edge_color_loc = gl_vs_edge->get_uniform_location("u_edge_color");
                    gl_edge_scale_loc = gl_vs_edge->get_uniform_location("u_edge_scale");
                    gl_edge_px_loc    = gl_vs_edge->get_uniform_location("u_edge_px");
                }
            }
            if (gl_diffuse_loc < 0) {
                print(MES::_war, "<模型预览> GL 未定位到 u_diffuse uniform（材质色将退化为白）");
            }
            if (gl_edge_color_loc < 0) {
                print(MES::_war, "<模型预览> GL 未定位到 u_edge_color uniform（描边色将退化为黑）");
            }
            // 采样器单元固定：t0→unit0、t1→unit1、t2→unit2（与绑定槽位号一致）
            if (gl_program != 0) {
                if (gl_tex_loc    >= 0) glProgramUniform1i(gl_program, gl_tex_loc,    0);
                if (gl_sphere_loc >= 0) glProgramUniform1i(gl_program, gl_sphere_loc, 1);
                if (gl_toon_loc   >= 0) glProgramUniform1i(gl_program, gl_toon_loc,   2);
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
            // GL：VAO 已捕获 vbuf 与 attrib；但 GL 的 GL_ELEMENT_ARRAY_BUFFER 绑定
            // 属于 VAO 状态 ⇒ 主通道与描边各有独立 VAO 时，切管线后必须重绑一次
            // 索引缓冲，否则描边 VAO 没有 EBO（draw 会读缓冲 0）。DX12 侧索引缓冲
            // 是命令列表状态，重复绑定无害。
            cmd->bind_vertex_buffer(0, *vbuf, 0, sizeof(rhi::asset::vertex));

            // ── 描边第二遍（D18）：在主通道之前绘制，只画 flags bit4 的材质 ──
            // 独立 PSO / 独立 program + cull front：先铺背面外壳，随后主通道把内部
            // 盖住，露出的边缘即描边。顺序不可颠倒（颠倒则外壳盖住整个模型）。
            if (pipeline_edge) {
                bool edge_bound = false;
                for (const auto& r : ranges) {
                    if (r.index_count == 0 || !r.has_edge) continue;
                    if (!edge_bound) {
                        cmd->bind_graphics_pipeline(pipeline_edge.get(), layout_edge.get());
                        cmd->bind_index_buffer(*ibuf, 0, rhi::index_type::uint32);
                        // 描边 PSO 的根签名同样带一个 SRV 描述符表参数（反射自动得出，
                        // 因描边 HLSL 不声明 Texture2D ⇒ 反射 0 槽 ⇒ 下限 1 槽）。着色器
                        // 不采样，但仍绑一次白纹理把该根参数填实，避免留下「根参数未设置」
                        // 的未定义状态。同一段只绑 1 槽（span = 1），不浪费表堆。
                        rhi::texture* white_one[1] = { textures[0].get() };
                        cmd->bind_graphics_texture_table(0, white_one, 1);
                        edge_bound = true;
                    }
                    // 描边材质参数：edge_color + edge_scale
                    float ecol[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                    float escale  = 1.0f;
                    if (r.mesh_index >= 0 && r.material_index >= 0 &&
                        static_cast<size_t>(r.mesh_index) < mesh_bindings.size()) {
                        const auto& binds = mesh_bindings[static_cast<size_t>(r.mesh_index)];
                        if (static_cast<size_t>(r.material_index) < binds.size()) {
                            const auto& b = binds[static_cast<size_t>(r.material_index)];
                            ecol[0] = b.edge_color[0]; ecol[1] = b.edge_color[1];
                            ecol[2] = b.edge_color[2]; ecol[3] = b.edge_color[3];
                            escale  = b.edge_scale;
                        }
                    }
                    if (is_dx) {
                        // DX12：根常量 b0 的 4 个 float4 槽 —— [0] 描边色、[1] 缩放与像素基准
                        float params[16] = {0.0f};
                        params[0] = ecol[0]; params[1] = ecol[1];
                        params[2] = ecol[2]; params[3] = ecol[3];
                        params[4] = escale;  params[5] = k_edge_px;
                        cmd->set_graphics_uniform_matrix4f(0, params);
                    }
#ifdef MYLIB_RHI_HAS_OPENGL
                    else if (gl_edge_program != 0) {
                        if (gl_edge_color_loc >= 0) {
                            glProgramUniform4f(gl_edge_program, gl_edge_color_loc,
                                               ecol[0], ecol[1], ecol[2], ecol[3]);
                        }
                        if (gl_edge_scale_loc >= 0) {
                            glProgramUniform1f(gl_edge_program, gl_edge_scale_loc, escale);
                        }
                        if (gl_edge_px_loc >= 0) {
                            glProgramUniform1f(gl_edge_program, gl_edge_px_loc, k_edge_px);
                        }
                    }
#endif
                    cmd->draw_indexed(r.index_count, 1, r.first_index, r.vertex_base, 0);
                }
            }

            // ── 主通道：切回主 PSO/program，逐范围绘制 ──────────────────────
            cmd->bind_graphics_pipeline(pipeline.get(), layout.get());
            cmd->bind_index_buffer(*ibuf, 0, rhi::index_type::uint32);
            for (const auto& r : ranges) {
                if (r.index_count == 0) continue;
                // 逐 draw 一次绑全三槽（父会话裁定：禁止非零 first_slot 分批绑）
                // t0 = 主贴图、t1 = sphere、t2 = toon；缺任一槽都补槽 0 的真实白纹理指针，
                // 不依赖 DX12 表堆的空指针占位（那是「绑了别人的贴图」语义）。
                const auto slot_ptr = [&textures](int32_t s) -> rhi::texture* {
                    if (s < 0 || static_cast<size_t>(s) >= textures.size() || !textures[s]) {
                        return textures[0].get();
                    }
                    return textures[s].get();
                };
                rhi::texture* tri[3] = { slot_ptr(r.texture_slot),
                                         slot_ptr(r.sphere_slot),
                                         slot_ptr(r.toon_slot) };
                cmd->bind_graphics_texture_table(0, tri, 3);

                // 材质参数（GL：vec4 uniform；DX12：根常量 b0 的 4 个 float4 槽）
                float diffuse[4]  = {1.0f, 1.0f, 1.0f, 1.0f};
                float specular[4] = {0.0f, 0.0f, 0.0f, 0.0f};   // rgb + 强度
                float ambient[4]  = {0.0f, 0.0f, 0.0f, 0.0f};   // rgb + edge_scale
                // flags 语义：[0] 生效的 sphere mode、[1] 是否走 t2 采样（1=是）、
                //            [2] 内置卡通编号（0..9）、[3] 是否描边材质
                float flags[4]    = {0.0f, 0.0f, 0.0f, 0.0f};
                if (r.mesh_index >= 0 && r.material_index >= 0 &&
                    static_cast<size_t>(r.mesh_index) < mesh_bindings.size()) {
                    const auto& binds = mesh_bindings[static_cast<size_t>(r.mesh_index)];
                    if (static_cast<size_t>(r.material_index) < binds.size()) {
                        const auto& b = binds[static_cast<size_t>(r.material_index)];
                        diffuse[0]  = b.diffuse[0];  diffuse[1]  = b.diffuse[1];
                        diffuse[2]  = b.diffuse[2];  diffuse[3]  = b.diffuse[3];
                        specular[0] = b.specular[0]; specular[1] = b.specular[1];
                        specular[2] = b.specular[2]; specular[3] = b.specular_strength;
                        ambient[0]  = b.ambient[0];  ambient[1]  = b.ambient[1];
                        ambient[2]  = b.ambient[2];  ambient[3]  = b.edge_scale;
                        flags[2]    = static_cast<float>(b.toon_index);
                        flags[3]    = b.has_edge() ? 1.0f : 0.0f;
                    }
                }
                // [0] 与 [1] 取「生效值」而非文件原值：贴图缺失时按退化路径走
                flags[0] = static_cast<float>(r.sphere_mode);
                flags[1] = (r.toon_slot > 0) ? 1.0f : 0.0f;
                if (is_dx) {
                    // DX12：根常量 b0 共 16 个 32bit（4 个 float4 槽），一次写全
                    // set_graphics_uniform_matrix4f 固定写 16 个 float
                    float params[16] = {0.0f};
                    params[0]  = diffuse[0];  params[1]  = diffuse[1];
                    params[2]  = diffuse[2];  params[3]  = diffuse[3];
                    params[4]  = specular[0]; params[5]  = specular[1];
                    params[6]  = specular[2]; params[7]  = specular[3];
                    params[8]  = ambient[0];  params[9]  = ambient[1];
                    params[10] = ambient[2];  params[11] = ambient[3];
                    params[12] = flags[0];    params[13] = flags[1];
                    params[14] = flags[2];    params[15] = flags[3];
                    cmd->set_graphics_uniform_matrix4f(0, params);
                }
#ifdef MYLIB_RHI_HAS_OPENGL
                else if (gl_program != 0) {
                    if (gl_diffuse_loc  >= 0) glProgramUniform4f(gl_program, gl_diffuse_loc,
                                                diffuse[0], diffuse[1], diffuse[2], diffuse[3]);
                    if (gl_specular_loc >= 0) glProgramUniform4f(gl_program, gl_specular_loc,
                                                specular[0], specular[1], specular[2], specular[3]);
                    if (gl_ambient_loc  >= 0) glProgramUniform4f(gl_program, gl_ambient_loc,
                                                ambient[0], ambient[1], ambient[2], ambient[3]);
                    if (gl_flags_loc    >= 0) glProgramUniform4f(gl_program, gl_flags_loc,
                                                flags[0], flags[1], flags[2], flags[3]);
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
        pipeline_edge.reset();
        pipeline.reset();
        layout_edge.reset();
        layout.reset();
        render_pass.reset();
        vs_edge.reset();
        fs_edge.reset();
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
