// layout_adaptor_shader.h - 布局适配器 GPU 计算着色器（GLSL）
//
// 职责：
// - image→sequence: [B,C,H,W] flatten spatial → [B, H*W, C]
// - sequence→image: [B, T, C] reshape → [B, C, H, W]
//
// 算法：
//   每线程一个输出元素，通过坐标映射找到输入位置
//
// 常量清单（fp32 四常量零改动 + fp16 packed 四常量纯追加）：
// - fp32：k_layout_image_to_seq_{glsl,hlsl} / k_layout_seq_to_image_{glsl,hlsl}
// - fp16 packed：k_layout_image_to_seq_fp16_{glsl,hlsl} /
//                k_layout_seq_to_image_fp16_{glsl,hlsl}
//   （uint 缓冲半字 pack；布局逻辑与 fp32 逐 token 相同；
//     写端 odd/even 原子——置换双射每 dst 恰一线程，但 packed word 两半共享）
//
// 【约束】uniform 必须命名为 push_constant_1_N，全部为 int 类型

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// image→sequence: [B,C,H,W] → [B, H*W, C]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(B,C,H,W), [1]=output(B,T,C) where T=H*W
// push_constants: [0]=B, [1]=C, [2]=H, [3]=W, [4]=total_elems(B*T*C)
inline const char* k_layout_image_to_seq_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer In  { float d[]; } in_buf;
layout(std430, binding = 1) buffer Out { float d[]; } out_buf;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C
uniform int push_constant_1_2;  // H
uniform int push_constant_1_3;  // W
uniform int push_constant_1_4;  // total_elems = B*H*W*C

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_4)) return;

    int B = push_constant_1_0;
    int C = push_constant_1_1;
    int H = push_constant_1_2;
    int W = push_constant_1_3;
    int T = H * W;
    int HW = H * W;

    // gid → output[b, t, c]
    int c = int(gid) % C;
    int t = (int(gid) / C) % T;
    int b = int(gid) / (T * C);

    // input[b, c, h, w] where t = h*W + w
    int h = t / W;
    int w = t % W;
    uint src = uint(b * (C * HW) + c * HW + h * W + w);

    out_buf.d[gid] = in_buf.d[src];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// sequence→image: [B, T, C] → [B, C, H, W]
// ═══════════════════════════════════════════════════════════════════════════
// binding: [0]=input(B,T,C), [1]=output(B,C,H,W)
// push_constants: [0]=B, [1]=C, [2]=H, [3]=W, [4]=total_elems(B*C*H*W)
inline const char* k_layout_seq_to_image_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer In  { float d[]; } in_buf;
layout(std430, binding = 1) buffer Out { float d[]; } out_buf;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C
uniform int push_constant_1_2;  // H
uniform int push_constant_1_3;  // W
uniform int push_constant_1_4;  // total_elems = B*C*H*W

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_4)) return;

    int B = push_constant_1_0;
    int C = push_constant_1_1;
    int H = push_constant_1_2;
    int W = push_constant_1_3;
    int T = H * W;

    // gid → output[b, c, h, w]
    int w = int(gid) % W;
    int h = (int(gid) / W) % H;
    int c = (int(gid) / (W * H)) % C;
    int b = int(gid) / (W * H * C);

    // input[b, t, c] where t = h*W + w
    int t = h * W + w;
    uint src = uint(b * (T * C) + t * C + c);

    out_buf.d[gid] = in_buf.d[src];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// image→sequence HLSL（DX12 原生）：[B,C,H,W] → [B, H*W, C]
// binding: u0=input(B,C,H,W), u1=output(B,T,C) where T=H*W
// push_constants: [0]=B,[1]=C,[2]=H,[3]=W,[4]=total_elems(B*T*C)
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_layout_image_to_seq_hlsl = R"(
RWStructuredBuffer<float> in_buf  : register(u0);
RWStructuredBuffer<float> out_buf : register(u1);

cbuffer ImageToSeqParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C
    int push_constant_1_2;  // H
    int push_constant_1_3;  // W
    int push_constant_1_4;  // total_elems = B*H*W*C
    int push_constant_1_5;  // placeholder (alignment)
    int push_constant_1_6;  // placeholder (alignment)
    int push_constant_1_7;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_4)) return;

    int B = push_constant_1_0;
    int C = push_constant_1_1;
    int H = push_constant_1_2;
    int W = push_constant_1_3;
    int T = H * W;
    int HW = H * W;

    int c = int(gid) % C;
    int t = (int(gid) / C) % T;
    int b = int(gid) / (T * C);

    int h = t / W;
    int w = t % W;
    uint src = uint(b * (C * HW) + c * HW + h * W + w);

    out_buf[gid] = in_buf[src];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// sequence→image HLSL（DX12 原生）：[B, T, C] → [B, C, H, W]
