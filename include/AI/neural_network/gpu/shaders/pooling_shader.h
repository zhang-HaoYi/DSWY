// pooling_shader.h - 池化前向计算着色器（GLSL）
//
// 职责：
// - 提供 MaxPool / AvgPool 的 GPU 前向快路径
// - k_pooling_2x2_glsl：仅 kernel=2x2、stride=2 场景
// - k_pooling_general_glsl：支持任意 kernel_size x kernel_size，任意 stride / padding
// - 输入 SSBO x[] 按 [B,C,H,W] 展平
// - 输出 SSBO y[] 尺寸 [B,C,OH,OW]
// - 独立成文件，不写入弃用文件 rhi/compute_shader.h（见 GPU spec 1.5）
//
// push_constants 布局（int[]，【约束】全部为int类型）：
//   [0] = in_h  输入单图高 H
//   [1] = in_w  输入单图宽 W
//   [2] = out_c 外层总数 = B * C（按 image [B,C,H,W] 展平）
//   [3] = mode  池化模式：0=Max 1=Avg
//   通用着色器额外：
//   [4] = kernel_size  池化窗口大小 K（K×K 正方形窗口）
//   [5] = stride       步幅 S
//   [6] = padding      填充 P（零填充）
//   [7] = out_h        输出单图高 OH
//   [8] = out_w        输出单图宽 OW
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

} // namespace AI::neural_network::gpu::shaders
