// pooling_shader.h - 2x2 池化前向计算着色器（GLSL）
//
// 职责：
// - 提供 MaxPool / AvgPool 的 GPU 前向快路径（仅 kernel=2x2、stride=2 场景）
// - 输入 SSBO x[] 按 [B,C,H,W] 展平，每 2x2 邻域取 Max 或 Avg
// - 输出 SSBO y[] 尺寸 [B,C,H/2,W/2]（H、W 为偶数时正确）
// - 独立成文件，不写入弃用文件 rhi/compute_shader.h（见 GPU spec 1.5）
//
// push_constants 布局（int[4]，【约束】全部为int类型）：
//   [0] = in_h  输入单图高 H（偶数）
//   [1] = in_w  输入单图宽 W（偶数）
//   [2] = out_c 外层总数 = B * C（按 image [B,C,H,W] 展平）
//   [3] = mode  池化模式：0=Max 1=Avg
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

} // namespace AI::neural_network::gpu::shaders