// binding: u0=input(B,T,C), u1=output(B,C,H,W)
// push_constants: [0]=B,[1]=C,[2]=H,[3]=W,[4]=total_elems(B*C*H*W)
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_layout_seq_to_image_hlsl = R"(
RWStructuredBuffer<float> in_buf  : register(u0);
RWStructuredBuffer<float> out_buf : register(u1);

cbuffer SeqToImageParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C
    int push_constant_1_2;  // H
    int push_constant_1_3;  // W
    int push_constant_1_4;  // total_elems = B*C*H*W
    int push_constant_1_5;  // placeholder (alignment)
    int push_constant_1_6;  // placeholder (alignment)
    int push_constant_1_7;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_4)) return;

    int B = push_constant_1_0;
    int C = push_constant_1_1;
    int H = push_constant_1_2;
    int W = push_constant_1_3;
    int T = H * W;

    int w = int(gid) % W;
    int h = (int(gid) / W) % H;
    int c = (int(gid) / (W * H)) % C;
    int b = int(gid) / (W * H * C);

    int t = h * W + w;
    uint src = uint(b * (T * C) + t * C + c);

    out_buf[gid] = in_buf[src];
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// P2 路线 A · fp16 packed 变体（约定同 concat_shader.h / channel_slice_shader.h）。
// 纯置换拷贝：读端 unpack→float、写端原子 pack；**布局逻辑与 fp32 版
// 逐 token 相同**。写端原子：置换虽双射（每输出元素恰被一线程写），
// 但 packed word 的 odd/even 两半仍由相邻 dst 共享 ⇒ atomicAnd+atomicOr。
// push 常量与 fp32 版同布局 {B,C,H,W,total}。
// ═══════════════════════════════════════════════════════════════════════════

// image→sequence fp16 GLSL：[B,C,H,W] → [B, H*W, C]
inline const char* k_layout_image_to_seq_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer In  { uint d[]; } in_buf;
layout(std430, binding = 1) buffer Out { uint d[]; } out_buf;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C
uniform int push_constant_1_2;  // H
uniform int push_constant_1_3;  // W
uniform int push_constant_1_4;  // total_elems = B*H*W*C

float load_half(uint i) {
    uint w = in_buf.d[i >> 1];
    return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x;
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_4)) return;

    int C = push_constant_1_1;
    int H = push_constant_1_2;
    int W = push_constant_1_3;
    int T = H * W;
    int HW = H * W;

    // gid → output[b, t, c]（与 fp32 版逐 token 相同）
    int c = int(gid) % C;
    int t = (int(gid) / C) % T;
    int b = int(gid) / (T * C);

    // input[b, c, h, w] where t = h*W + w
    int h = t / W;
    int w = t % W;
    uint src = uint(b * (C * HW) + c * HW + h * W + w);

    float val = load_half(src);
    uint h16 = packHalf2x16(vec2(val, 0.0)) & 0xFFFFu;
    uint wi = gid >> 1;
    if ((gid & 1u) == 0u) { atomicAnd(out_buf.d[wi], 0xFFFF0000u); atomicOr(out_buf.d[wi], h16); }
    else                  { atomicAnd(out_buf.d[wi], 0x0000FFFFu); atomicOr(out_buf.d[wi], h16 << 16); }
}
)";

// sequence→image fp16 GLSL：[B, T, C] → [B, C, H, W]
inline const char* k_layout_seq_to_image_fp16_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer In  { uint d[]; } in_buf;
layout(std430, binding = 1) buffer Out { uint d[]; } out_buf;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C
uniform int push_constant_1_2;  // H
uniform int push_constant_1_3;  // W
uniform int push_constant_1_4;  // total_elems = B*C*H*W

