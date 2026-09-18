// pooling_shader.h - 池化计算着色器（GLSL）
//
// 职责：
// - 提供 MaxPool / AvgPool 的 GPU 前向快路径
//   - k_pooling_2x2_glsl：仅 kernel=2x2、stride=2 场景
//   - k_pooling_general_glsl：支持任意 kernel_size x kernel_size，任意 stride / padding
// - 提供 MaxPool / AvgPool 的 GPU 反向快路径
//   - k_maxpool_backward_glsl：将 grad_input 散射到最大值位置
//   - k_avgpool_backward_glsl：将 grad_output 均匀分配到 kernel 窗口
// - 输入 SSBO x[] 按 [B,C,H,W] 展平
// - 输出 SSBO y[] 尺寸 [B,C,OH,OW]
// - 独立成文件，不写入弃用文件 rhi/compute_shader.h（见 GPU spec 1.5）
//
// push_constants 布局（int[]，【约束】全部为int类型）：
//   前向着色器：
//   [0] = in_h  输入单图高 H
//   [1] = in_w  输入单图宽 W
//   [2] = out_c 外层总数 = B * C（按 image [B,C,H,W] 展平）
//   [3] = mode  池化模式：0=Max 1=Avg
//   通用前向着色器额外：
//   [4] = kernel_size  池化窗口大小 K（K×K 正方形窗口）
//   [5] = stride       步幅 S
//   [6] = padding      填充 P（零填充）
//   [7] = out_h        输出单图高 OH
//   [8] = out_w        输出单图宽 OW
//   反向着色器：
//   [0] = in_h        输入单图高 H
//   [1] = in_w        输入单图宽 W
//   [2] = out_c       外层总数 = B * C
//   [3] = kernel_size 池化窗口大小 K
//   [4] = stride      步幅 S
//   [5] = padding     填充 P
//   [6] = out_h       输出单图高 OH
//   [7] = out_w       输出单图宽 OW
//
// 线程映射：每输出元素一个全局 ID（gl_GlobalInvocationID.x = 输出展平索引）

#pragma once

#include <string>

namespace AI::neural_network::gpu::shaders {

// 2x2 池化前向计算着色器（GLSL 430）
inline const char* k_pooling_2x2_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float x[]; };
layout(std430, binding = 1) buffer Output { float y[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H（偶数）
uniform int push_constant_1_1;  // in_w：输入单图宽 W（偶数）
uniform int push_constant_1_2;  // out_c：外层总数 = B*C（按 image [B,C,H,W] 展平）
uniform int push_constant_1_3;  // mode：池化模式 0=Max 1=Avg

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h = push_constant_1_0;
    int w = push_constant_1_1;
    int oc = push_constant_1_2;
    int md = push_constant_1_3;
    int out_h = h / 2;
    int out_w = w / 2;
    if (total >= uint(oc * out_h * out_w)) return;

    // 输出展平索引 → (外层 ic, 行 oh, 列 ow)
    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int ic = t / out_h;

    // 输入 2x2 邻域左上角基址
    uint base = uint(ic) * uint(h * w) + uint(oh * 2) * uint(w) + uint(ow * 2);

    float v00 = x[base];
    float v01 = x[base + 1u];
    float v10 = x[base + uint(w)];
    float v11 = x[base + uint(w) + 1u];

    if (md == 0) {
        // Max 池化：取四者最大值
        float m = max(max(v00, v01), max(v10, v11));
        y[total] = m;
    } else {
        // Avg 池化：H、W 为偶数且无 padding，窗口恒为 4 个有效元素
        y[total] = (v00 + v01 + v10 + v11) * 0.25;
    }
}
)";

