// upsample_shader.h - 上采样计算着色器（GLSL + HLSL）
//
// 职责：
// - nearest 模式 GPU 前向：每**输出**一线程，源 = (oh/sf, ow/sf)
// - nearest 模式 GPU 反向：每**输入**一线程（gather 式，无原子），
//   sum over sf×sf 块 —— 与 CPU backward 的 (sh, sw) 双层循环同序
// - 布局：image，按 [B,C,H,W] 展平（rank-3 [C,H,W] 等价 B=1）
//
// push_constants 布局（int[]，【约束】全部为 int 类型）：
//   前向 / 反向共用：
//   [0] = in_h   输入单图高 H
//   [1] = in_w   输入单图宽 W
//   [2] = out_c  外层总数 = B*C（按 image 展平）
//   [3] = scale  上采样倍数 scale_factor（>0）
//
// 线程映射：
//   前向：每输出元素一个全局 ID（total < out_c * H*sf * W*sf）
//   反向：每输入元素一个全局 ID（total < out_c * H * W）

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Upsample Forward（nearest，GLSL 430）
// binding: [0]=输入 x, [1]=输出 y
// push_constants: [0]=in_h, [1]=in_w, [2]=out_c, [3]=scale
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_upsample_forward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float x[]; };
layout(std430, binding = 1) buffer Output { float y[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H
uniform int push_constant_1_1;  // in_w：输入单图宽 W
uniform int push_constant_1_2;  // out_c：外层总数 = B*C
uniform int push_constant_1_3;  // scale：上采样倍数 sf

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int sf = push_constant_1_3;
    if (sf <= 0 || h <= 0 || w <= 0) return;

    int out_h = h * sf;
    int out_w = w * sf;
    if (total >= uint(oc * out_h * out_w)) return;

    // 输出展平索引 → (外层 oc_i, 行 oh, 列 ow)
    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int oc_i = t / out_h;

    // nearest 源坐标（整除即最近邻，与 CPU h*sf+sh → 源 h 一一对应）
    int ih = oh / sf;
    int iw = ow / sf;
    uint src = uint(oc_i) * uint(h * w) + uint(ih) * uint(w) + uint(iw);
    y[total] = x[src];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Upsample Backward（nearest，gather 式、无原子，GLSL 430）
// 每输入一线程：dx[i] = Σ_{sh,sw} dy[out 块]，累加顺序 (sh,sw) 与 CPU 一致
// binding: [0]=grad_output dy, [1]=grad_input dx
// push_constants: [0]=in_h, [1]=in_w, [2]=out_c, [3]=scale
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_upsample_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput { float dy[]; };
layout(std430, binding = 1) buffer GradInput  { float dx[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H
uniform int push_constant_1_1;  // in_w：输入单图宽 W
uniform int push_constant_1_2;  // out_c：外层总数 = B*C
uniform int push_constant_1_3;  // scale：上采样倍数 sf

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int sf = push_constant_1_3;
    if (sf <= 0 || h <= 0 || w <= 0) return;
    if (total >= uint(oc * h * w)) return;

    // 输入展平索引 → (外层, 行 ih, 列 iw)
    int iw = int(total) % w;
    int t  = int(total) / w;
    int ih = t % h;
    int oc_i = t / h;

    uint ch_in  = uint(oc_i) * uint(h * w);
    int out_h = h * sf;
    int out_w = w * sf;
    uint ch_out = uint(oc_i) * uint(out_h * out_w);

    // 与 CPU backward 相同：for sh { for sw { sum += gout[...] } }
    float sum = 0.0;
    for (int sh = 0; sh < sf; sh++) {
        int oh = ih * sf + sh;
        for (int sw = 0; sw < sf; sw++) {
            int ow = iw * sf + sw;
            uint oi = ch_out + uint(oh) * uint(out_w) + uint(ow);
            sum += dy[oi];
        }
    }
    dx[ch_in + uint(ih) * uint(w) + uint(iw)] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Upsample Forward（nearest，DX12/HLSL）
// 与 k_upsample_forward_glsl 语义一致
// binding: u0=输入 x, u1=输出 y
// push_constants: [0]=in_h, [1]=in_w, [2]=out_c, [3]=scale（cbuffer 4 int 对齐）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_upsample_forward_hlsl = R"(
RWStructuredBuffer<float> xbuf : register(u0);
RWStructuredBuffer<float> ybuf : register(u1);

cbuffer UpsampleParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // scale sf
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int sf = push_constant_1_3;
    if (sf <= 0 || h <= 0 || w <= 0) return;

    int out_h = h * sf;
    int out_w = w * sf;
    if (total >= uint(oc * out_h * out_w)) return;

    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int oc_i = t / out_h;

    int ih = oh / sf;
    int iw = ow / sf;
    uint src = uint(oc_i) * uint(h * w) + uint(ih) * uint(w) + uint(iw);
    ybuf[total] = xbuf[src];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Upsample Backward（nearest，gather 式、无原子，DX12/HLSL）
// 与 k_upsample_backward_glsl 语义一致（每输入一线程，无 CAS / 非 raw 视图）
// binding: u0=grad_output, u1=grad_input
// push_constants: [0]=in_h, [1]=in_w, [2]=out_c, [3]=scale
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_upsample_backward_hlsl = R"(
RWStructuredBuffer<float> dybuf : register(u0);
RWStructuredBuffer<float> dxbuf : register(u1);

cbuffer UpsampleBackwardParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // scale sf
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int sf = push_constant_1_3;
    if (sf <= 0 || h <= 0 || w <= 0) return;
    if (total >= uint(oc * h * w)) return;

    int iw = int(total) % w;
    int t  = int(total) / w;
    int ih = t % h;
    int oc_i = t / h;

    uint ch_in = uint(oc_i) * uint(h * w);
    int out_h = h * sf;
    int out_w = w * sf;
    uint ch_out = uint(oc_i) * uint(out_h * out_w);

    float sum = 0.0;
    for (int sh = 0; sh < sf; sh++) {
        int oh = ih * sf + sh;
        for (int sw = 0; sw < sf; sw++) {
            int ow = iw * sf + sw;
            uint oi = ch_out + uint(oh) * uint(out_w) + uint(ow);
            sum += dybuf[oi];
        }
    }
    dxbuf[ch_in + uint(ih) * uint(w) + uint(iw)] = sum;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 变体（约定同 conv2d_gemm_shader.h P2 块）。
// nearest 模式的源坐标计算（oh/sf 等）恒在 int 域、sum 累加恒 float —— 坐标/
// 系数强制 float（方案 §10 P2 ⑤）在此自动满足（half 只出现在读写两端）。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_upsample_forward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { uint x[]; };
layout(std430, binding = 1) buffer Output { uint y[]; };

uniform int push_constant_1_0;  // in_h
uniform int push_constant_1_1;  // in_w
uniform int push_constant_1_2;  // out_c = B*C
uniform int push_constant_1_3;  // scale sf

float load_x(int i) {
    uint w = x[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_y(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(y[wi], 0xFFFF0000u); atomicOr(y[wi], h); }
    else              { atomicAnd(y[wi], 0x0000FFFFu); atomicOr(y[wi], h << 16); }
}

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int sf = push_constant_1_3;
    if (sf <= 0 || h <= 0 || w <= 0) return;

    int out_h = h * sf;
    int out_w = w * sf;
    if (total >= uint(oc * out_h * out_w)) return;

    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int oc_i = t / out_h;

    // nearest 源坐标（int 域，与 fp32 版逐 token 相同）
    int ih = oh / sf;
    int iw = ow / sf;
    int src = oc_i * (h * w) + ih * w + iw;
    store_y(int(total), load_x(src));
}
)";

inline const char* k_upsample_backward_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput { uint dy[]; };
layout(std430, binding = 1) buffer GradInput  { uint dx[]; };

uniform int push_constant_1_0;  // in_h
uniform int push_constant_1_1;  // in_w
uniform int push_constant_1_2;  // out_c = B*C
uniform int push_constant_1_3;  // scale sf

float load_dy(int i) {
    uint w = dy[i >> 1];
    return unpackHalf2x16((i & 1) == 0 ? w : (w >> 16)).x;
}
void store_dx(int i, float v) {
    uint h = packHalf2x16(vec2(v, 0.0)) & 0xFFFFu;
    uint wi = uint(i >> 1);
    if ((i & 1) == 0) { atomicAnd(dx[wi], 0xFFFF0000u); atomicOr(dx[wi], h); }
    else              { atomicAnd(dx[wi], 0x0000FFFFu); atomicOr(dx[wi], h << 16); }
}

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int sf = push_constant_1_3;
    if (sf <= 0 || h <= 0 || w <= 0) return;
    if (total >= uint(oc * h * w)) return;

    int iw = int(total) % w;
    int t  = int(total) / w;
    int ih = t % h;
    int oc_i = t / h;

    int ch_in  = oc_i * (h * w);
    int out_h = h * sf;
    int out_w = w * sf;
    int ch_out = oc_i * (out_h * out_w);

    // sum 累加恒 float（§6）
    float sum = 0.0;
    for (int sh = 0; sh < sf; sh++) {
        int oh = ih * sf + sh;
        for (int sw = 0; sw < sf; sw++) {
            int ow = iw * sf + sw;
            sum += load_dy(ch_out + oh * out_w + ow);
        }
    }
    store_dx(ch_in + ih * w + iw, sum);
}
)";

inline const char* k_upsample_forward_fp16_hlsl = R"(
RWStructuredBuffer<uint> xbuf : register(u0);
RWStructuredBuffer<uint> ybuf : register(u1);

cbuffer UpsampleParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // scale sf
}

