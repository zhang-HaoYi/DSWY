// fill_zero_shader.h - 全零填充 GPU 计算着色器（GLSL + HLSL）
//
// 职责：把目标存储缓冲的每个 32 位字写 0（= fp32 的 +0.0，也 = fp16 打包双半字的
//       两个 +0.0），供「池化缓冲内容未定义 → 需要一个恒为全零的加数」这类场景
//       在**批内计算段**完成初始化，替代「关批 → host 上传 → 开批」的同步路径。
//
// T8 使用点（MYLIB_V3_C2F_BWD_SANITIZE=1）：c2f 反向 sanitize 的全零加数
// `gpu_sanitize_zero_` 首建（或尺寸/精度变化）时用本核就地清零：
//   - 计算 dispatch 属批内合法操作，不需要 end_batch_submit/submit_and_wait，
//     消除首建那次关批同步（原路径见 c2f_operator.cpp sanitize_grad_gpu 的 T-P2 注记）；
//   - 清零与后续 sanitize 读之间由批内 dirty∩屏障保证顺序（写者登记 dirty，
//     读者命中 dirty 才插 UAV barrier，见 compute_shader.h record_batch_dispatch）；
//   - 该缓冲此后只被 bind 为输入、任何 dispatch 都不写它 ⇒ 一次清零后恒为全零。
//
// 【约束】GLSL uniform 必须命名为 push_constant_1_N，全部为 int；
//         push 常量个数按 16 字节对齐补到 4 个（cbuffer 打包要求，同 elementwise_add）。

#pragma once

namespace AI::neural_network::gpu::shaders {

// binding: [0]=buf（RW 存储缓冲，按 32 位字寻址）
// push_constants: [0]=words（字数 = size_bytes/4），[1..3]=占位
inline const char* k_fill_zero_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Buf { uint d[]; } buf;

uniform int push_constant_1_0;  // words
uniform int push_constant_1_1;  // 占位
uniform int push_constant_1_2;  // 占位
uniform int push_constant_1_3;  // 占位

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_0)) return;
    buf.d[gid] = 0u;
}
)";

inline const char* k_fill_zero_hlsl = R"(
RWStructuredBuffer<uint> buf : register(u0);

cbuffer FillZeroParams : register(b0) {
    int push_constant_1_0;  // words
    int push_constant_1_1;  // 占位
    int push_constant_1_2;  // 占位
    int push_constant_1_3;  // 占位
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_0)) return;
    buf[gid] = 0u;
}
)";

} // namespace AI::neural_network::gpu::shaders