// 通用池化前向计算着色器（GLSL 430）— 支持任意 kernel_size x kernel_size
//
// 职责：
// - 支持任意 kernel_size x kernel_size 的 MaxPool / AvgPool 前向计算
// - 2D dispatch（OW, OH），通道批处理（B*C 个通道层展平为一个维度）
// - 每线程处理一个输出元素，遍历 kernel 窗口
// - Avg 模式正确处理 padding 边界（仅累加有效输入元素）
//
// push_constants 布局（int[9]，【约束】全部为 int 类型）：
//   [0] = in_h        输入单图高 H
//   [1] = in_w        输入单图宽 W
//   [2] = out_c       外层总数 = B * C
//   [3] = mode        池化模式：0=Max 1=Avg
//   [4] = kernel_size 池化窗口大小 K（K×K 正方形窗口）
//   [5] = stride      步幅 S
//   [6] = padding     填充 P（零填充）
//   [7] = out_h       输出单图高 OH
//   [8] = out_w       输出单图宽 OW
//
// 线程映射：每输出元素一个全局 ID（gl_GlobalInvocationID.x = 输出展平索引）
inline const char* k_pooling_general_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Input  { float x[]; };
layout(std430, binding = 1) buffer Output { float y[]; };

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H
uniform int push_constant_1_1;  // in_w：输入单图宽 W
uniform int push_constant_1_2;  // out_c：外层总数 = B*C（按 image [B,C,H,W] 展平）
uniform int push_constant_1_3;  // mode：池化模式 0=Max 1=Avg
uniform int push_constant_1_4;  // kernel_size：池化窗口大小 K（K×K）
uniform int push_constant_1_5;  // stride：步幅 S
uniform int push_constant_1_6;  // padding：填充 P
uniform int push_constant_1_7;  // out_h：输出单图高 OH
uniform int push_constant_1_8;  // out_w：输出单图宽 OW

void main() {
    uint total = gl_GlobalInvocationID.x;

    int h      = push_constant_1_0;  // 输入高
    int w      = push_constant_1_1;  // 输入宽
    int oc     = push_constant_1_2;  // B*C
    int md     = push_constant_1_3;  // 模式
    int ks     = push_constant_1_4;  // kernel_size
    int st     = push_constant_1_5;  // stride
    int pd     = push_constant_1_6;  // padding
    int oh_out = push_constant_1_7;  // 输出高
    int ow_out = push_constant_1_8;  // 输出宽

    // 总输出元素数 = oc * oh_out * ow_out
    if (total >= uint(oc * oh_out * ow_out)) return;

    // 输出展平索引 → (外层 ic, 行 oh, 列 ow)
    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    // 输入通道基址（展平后每个通道占 h * w 个元素）
    uint ch_base = uint(ic) * uint(h * w);

    if (md == 0) {
        // ==================== Max 池化 ====================
        float max_val = -3.4028235e+38;  // -FLT_MAX

        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            // 跳过超出上边界和下边界的行
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                // 跳过超出左边界和右边界的列
                if (in_col < 0 || in_col >= w) continue;
                float val = x[ch_base + uint(in_row) * uint(w) + uint(in_col)];
                max_val = max(max_val, val);
            }
        }

        y[total] = max_val;
    } else {
        // ==================== Avg 池化 ====================
        float sum = 0.0;
        int count = 0;

        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                sum += x[ch_base + uint(in_row) * uint(w) + uint(in_col)];
                count++;
            }
        }

        // 安全除法：count > 0（至少有一个有效元素）
        y[total] = sum / float(count);
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// MaxPool Backward: 将 grad_output 散射到最大值位置
// ═══════════════════════════════════════════════════════════════════════════
// 对每个输出位置 (oh, ow, ic)：
//   1. 读取 forward_output 中该位置的值（即前向时的最大值）
//   2. 在 kernel 窗口内找到输入中等于该最大值的位置
//   3. 将 grad_output 通过 CAS 原子浮点加法累加到 grad_input 对应位置
//
// binding: [0]=grad_output, [1]=input(原始输入), [2]=forward_output(前向输出),
//          [3]=grad_input(uint 视图，需调用方预置为零)
// push_constants: [0]=in_h, [1]=in_w, [2]=B*C, [3]=kernel_size,
//                 [4]=stride, [5]=padding, [6]=out_h, [7]=out_w
//
// 线程映射：每输出元素一个线程（gl_GlobalInvocationID.x = 输出展平索引）
inline const char* k_maxpool_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput  { float dy[]; };
layout(std430, binding = 1) buffer Input       { float x[]; };
layout(std430, binding = 2) buffer FwdOutput   { float y[]; };
layout(std430, binding = 3) buffer GradInput   { uint dxu[]; };