float load_half(uint i) {
    uint w = in_buf.d[i >> 1];
    return unpackHalf2x16((i & 1u) == 0u ? w : (w >> 16)).x;
}

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_4)) return;

    int C = push_constant_1_1;
    int H = push_constant_1_2;
    int W = push_constant_1_3;
    int T = H * W;

    // gid → output[b, c, h, w]（与 fp32 版逐 token 相同）
    int w = int(gid) % W;
    int h = (int(gid) / W) % H;
    int c = (int(gid) / (W * H)) % C;
    int b = int(gid) / (W * H * C);

    // input[b, t, c] where t = h*W + w
    int t = h * W + w;
    uint src = uint(b * (T * C) + t * C + c);

    float val = load_half(src);
    uint h16 = packHalf2x16(vec2(val, 0.0)) & 0xFFFFu;
    uint wi = gid >> 1;
    if ((gid & 1u) == 0u) { atomicAnd(out_buf.d[wi], 0xFFFF0000u); atomicOr(out_buf.d[wi], h16); }
    else                  { atomicAnd(out_buf.d[wi], 0x0000FFFFu); atomicOr(out_buf.d[wi], h16 << 16); }
}
)";

// image→sequence fp16 HLSL：[B,C,H,W] → [B, H*W, C]
inline const char* k_layout_image_to_seq_fp16_hlsl = R"(
RWStructuredBuffer<uint> in_buf  : register(u0);
RWStructuredBuffer<uint> out_buf : register(u1);

cbuffer ImageToSeqFp16Params : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C
    int push_constant_1_2;  // H
    int push_constant_1_3;  // W
    int push_constant_1_4;  // total_elems = B*H*W*C
    int push_constant_1_5;  // placeholder (alignment)
    int push_constant_1_6;  // placeholder (alignment)
    int push_constant_1_7;  // placeholder (alignment)
}

float load_half(uint i) {
    uint w = in_buf[i >> 1];
    return f16tof32(((i & 1u) == 0u) ? (w & 0xFFFFu) : (w >> 16));
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_4)) return;

    int C = push_constant_1_1;
    int H = push_constant_1_2;
    int W = push_constant_1_3;
    int T = H * W;
    int HW = H * W;

    int c = int(gid) % C;
    int t = (int(gid) / C) % T;
    int b = int(gid) / (T * C);

    int h = t / W;
    int w = t % W;
    uint src = uint(b * (C * HW) + c * HW + h * W + w);

    float val = load_half(src);
    uint h16 = f32tof16(val) & 0xFFFFu;
    uint wi = gid >> 1;
    if ((gid & 1u) == 0u) { InterlockedAnd(out_buf[wi], 0xFFFF0000u); InterlockedOr(out_buf[wi], h16); }
    else                  { InterlockedAnd(out_buf[wi], 0x0000FFFFu); InterlockedOr(out_buf[wi], h16 << 16); }
}
)";

// sequence→image fp16 HLSL：[B, T, C] → [B, C, H, W]
inline const char* k_layout_seq_to_image_fp16_hlsl = R"(
RWStructuredBuffer<uint> in_buf  : register(u0);
RWStructuredBuffer<uint> out_buf : register(u1);

cbuffer SeqToFp16ImageParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C
    int push_constant_1_2;  // H
    int push_constant_1_3;  // W
    int push_constant_1_4;  // total_elems = B*C*H*W
    int push_constant_1_5;  // placeholder (alignment)
    int push_constant_1_6;  // placeholder (alignment)
    int push_constant_1_7;  // placeholder (alignment)
}

float load_half(uint i) {
    uint w = in_buf[i >> 1];
    return f16tof32(((i & 1u) == 0u) ? (w & 0xFFFFu) : (w >> 16));
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_4)) return;

    int C = push_constant_1_1;
    int H = push_constant_1_2;
    int W = push_constant_1_3;
    int T = H * W;

    int w = int(gid) % W;
    int h = (int(gid) / W) % H;
    int c = (int(gid) / (W * H)) % C;
    int b = int(gid) / (W * H * C);

    int t = h * W + w;
    uint src = uint(b * (T * C) + t * C + c);

    float val = load_half(src);
    uint h16 = f32tof16(val) & 0xFFFFu;
    uint wi = gid >> 1;
    if ((gid & 1u) == 0u) { InterlockedAnd(out_buf[wi], 0xFFFF0000u); InterlockedOr(out_buf[wi], h16); }
    else                  { InterlockedAnd(out_buf[wi], 0x0000FFFFu); InterlockedOr(out_buf[wi], h16 << 16); }
}
)";

} // namespace AI::neural_network::gpu::shaders