float load_x(int i) {
    uint w = xbuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_y(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(ybuf[wi], 0xFFFF0000u); InterlockedOr(ybuf[wi], h); }
    else              { InterlockedAnd(ybuf[wi], 0x0000FFFFu); InterlockedOr(ybuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int sf = push_constant_1_3;
    if (sf <= 0 || h <= 0 || w <= 0) return;

    int out_h = h * sf;
    int out_w = w * sf;
    if (total >= uint(oc * out_h * out_w)) return;

    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int oc_i = t / out_h;

    int ih = oh / sf;
    int iw = ow / sf;
    int src = oc_i * (h * w) + ih * w + iw;
    store_y(int(total), load_x(src));
}
)";

inline const char* k_upsample_backward_fp16_hlsl = R"(
RWStructuredBuffer<uint> dybuf : register(u0);
RWStructuredBuffer<uint> dxbuf : register(u1);

cbuffer UpsampleBackwardParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // scale sf
}

float load_dy(int i) {
    uint w = dybuf[i >> 1];
    return f16tof32(((i & 1) == 0) ? (w & 0xFFFFu) : (w >> 16));
}
void store_dx(int i, float v) {
    uint h = f32tof16(v) & 0xFFFFu;
    uint wi = (uint)i >> 1;
    if ((i & 1) == 0) { InterlockedAnd(dxbuf[wi], 0xFFFF0000u); InterlockedOr(dxbuf[wi], h); }
    else              { InterlockedAnd(dxbuf[wi], 0x0000FFFFu); InterlockedOr(dxbuf[wi], h << 16); }
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int sf = push_constant_1_3;
    if (sf <= 0 || h <= 0 || w <= 0) return;
    if (total >= uint(oc * h * w)) return;

    int iw = int(total) % w;
    int t  = int(total) / w;
    int ih = t % h;
    int oc_i = t / h;

    int ch_in = oc_i * (h * w);
    int out_h = h * sf;
    int out_w = w * sf;
    int ch_out = oc_i * (out_h * out_w);

    float sum = 0.0;
    for (int sh = 0; sh < sf; sh++) {
        int oh = ih * sf + sh;
        for (int sw = 0; sw < sf; sw++) {
            int ow = iw * sf + sw;
            sum += load_dy(ch_out + oh * out_w + ow);
        }
    }
    store_dx(ch_in + ih * w + iw, sum);
}
)";

} // namespace AI::neural_network::gpu::shaders