// ── 浮点原子加法（核心 atomicCompSwap CAS 循环，GLSL 4.2+，无需任何扩展）──
// 为什么不用 `atomicAdd(dx[idx], float)`：该形式需要 GL_EXT_shader_atomic_float 或
// GL_NV_shader_atomic_float，而本机驱动（AMD Radeon 610M / GL 4.6 Core）**两者皆无**
// （glew_manager::is_extension_supported 实测均返回 false）；更隐蔽的是 `#extension`
// 声明本身不报错、却在 `atomicAdd` 处报 "no matching overloaded function found"
// ⇒ 「写了扩展名」不等于「该驱动提供 float 重载」。
// 与 HLSL 侧的 AtomicAddFloat（RWByteAddressBuffer + InterlockedCompareExchange）语义同构：
// 同一线程映射、同一 dispatch 组数、同一 push_constants 语义。
// dx 缓冲按 uint 视图声明：std430 下 uint 与 float 的数组步长都是 4 字节，布局完全一致。
void AtomicAddFloat(uint idx, float val) {
    uint assumed = dxu[idx];
    uint prev;
    do {
        prev = assumed;
        assumed = atomicCompSwap(dxu[idx], prev, floatBitsToUint(uintBitsToFloat(prev) + val));
    } while (assumed != prev);
}

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H
uniform int push_constant_1_1;  // in_w：输入单图宽 W
uniform int push_constant_1_2;  // out_c：外层总数 = B*C
uniform int push_constant_1_3;  // kernel_size：池化窗口大小 K
uniform int push_constant_1_4;  // stride：步幅 S
uniform int push_constant_1_5;  // padding：填充 P
uniform int push_constant_1_6;  // out_h：输出单图高 OH
uniform int push_constant_1_7;  // out_w：输出单图宽 OW

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;  // 输入高
    int w  = push_constant_1_1;  // 输入宽
    int oc = push_constant_1_2;  // B*C
    int ks = push_constant_1_3;  // kernel_size
    int st = push_constant_1_4;  // stride
    int pd = push_constant_1_5;  // padding
    int oh_out = push_constant_1_6;  // 输出高
    int ow_out = push_constant_1_7;  // 输出宽

    if (total >= uint(oc * oh_out * ow_out)) return;

    // 输出展平索引 → (外层 ic, 行 oh, 列 ow)
    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base_in  = uint(ic) * uint(h * w);       // 输入通道基址
    uint ch_base_out = uint(ic) * uint(oh_out * ow_out);  // 输出通道基址

    uint out_idx = ch_base_out + uint(oh) * uint(ow_out) + uint(ow);

    float grad_val = dy[out_idx];
    float max_val  = y[out_idx];  // 前向输出 = 该窗口的最大值

    // 在 kernel 窗口内查找输入中与 max_val 相等的位置
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            uint in_idx = ch_base_in + uint(in_row) * uint(w) + uint(in_col);
            if (x[in_idx] == max_val) {
                AtomicAddFloat(in_idx, grad_val);
                return;  // 散射到第一个匹配位置后退出
            }
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// AvgPool Backward: 将 grad_output 均匀分配到 kernel 窗口
// ═══════════════════════════════════════════════════════════════════════════
// 对每个输出位置 (oh, ow, ic)：
//   1. 统计 kernel 窗口内有效（不越界）输入位置个数 count
//   2. 将 grad_output / count 通过 CAS 原子浮点加法累加到每个有效输入位置
//
// binding: [0]=grad_output, [1]=grad_input(uint 视图，需调用方预置为零)
// push_constants: [0]=in_h, [1]=in_w, [2]=B*C, [3]=kernel_size,
//                 [4]=stride, [5]=padding, [6]=out_h, [7]=out_w
//
// 线程映射：每输出元素一个线程（gl_GlobalInvocationID.x = 输出展平索引）
inline const char* k_avgpool_backward_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer GradOutput  { float dy[]; };
layout(std430, binding = 1) buffer GradInput   { uint dxu[]; };

// ── 浮点原子加法（CAS 循环；理由与 k_maxpool_backward_glsl 中的同名助手完全一致）──
// 本机驱动不提供任何浮点原子扩展 ⇒ 只能走核心 atomicCompSwap；
// 与 HLSL 侧 AtomicAddFloat 同构（同线程映射 / 同 dispatch 组数 / 同 push_constants 语义）。
void AtomicAddFloat(uint idx, float val) {
    uint assumed = dxu[idx];
    uint prev;
    do {
        prev = assumed;
        assumed = atomicCompSwap(dxu[idx], prev, floatBitsToUint(uintBitsToFloat(prev) + val));
    } while (assumed != prev);
}

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // in_h：输入单图高 H
uniform int push_constant_1_1;  // in_w：输入单图宽 W
uniform int push_constant_1_2;  // out_c：外层总数 = B*C
uniform int push_constant_1_3;  // kernel_size：池化窗口大小 K
uniform int push_constant_1_4;  // stride：步幅 S
uniform int push_constant_1_5;  // padding：填充 P
uniform int push_constant_1_6;  // out_h：输出单图高 OH
uniform int push_constant_1_7;  // out_w：输出单图宽 OW

void main() {
    uint total = gl_GlobalInvocationID.x;
    int h  = push_constant_1_0;  // 输入高
    int w  = push_constant_1_1;  // 输入宽
    int oc = push_constant_1_2;  // B*C
    int ks = push_constant_1_3;  // kernel_size
    int st = push_constant_1_4;  // stride
    int pd = push_constant_1_5;  // padding
    int oh_out = push_constant_1_6;  // 输出高
    int ow_out = push_constant_1_7;  // 输出宽

    if (total >= uint(oc * oh_out * ow_out)) return;

    // 输出展平索引 → (外层 ic, 行 oh, 列 ow)
    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base = uint(ic) * uint(h * w);
    uint out_idx = uint(ic) * uint(oh_out * ow_out) + uint(oh) * uint(ow_out) + uint(ow);

    float grad_val = dy[out_idx];

    // 第一遍：统计 kernel 窗口内有效位置个数
    int count = 0;
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            count++;
        }
    }

    if (count == 0) return;

    // 第二遍：将 grad_output / count 均匀分配到每个有效位置
    float share = grad_val / float(count);
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            AtomicAddFloat(ch_base + uint(in_row) * uint(w) + uint(in_col), share);
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// DX12 原子浮点加法：CAS 循环 + RWByteAddressBuffer
// HLSL 不支持 atomicAdd(float)，通过字节地址缓冲 + InterlockedCompareExchange 实现
// ═══════════════════════════════════════════════════════════════════════════
// （此辅助函数内联于每个需要原子浮点加法的 HLSL shader 中）
// 注：GLSL 侧自 P3 起同样改用 CAS 循环（核心 `atomicCompSwap`）——原 `atomicAdd(float)` +
// `#extension GL_EXT_shader_atomic_float` 在本机驱动编译失败；两侧语义现已同构。

// 2x2 池化前向 HLSL（DX12 原生）
// binding: u0=输入 x, u1=输出 y
// push_constants: [0]=in_h,[1]=in_w,[2]=out_c,[3]=mode
inline const char* k_pooling_2x2_hlsl = R"(
RWStructuredBuffer<float> xbuf : register(u0);
RWStructuredBuffer<float> ybuf : register(u1);

cbuffer Pooling2x2Params : register(b0) {
    int push_constant_1_0;  // in_h：输入单图高 H
    int push_constant_1_1;  // in_w：输入单图宽 W
    int push_constant_1_2;  // out_c：外层总数 = B*C
    int push_constant_1_3;  // mode：池化模式 0=Max 1=Avg
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h = push_constant_1_0;
    int w = push_constant_1_1;
    int oc = push_constant_1_2;
    int md = push_constant_1_3;
    int out_h = h / 2;
    int out_w = w / 2;
    if (total >= uint(oc * out_h * out_w)) return;

    int ow = int(total) % out_w;
    int t  = int(total) / out_w;
    int oh = t % out_h;
    int ic = t / out_h;

    uint base = uint(ic) * uint(h * w) + uint(oh * 2) * uint(w) + uint(ow * 2);

    float v00 = xbuf[base];
    float v01 = xbuf[base + 1u];
    float v10 = xbuf[base + uint(w)];
    float v11 = xbuf[base + uint(w) + 1u];

    if (md == 0) {
        float m = max(max(v00, v01), max(v10, v11));
        ybuf[total] = m;
    } else {
        ybuf[total] = (v00 + v01 + v10 + v11) * 0.25;
    }
}
)";

// 通用池化前向 HLSL（DX12 原生）— 支持任意 kernel_size x kernel_size
// binding: u0=输入 x, u1=输出 y
// push_constants: [0]=in_h,[1]=in_w,[2]=out_c,[3]=mode,[4]=kernel_size,
//                 [5]=stride,[6]=padding,[7]=out_h,[8]=out_w
inline const char* k_pooling_general_hlsl = R"(
RWStructuredBuffer<float> xbuf : register(u0);
RWStructuredBuffer<float> ybuf : register(u1);

cbuffer PoolingGeneralParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // mode 0=Max 1=Avg
    int push_constant_1_4;  // kernel_size K
    int push_constant_1_5;  // stride S
    int push_constant_1_6;  // padding P
    int push_constant_1_7;  // out_h OH
    int push_constant_1_8;  // out_w OW
    int push_constant_1_9;  // placeholder (alignment)
    int push_constant_1_10; // placeholder (alignment)
    int push_constant_1_11; // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;

    int h      = push_constant_1_0;
    int w      = push_constant_1_1;
    int oc     = push_constant_1_2;
    int md     = push_constant_1_3;
    int ks     = push_constant_1_4;
    int st     = push_constant_1_5;
    int pd     = push_constant_1_6;
    int oh_out = push_constant_1_7;
    int ow_out = push_constant_1_8;

    if (total >= uint(oc * oh_out * ow_out)) return;

    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base = uint(ic) * uint(h * w);

    if (md == 0) {
        // Max 池化
        float max_val = -3.4028235e+38;
        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                float val = xbuf[ch_base + uint(in_row) * uint(w) + uint(in_col)];
                max_val = max(max_val, val);
            }
        }
        ybuf[total] = max_val;
    } else {
        // Avg 池化
        float sum = 0.0;
        int count = 0;
        for (int kh = 0; kh < ks; kh++) {
            int in_row = oh * st - pd + kh;
            if (in_row < 0 || in_row >= h) continue;
            for (int kw = 0; kw < ks; kw++) {
                int in_col = ow * st - pd + kw;
                if (in_col < 0 || in_col >= w) continue;
                sum += xbuf[ch_base + uint(in_row) * uint(w) + uint(in_col)];
                count++;
            }
        }
        ybuf[total] = sum / float(count);
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// MaxPool Backward HLSL（DX12 原生，CAS 循环原子浮点加法）
// binding: u0=grad_output, u1=input(原始输入), u2=forward_output(前向输出),
//          u3=grad_input(RWByteAddressBuffer，需调用方预置为零)
// push_constants: [0]=in_h,[1]=in_w,[2]=B*C,[3]=kernel_size,
//                 [4]=stride,[5]=padding,[6]=out_h,[7]=out_w
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_maxpool_backward_hlsl = R"(
RWStructuredBuffer<float> dybuf : register(u0);
RWStructuredBuffer<float> xbuf  : register(u1);
RWStructuredBuffer<float> ybuf  : register(u2);
RWByteAddressBuffer       dx_raw: register(u3);

cbuffer MaxPoolBackwardParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // kernel_size
    int push_constant_1_4;  // stride
    int push_constant_1_5;  // padding
    int push_constant_1_6;  // out_h
    int push_constant_1_7;  // out_w
}

void AtomicAddFloat(uint idx, float val) {
    uint addr = idx * 4u;
    uint old_bits = dx_raw.Load(addr);
    uint new_bits;
    uint orig;
    [allow_uav_condition]
    do {
        new_bits = asint(asfloat(old_bits) + val);
        orig = dx_raw.InterlockedCompareExchange(addr, new_bits, old_bits);
        if (orig == old_bits) return;
        old_bits = orig;
    } while (true);
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * oh_out * ow_out)) return;

    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base_in  = uint(ic) * uint(h * w);
    uint ch_base_out = uint(ic) * uint(oh_out * ow_out);
    uint out_idx = ch_base_out + uint(oh) * uint(ow_out) + uint(ow);

    float grad_val = dybuf[out_idx];
    float max_val  = ybuf[out_idx];

    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            uint in_idx = ch_base_in + uint(in_row) * uint(w) + uint(in_col);
            if (xbuf[in_idx] == max_val) {
                AtomicAddFloat(in_idx, grad_val);
                return;
            }
        }
    }
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// AvgPool Backward HLSL（DX12 原生，CAS 循环原子浮点加法）
// binding: u0=grad_output, u1=grad_input(RWByteAddressBuffer，需调用方预置为零)
// push_constants: [0]=in_h,[1]=in_w,[2]=B*C,[3]=kernel_size,
//                 [4]=stride,[5]=padding,[6]=out_h,[7]=out_w
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_avgpool_backward_hlsl = R"(
RWStructuredBuffer<float> dybuf  : register(u0);
RWByteAddressBuffer       dx_raw : register(u1);

cbuffer AvgPoolBackwardParams : register(b0) {
    int push_constant_1_0;  // in_h
    int push_constant_1_1;  // in_w
    int push_constant_1_2;  // out_c = B*C
    int push_constant_1_3;  // kernel_size
    int push_constant_1_4;  // stride
    int push_constant_1_5;  // padding
    int push_constant_1_6;  // out_h
    int push_constant_1_7;  // out_w
}

void AtomicAddFloat(uint idx, float val) {
    uint addr = idx * 4u;
    uint old_bits = dx_raw.Load(addr);
    uint new_bits;
    uint orig;
    [allow_uav_condition]
    do {
        new_bits = asint(asfloat(old_bits) + val);
        orig = dx_raw.InterlockedCompareExchange(addr, new_bits, old_bits);
        if (orig == old_bits) return;
        old_bits = orig;
    } while (true);
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint total = DTid.x;
    int h  = push_constant_1_0;
    int w  = push_constant_1_1;
    int oc = push_constant_1_2;
    int ks = push_constant_1_3;
    int st = push_constant_1_4;
    int pd = push_constant_1_5;
    int oh_out = push_constant_1_6;
    int ow_out = push_constant_1_7;

    if (total >= uint(oc * oh_out * ow_out)) return;

    int ow = int(total) % ow_out;
    int t  = int(total) / ow_out;
    int oh = t % oh_out;
    int ic = t / oh_out;

    uint ch_base = uint(ic) * uint(h * w);
    uint out_idx = uint(ic) * uint(oh_out * ow_out) + uint(oh) * uint(ow_out) + uint(ow);

    float grad_val = dybuf[out_idx];

    int count = 0;
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            count++;
        }
    }

    if (count == 0) return;

    float share = grad_val / float(count);
    for (int kh = 0; kh < ks; kh++) {
        int in_row = oh * st - pd + kh;
        if (in_row < 0 || in_row >= h) continue;
        for (int kw = 0; kw < ks; kw++) {
            int in_col = ow * st - pd + kw;
            if (in_col < 0 || in_col >= w) continue;
            AtomicAddFloat(ch_base + uint(in_row) * uint(w) + uint(in_col), share);
        }
    }
}
)";

} // namespace AI::neural_network::gpu::shaders
